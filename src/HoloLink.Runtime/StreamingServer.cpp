#include "StreamingServer.h"

#include "IOCPNetwork/IOCPNetwork/ClientSession.h"
#include "IOCPNetwork/IOCPNetwork/PacketResult.h"
#include "IOCPNetwork/IOCPNetwork/ServiceCallbacks.h"

#include <algorithm> // for std::ranges::find
#include <cstddef>   // for std::size_t
#include <cstdint>   // for std::uint64_t
#include <exception> // for std::terminate
#include <mutex>     // for std::lock_guard, std::mutex
#include <new>       // for std::bad_alloc
#include <stdexcept> // for std::runtime_error, std::length_error
#include <utility>   // for std::move
#include <vector>    // for std::erase_if

namespace HoloLink
{
    StreamingServer::StreamingServer()
    {
        // 등록한 핸들러는 서버를 정지해도 유지되므로 생성 시 한 번만 연결한다.
        IOCPNetwork::ConnectionEvents events{};

        events.connected = [this](IOCPNetwork::ClientSession& session)
        {
            OnConnected(session);
        };

        events.disconnected = [this](
            IOCPNetwork::ClientSession& session,
            IOCPNetwork::DisconnectInfo info)
        {
            OnDisconnected(session, info);
        };

        if (!m_server.SetConnectionEvents(std::move(events)))
        {
            throw std::runtime_error("Failed to register streaming server connection events.");
        }

        const auto result = m_server.RegisterPacketHandler(
            Protocol::StreamReadyId,
            [this](IOCPNetwork::ClientSession& session, IOCPNetwork::Packet packet)
            {
                OnStreamReady(session, std::move(packet));
            });

        if (result == IOCPNetwork::HandlerRegistrationResult::NoMemory)
        {
            throw std::bad_alloc{};
        }

        if (result != IOCPNetwork::HandlerRegistrationResult::Registered)
        {
            throw std::runtime_error("Failed to register StreamReady packet handler.");
        }
    }

    StreamingServer::~StreamingServer() noexcept
    {
        // 콜백이 참조하는 멤버를 파괴하기 전에 외부 제어 스레드에서 종료해야 한다.
        if (Stop() == IOCPNetwork::StopResult::InvalidCallContext)
        {
            std::terminate();
        }
    }

    IOCPNetwork::StartResult StreamingServer::Start(const IOCPNetwork::ServerOptions& options, const Protocol::StreamInfo& streamInfo)
    {
        // 첫 접속 콜백이 실행되기 전에 스트림 정보와 작업 공간을 준비한다.
        if (m_streamInfo.epoch != 0)
        {
            return { IOCPNetwork::StartError::AlreadyRunning };
        }

        if (!Protocol::IsValidStreamInfo(streamInfo) ||
            options.maxConnections == 0 ||
            options.network.maxSendPacketSize < Protocol::MaxWirePacketBytes ||
            options.network.maxRecvPacketSize < IOCPNetwork::PacketHeaderSize + Protocol::StreamReadyBytes)
        {
            return { IOCPNetwork::StartError::InvalidOptions };
        }

        constexpr std::size_t maxChunkCount = (Protocol::MaxFrameBytes - 1) / Protocol::FrameChunkDataBytes + 1;

        try
        {
            {
                std::lock_guard<std::mutex> lock(m_clientsMutex);
                m_clients.reserve(options.maxConnections);
            }

            m_targets.reserve(options.maxConnections);
            m_packets.reserve(maxChunkCount);
        }
        catch (const std::bad_alloc&)
        {
            return { IOCPNetwork::StartError::NoMemory };
        }
        catch (const std::length_error&)
        {
            return { IOCPNetwork::StartError::InvalidOptions };
        }

        m_streamInfo = streamInfo;
        m_keyFrameRequested.store(false);

        const auto result = m_server.Start(options);

        if (!result)
        {
            m_streamInfo = {};
            m_keyFrameRequested.store(false);
        }

        return result;
    }

    IOCPNetwork::StopResult StreamingServer::Stop() noexcept
    {
        // 종료 중 연결 해제 콜백이 실행될 수 있으므로 잠금 없이 기다린다.
        const auto result = m_server.Stop();

        if (result == IOCPNetwork::StopResult::InvalidCallContext)
        {
            return result;
        }

        {
            std::lock_guard<std::mutex> lock(m_clientsMutex);
            m_clients.clear();
        }

        m_targets.clear();
        m_packets.clear();
        m_keyFrameRequested.store(false);
        m_streamInfo = {};

        return result;
    }

    bool StreamingServer::ConsumeKeyFrameRequest() noexcept
    {
        // 동시에 들어온 여러 요청을 한 번의 IDR 요청으로 합친다.
        return m_keyFrameRequested.exchange(false);
    }

    std::size_t StreamingServer::GetClientCount() const
    {
        // 영상 수신 준비 중인 연결도 포함한다.
        std::lock_guard<std::mutex> lock(m_clientsMutex);
        return m_clients.size();
    }

    void StreamingServer::OnConnected(IOCPNetwork::ClientSession& session)
    {
        // 콜백 이후에도 연결을 식별할 수 있도록 세션의 ID만 보관한다.
        const auto id = session.GetConnectionId();

        {
            std::lock_guard<std::mutex> lock(m_clientsMutex);

            if (std::ranges::find(m_clients, id, &Client::id) != m_clients.end())
            {
                return;
            }

            m_clients.push_back(Client{ id, ClientState::AwaitingReady });
        }

        if (!SendStreamInfo(id))
        {
            static_cast<void>(m_server.Disconnect(id));
        }
    }

    void StreamingServer::OnDisconnected(IOCPNetwork::ClientSession& session, IOCPNetwork::DisconnectInfo)
    {
        // 연결 슬롯이 재사용되어도 종료된 세대의 항목만 제거한다.
        const auto id = session.GetConnectionId();
        std::lock_guard<std::mutex> lock(m_clientsMutex);

        std::erase_if(m_clients, [id](const Client& client)
        {
            return client.id == id;
        });
    }

    void StreamingServer::OnStreamReady(IOCPNetwork::ClientSession& session, IOCPNetwork::Packet packet)
    {
        // 현재 스트림의 준비 완료 응답은 연결마다 한 번만 허용한다.
        const auto id = session.GetConnectionId();
        std::uint64_t epoch = 0;

        if (Protocol::ReadStreamReady(packet.View().payload, epoch) && epoch == m_streamInfo.epoch)
        {
            std::lock_guard<std::mutex> lock(m_clientsMutex);
            const auto found = std::ranges::find(m_clients, id, &Client::id);

            if (found != m_clients.end() && found->state == ClientState::AwaitingReady)
            {
                found->state = ClientState::AwaitingIdr;
                m_keyFrameRequested.store(true);
                return;
            }
        }

        static_cast<void>(m_server.Disconnect(id));
    }

    bool StreamingServer::SendStreamInfo(IOCPNetwork::ConnectionId id)
    {
        // 송신 풀에 영상 설정을 직접 기록하고 완성된 패킷을 전달한다.
        auto writerResult = m_server.CreatePacketWriter(Protocol::StreamInfoId, Protocol::StreamInfoBytes);

        if (!writerResult || !Protocol::WriteStreamInfo(writerResult.writer.GetWritablePayload(), m_streamInfo))
        {
            return false;
        }

        auto packetResult = writerResult.writer.Finish(Protocol::StreamInfoBytes);

        if (!packetResult)
        {
            return false;
        }

        return m_server.Send(id, std::move(packetResult.packet)) == IOCPNetwork::SendResult::Queued;
    }
}
