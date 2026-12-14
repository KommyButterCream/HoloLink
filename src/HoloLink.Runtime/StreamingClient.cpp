#include "StreamingClient.h"

#include "IOCPNetwork/IOCPNetwork/ClientSession.h"
#include "IOCPNetwork/IOCPNetwork/PacketResult.h"
#include "IOCPNetwork/IOCPNetwork/ServiceCallbacks.h"

#include <array>     // for std::array
#include <cstddef>   // for std::byte
#include <cstdint>   // for std::uint64_t
#include <exception> // for std::terminate
#include <new>       // for std::bad_alloc
#include <stdexcept> // for std::runtime_error
#include <utility>   // for std::move

namespace HoloLink
{
    StreamingClient::StreamingClient()
    {
        // 연결 이벤트와 수신 패킷 핸들러는 생성 시 한 번만 등록한다.
        IOCPNetwork::ConnectionEvents events{};

        events.connected = [this](IOCPNetwork::ClientSession& session)
            {
                OnConnected(session);
            };

        events.disconnected = [this](IOCPNetwork::ClientSession& session, IOCPNetwork::DisconnectInfo info)
            {
                OnDisconnected(session, info);
            };

        events.connectFailed = [this](IOCPNetwork::DisconnectInfo info)
            {
                OnConnectFailed(info);
            };

        if (!m_client.SetConnectionEvents(std::move(events)))
        {
            throw std::runtime_error(
                "Failed to register streaming client connection events.");
        }

        const auto infoResult = m_client.RegisterPacketHandler(
            Protocol::StreamInfoId,
            [this](IOCPNetwork::ClientSession& session, IOCPNetwork::Packet packet)
            {
                OnStreamInfo(session, std::move(packet));
            });

        if (infoResult == IOCPNetwork::HandlerRegistrationResult::NoMemory)
        {
            throw std::bad_alloc{};
        }

        if (infoResult != IOCPNetwork::HandlerRegistrationResult::Registered)
        {
            throw std::runtime_error(
                "Failed to register StreamInfo packet handler.");
        }

        const auto frameResult = m_client.RegisterPacketHandler(
            Protocol::FrameChunkId,
            [this](IOCPNetwork::ClientSession& session, IOCPNetwork::Packet packet)
            {
                OnFrameChunk(session, std::move(packet));
            });

        if (frameResult == IOCPNetwork::HandlerRegistrationResult::NoMemory)
        {
            throw std::bad_alloc{};
        }

        if (frameResult != IOCPNetwork::HandlerRegistrationResult::Registered)
        {
            throw std::runtime_error(
                "Failed to register FrameChunk packet handler.");
        }
    }

    StreamingClient::~StreamingClient() noexcept
    {
        // 콜백이 참조하는 멤버가 파괴되기 전에 IOCP 워커를 종료한다.
        if (Stop() == IOCPNetwork::StopResult::InvalidCallContext)
        {
            std::terminate();
        }
    }

    IOCPNetwork::StartResult StreamingClient::Start(const IOCPNetwork::ClientOptions& options, Callbacks callbacks)
    {
        // 연결 직후 콜백이 실행될 수 있으므로 수신 상태를 먼저 준비한다.
        if (m_started)
        {
            return { IOCPNetwork::StartError::AlreadyRunning };
        }

        if (!callbacks.streamInfo ||
            !callbacks.frame ||
            !callbacks.disconnected ||
            options.network.maxRecvPacketSize < Protocol::MaxWirePacketBytes ||
            options.network.maxSendPacketSize < IOCPNetwork::PacketHeaderSize + Protocol::StreamReadyBytes)
        {
            return { IOCPNetwork::StartError::InvalidOptions };
        }

        m_assembler.Reset();

        m_callbacks = std::move(callbacks);

        m_state = State::Connecting;
        m_disconnectReason = IOCPNetwork::DisconnectReason::LocalRequest;

        const auto result = m_client.Start(options);

        if (!result)
        {
            m_callbacks = {};

            m_state = State::Closing;

            return result;
        }

        m_started = true;

        return result;
    }

    IOCPNetwork::StopResult StreamingClient::Stop() noexcept
    {
        // 모든 IOCP 콜백이 종료된 후 수신 상태와 상위 콜백을 정리한다.
        const auto result = m_client.Stop();

        if (result == IOCPNetwork::StopResult::InvalidCallContext)
        {
            return result;
        }

        m_assembler.Reset();

        m_callbacks = {};

        m_state = State::Closing;
        m_disconnectReason = IOCPNetwork::DisconnectReason::LocalRequest;

        m_started = false;

        return result;
    }

    void StreamingClient::OnConnected(IOCPNetwork::ClientSession&)
    {
        // IOCP 핸드셰이크가 완료되면 서버의 스트림 정보를 기다린다.
        m_state = State::AwaitingInfo;
    }

    void StreamingClient::OnDisconnected(IOCPNetwork::ClientSession&, IOCPNetwork::DisconnectInfo info)
    {
        // 로컬 종료 요청으로 가려진 스트리밍 오류만 복원한다.
        if (m_state == State::Closing && info.reason == IOCPNetwork::DisconnectReason::LocalRequest)
        {
            info.reason = m_disconnectReason;
        }

        NotifyDisconnected(info);
    }

    void StreamingClient::OnConnectFailed(IOCPNetwork::DisconnectInfo info)
    {
        // 핸드셰이크가 완료되기 전에는 연결 세션 없이 실패가 통지된다.
        NotifyDisconnected(info);
    }

    void StreamingClient::OnStreamInfo(IOCPNetwork::ClientSession& session, IOCPNetwork::Packet packet)
    {
        // 스트림 정보를 검증하고 수신 준비가 완료된 후 서버에 응답한다.
        if (m_state == State::Closing)
        {
            return;
        }

        if (m_state != State::AwaitingInfo)
        {
            Disconnect(session, IOCPNetwork::DisconnectReason::ProtocolError);

            return;
        }

        Protocol::StreamInfo info{};

        if (!Protocol::ReadStreamInfo(packet.View().payload, info) || !m_assembler.Configure(info.epoch))
        {
            Disconnect(session, IOCPNetwork::DisconnectReason::ProtocolError);

            return;
        }

        if (!m_callbacks.streamInfo(info))
        {
            Disconnect(session, IOCPNetwork::DisconnectReason::LocalRequest);

            return;
        }

        m_state = State::AwaitingIdr;

        if (!SendStreamReady(session, info.epoch))
        {
            Disconnect(session, IOCPNetwork::DisconnectReason::TransportError);
        }
    }

    bool StreamingClient::SendStreamReady(IOCPNetwork::ClientSession& session, std::uint64_t epoch)
    {
        // 현재 스트림의 수신 준비가 완료되었음을 서버에 알린다.
        std::array<std::byte, Protocol::StreamReadyBytes> payload{};

        if (!Protocol::WriteStreamReady(payload, epoch))
        {
            return false;
        }

        auto result = m_client.CreatePacket(Protocol::StreamReadyId, payload);

        if (!result)
        {
            return false;
        }

        return session.Send(std::move(result.packet)) == IOCPNetwork::SendResult::Queued;
    }

    void StreamingClient::OnFrameChunk(IOCPNetwork::ClientSession& session, IOCPNetwork::Packet packet)
    {
        // 패킷이 반환되기 전에 청크를 조립하고 완성된 프레임만 전달한다.
        if (m_state == State::Closing)
        {
            return;
        }

        Protocol::FrameChunkView chunk{};

        if ((m_state != State::AwaitingIdr && m_state != State::Streaming) ||
            !Protocol::ReadFrameChunk(packet.View().payload, chunk))
        {
            Disconnect(session, IOCPNetwork::DisconnectReason::ProtocolError);

            return;
        }

        Protocol::EncodedFrameView frame{};

        switch (m_assembler.Push(chunk, frame))
        {
        case FrameAssemblyResult::Pending:
            return;

        case FrameAssemblyResult::Complete:
            if (!ProcessFrame(frame))
            {
                Disconnect(session, IOCPNetwork::DisconnectReason::LocalRequest);
            }

            return;

        case FrameAssemblyResult::Invalid:
            Disconnect(session, IOCPNetwork::DisconnectReason::ProtocolError);

            return;
        }
    }

    bool StreamingClient::ProcessFrame(const Protocol::EncodedFrameView& frame)
    {
        // 최초 IDR 이전의 프레임은 디코딩에 필요한 참조 영상이 없어 건너뛴다.
        if (m_state == State::AwaitingIdr)
        {
            if (!frame.isIdr)
            {
                return true;
            }

            m_state = State::Streaming;
        }

        return m_callbacks.frame(frame);
    }

    void StreamingClient::Disconnect(IOCPNetwork::ClientSession& session, IOCPNetwork::DisconnectReason reason)
    {
        // 콜백에서는 연결 종료만 요청하고 엔진의 Stop은 외부 제어 스레드에 맡긴다.
        if (m_state == State::Closing)
        {
            return;
        }

        m_state = State::Closing;
        m_disconnectReason = reason;

        static_cast<void>(m_client.Disconnect(session.GetConnectionId()));
    }

    void StreamingClient::NotifyDisconnected(IOCPNetwork::DisconnectInfo info)
    {
        // 미완성 프레임을 폐기한 후 상위 세션에 종료 원인을 전달한다.
        m_state = State::Closing;
        m_assembler.Reset();

        m_callbacks.disconnected(info);
    }
}
