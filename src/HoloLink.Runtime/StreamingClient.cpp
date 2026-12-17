#include "StreamingClient.h"

#include "IOCPNetwork/IOCPNetwork/ClientSession.h"
#include "IOCPNetwork/IOCPNetwork/PacketResult.h"
#include "IOCPNetwork/IOCPNetwork/ServiceCallbacks.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>

#include <array>     // for std::array
#include <chrono>    // for std::chrono::microseconds
#include <cstddef>   // for std::byte, std::size_t
#include <cstdint>   // for std::uint64_t
#include <exception> // for std::terminate
#include <new>       // for std::bad_alloc
#include <span>      // for std::span
#include <string_view> // for std::string_view
#include <stdexcept> // for std::runtime_error
#include <utility>   // for std::move

namespace HoloLink
{
    namespace
    {
        std::string_view ReadDeviceName(std::array<char, Protocol::MaxDeviceNameBytes>& buffer) noexcept
        {
            // 기기 이름을 가져오지 못해도 스트림 수신은 계속한다.
            wchar_t name[MAX_COMPUTERNAME_LENGTH + 1]{};
            DWORD count = MAX_COMPUTERNAME_LENGTH + 1;
            if (!::GetComputerNameW(name, &count))
            {
                return {};
            }

            const int bytes = ::WideCharToMultiByte(
                CP_UTF8, WC_ERR_INVALID_CHARS, name, static_cast<int>(count),
                buffer.data(), static_cast<int>(buffer.size()), nullptr, nullptr);

            const std::string_view result(buffer.data(), static_cast<std::size_t>(bytes));
            return Protocol::IsValidDeviceName(result) ? result : std::string_view{};
        }
    }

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
            options.network.maxSendPacketSize < IOCPNetwork::PacketHeaderSize + Protocol::MaxStreamReadyBytes)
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

    void StreamingClient::OnConnected(IOCPNetwork::ClientSession& session)
    {
        // IOCP 핸드셰이크가 완료되면 서버의 스트림 정보를 기다린다.
        m_connectionId = session.GetConnectionId();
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

        m_state = State::Receiving;

        if (!SendStreamControl(Protocol::StreamReadyId, info.epoch))
        {
            Disconnect(session, IOCPNetwork::DisconnectReason::TransportError);
        }
    }

    bool StreamingClient::RequestKeyFrame(std::uint64_t epoch) noexcept
    {
        // 수신 콜백이 없는 정지 화면에서도 제어 스레드가 직접 요청할 수 있다.
        return SendStreamControl(Protocol::RequestKeyFrameId, epoch);
    }

    bool StreamingClient::TryGetRoundTripTime(std::chrono::microseconds& elapsed) const noexcept
    {
        return m_client.TryGetRoundTripTime(m_connectionId, elapsed);
    }

    bool StreamingClient::SendStreamControl(IOCPNetwork::PacketId id, std::uint64_t epoch) noexcept
    {
        // 현재 연결과 스트림 세대에만 유효한 제어 패킷을 보낸다.
        std::array<std::byte, Protocol::MaxStreamReadyBytes> buffer{};
        std::span<std::byte> payload(buffer);

        if (id == Protocol::StreamReadyId)
        {
            std::array<char, Protocol::MaxDeviceNameBytes> nameBuffer{};
            const auto name = ReadDeviceName(nameBuffer);
            payload = payload.first(Protocol::StreamReadyHeaderBytes + name.size());

            if (!Protocol::WriteStreamReady(payload, epoch, name))
            {
                return false;
            }
        }
        else if (id == Protocol::RequestKeyFrameId)
        {
            payload = payload.first(Protocol::StreamEpochBytes);
            if (!Protocol::WriteStreamEpoch(payload, epoch))
            {
                return false;
            }
        }
        else
        {
            return false;
        }

        auto result = m_client.CreatePacket(id, payload);

        if (!result)
        {
            return false;
        }

        return m_client.Send(m_connectionId, std::move(result.packet)) == IOCPNetwork::SendResult::Queued;
    }

    void StreamingClient::OnFrameChunk(IOCPNetwork::ClientSession& session, IOCPNetwork::Packet packet)
    {
        // 패킷이 반환되기 전에 청크를 조립하고 완성된 프레임만 전달한다.
        if (m_state == State::Closing)
        {
            return;
        }

        Protocol::FrameChunkView chunk{};

        if (m_state != State::Receiving ||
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
            if (!m_callbacks.frame(frame))
            {
                Disconnect(session, IOCPNetwork::DisconnectReason::LocalRequest);
            }

            return;

        case FrameAssemblyResult::Invalid:
            Disconnect(session, IOCPNetwork::DisconnectReason::ProtocolError);

            return;
        }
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
