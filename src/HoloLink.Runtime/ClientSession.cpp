#include "ClientSession.h"

#include <cstdint>   // for std::uint16_t
#include <exception> // for std::terminate
#include <new>       // for std::bad_alloc
#include <thread>    // for std::jthread
#include <utility>   // for std::move

namespace HoloLink
{
    ClientSession::~ClientSession() noexcept
    {
        // 세션을 참조하는 모든 네트워크 콜백이 종료된 후 객체를 파괴한다.
        Disconnect();

        if (m_worker.joinable())
        {
            m_worker.join();
        }
    }

    HRESULT ClientSession::CheckAccess() const noexcept
    {
        // 공개 세션 API는 객체를 생성한 UI 스레드에서만 호출한다.
        return GetCurrentThreadId() == m_uiThreadId
            ? S_OK
            : RPC_E_WRONG_THREAD;
    }

    HRESULT ClientSession::GetLastResult() const noexcept
    {
        // 가장 최근 연결 실행에서 기록한 오류를 반환한다.
        return m_connectionResult.load();
    }

    HRESULT ClientSession::Connect(const char* serverAddress, std::uint16_t port)
    {
        // 연결할 주소와 네트워크 설정을 준비하고 제어 스레드를 시작한다.
        if (serverAddress == nullptr ||
            serverAddress[0] == '\0' ||
            port == 0)
        {
            return E_INVALIDARG;
        }

        const auto state = m_state.load();

        if (state != HoloLinkConnectionState::Idle && state != HoloLinkConnectionState::Faulted)
        {
            return HRESULT_FROM_WIN32(ERROR_BUSY);
        }

        if (m_worker.joinable())
        {
            m_worker.join();
        }

        try
        {
            IOCPNetwork::ClientOptions options{};

            options.serverAddress = serverAddress;
            options.port = port;

            options.network.maxRecvPacketSize = Protocol::MaxWirePacketBytes;
            options.network.maxSendPacketSize = Protocol::MaxWirePacketBytes;
            options.network.maxPacketPoolBytes = 64 * 1024 * 1024;
            options.network.maxPendingJobs = 1024;
            options.network.maxPendingPacketBytes = 32 * 1024 * 1024;

            m_connectionResult.store(S_OK);

            m_state.store(HoloLinkConnectionState::Connecting);

            m_worker = std::jthread(
                [this, options = std::move(options)]() mutable
                {
                    RunConnection(std::move(options));
                });

            return S_OK;
        }
        catch (const std::bad_alloc&)
        {
            m_connectionResult.store(E_OUTOFMEMORY);
        }
        catch (...)
        {
            m_connectionResult.store(E_FAIL);
        }

        m_state.store(HoloLinkConnectionState::Faulted);

        SetEvent(m_changed);

        return m_connectionResult.load();
    }

    void ClientSession::Disconnect() noexcept
    {
        // UI 스레드에서는 종료만 요청하고 실제 네트워크 정리는 제어 스레드에 맡긴다.
        RequestStop();
    }

    HoloLinkConnectionState ClientSession::ProcessConnectionEvent()
    {
        // 종료된 제어 스레드를 정리하고 UI에 현재 연결 상태를 반환한다.
        const auto state = m_state.load();

        if (state == HoloLinkConnectionState::Idle || state == HoloLinkConnectionState::Faulted)
        {
            if (m_worker.joinable())
            {
                m_worker.join();
            }
        }

        return state;
    }

    void ClientSession::RunConnection(IOCPNetwork::ClientOptions options) noexcept
    {
        // 네트워크 리소스의 생성부터 종료까지 제어 스레드에서 관리한다.
        try
        {
            StreamingClient client;

            if (m_state.load() == HoloLinkConnectionState::Connecting)
            {
                const auto result = client.Start(options, CreateCallbacks());

                if (!result)
                {
                    RequestStop(ToStartHResult(result));
                }
                else
                {
                    WaitForStopRequest();
                }
            }

            const auto stopResult = client.Stop();

            if (stopResult == IOCPNetwork::StopResult::InvalidCallContext)
            {
                std::terminate();
            }
        }
        catch (const std::bad_alloc&)
        {
            RequestStop(E_OUTOFMEMORY);
        }
        catch (...)
        {
            RequestStop(E_FAIL);
        }

        CompleteConnection();
    }

    StreamingClient::Callbacks ClientSession::CreateCallbacks()
    {
        // 네트워크에서 발생하는 스트리밍 이벤트를 현재 세션에 연결한다.
        StreamingClient::Callbacks callbacks{};

        callbacks.streamInfo =
            [this](const Protocol::StreamInfo& info)
            {
                return OnStreamInfo(info);
            };

        callbacks.frame =
            [this](const Protocol::EncodedFrameView& frame)
            {
                return OnEncodedFrame(frame);
            };

        callbacks.disconnected =
            [this](IOCPNetwork::DisconnectInfo info)
            {
                OnDisconnected(info);
            };

        return callbacks;
    }

    void ClientSession::WaitForStopRequest() const noexcept
    {
        // 연결 상태가 변경될 때만 깨어나 종료 요청 여부를 확인한다.
        auto state = m_state.load();

        while (state == HoloLinkConnectionState::Connecting ||
            state == HoloLinkConnectionState::Connected)
        {
            m_state.wait(state);

            state = m_state.load();
        }
    }

    void ClientSession::RequestStop(HRESULT result) noexcept
    {
        // 최초 종료 요청만 상태와 오류를 확정하고 제어 스레드를 깨운다.
        auto state = m_state.load();

        while (state == HoloLinkConnectionState::Connecting ||
            state == HoloLinkConnectionState::Connected)
        {
            if (m_state.compare_exchange_weak(state, HoloLinkConnectionState::Disconnecting))
            {
                if (FAILED(result))
                {
                    m_connectionResult.store(result);
                }

                m_state.notify_one();

                SetEvent(m_changed);

                return;
            }
        }
    }

    bool ClientSession::OnStreamInfo(const Protocol::StreamInfo& info) noexcept
    {
        // 연결 종료 중에는 새로운 스트림의 수신 준비를 시작하지 않는다.
        if (m_state.load() != HoloLinkConnectionState::Connecting)
        {
            return false;
        }

        if (!Protocol::IsValidStreamInfo(info))
        {
            RequestStop(HRESULT_FROM_WIN32(ERROR_INVALID_DATA));

            return false;
        }

        return true;
    }

    bool ClientSession::OnEncodedFrame(const Protocol::EncodedFrameView& frame) noexcept
    {
        // 최초 IDR 프레임을 수신하면 영상 스트림 연결이 완료된 것으로 처리한다.
        auto state = m_state.load();

        if (state != HoloLinkConnectionState::Connecting &&
            state != HoloLinkConnectionState::Connected)
        {
            return false;
        }

        if (frame.data.empty())
        {
            RequestStop(HRESULT_FROM_WIN32(ERROR_INVALID_DATA));

            return false;
        }

        if (state == HoloLinkConnectionState::Connecting)
        {
            if (!frame.isIdr)
            {
                return true;
            }

            if (!m_state.compare_exchange_strong(state, HoloLinkConnectionState::Connected))
            {
                return false;
            }

            m_state.notify_one();

            SetEvent(m_changed);
        }

        return true;
    }

    void ClientSession::OnDisconnected(IOCPNetwork::DisconnectInfo info) noexcept
    {
        // 연결 종료 원인을 기록하고 제어 스레드에 정리를 요청한다.
        RequestStop(ToDisconnectHResult(info));
    }

    HRESULT ClientSession::ToStartHResult(IOCPNetwork::StartResult result) noexcept
    {
        // IOCP 시작 실패를 Runtime 공통 HRESULT 형식으로 변환한다.
        if (result.nativeError != 0)
        {
            return HRESULT_FROM_WIN32(result.nativeError);
        }

        switch (result.error)
        {
        case IOCPNetwork::StartError::None:
            return S_OK;

        case IOCPNetwork::StartError::InvalidOptions:
            return E_INVALIDARG;

        case IOCPNetwork::StartError::AlreadyRunning:
        case IOCPNetwork::StartError::Busy:
            return HRESULT_FROM_WIN32(ERROR_BUSY);

        case IOCPNetwork::StartError::NoMemory:
            return E_OUTOFMEMORY;

        case IOCPNetwork::StartError::WinsockInitializationFailed:
        case IOCPNetwork::StartError::ResourceInitializationFailed:
        case IOCPNetwork::StartError::WorkerStartFailed:
        case IOCPNetwork::StartError::TransportStartFailed:
            return E_FAIL;

        default:
            return E_FAIL;
        }
    }

    HRESULT ClientSession::ToDisconnectHResult(IOCPNetwork::DisconnectInfo info) noexcept
    {
        // 네트워크 연결 종료 원인을 UI에 전달할 HRESULT로 변환한다.
        if (info.shutdownTimedOut)
        {
            return HRESULT_FROM_WIN32(ERROR_TIMEOUT);
        }

        if (info.nativeError != 0)
        {
            return HRESULT_FROM_WIN32(info.nativeError);
        }

        switch (info.reason)
        {
        case IOCPNetwork::DisconnectReason::LocalRequest:
        case IOCPNetwork::DisconnectReason::EngineStopping:
            return S_OK;

        case IOCPNetwork::DisconnectReason::PeerClosed:
            return HRESULT_FROM_WIN32(ERROR_CONNECTION_ABORTED);

        case IOCPNetwork::DisconnectReason::TransportError:
            return HRESULT_FROM_WIN32(ERROR_CONNECTION_ABORTED);

        case IOCPNetwork::DisconnectReason::ProtocolError:
            return HRESULT_FROM_WIN32(ERROR_INVALID_DATA);

        case IOCPNetwork::DisconnectReason::HandshakeTimeout:
        case IOCPNetwork::DisconnectReason::ReceiveTimeout:
        case IOCPNetwork::DisconnectReason::BackpressureTimeout:
        case IOCPNetwork::DisconnectReason::ShutdownTimeout:
        case IOCPNetwork::DisconnectReason::HeartbeatTimeout:
            return HRESULT_FROM_WIN32(ERROR_TIMEOUT);

        case IOCPNetwork::DisconnectReason::ResourceExhausted:
            return E_OUTOFMEMORY;

        case IOCPNetwork::DisconnectReason::ServiceException:
            return E_FAIL;

        default:
            return E_FAIL;
        }
    }

    void ClientSession::CompleteConnection() noexcept
    {
        // 네트워크 리소스가 모두 정리된 후 최종 연결 상태를 UI에 알린다.
        const HRESULT result = m_connectionResult.load();

        const auto state = FAILED(result)
            ? HoloLinkConnectionState::Faulted
            : HoloLinkConnectionState::Idle;

        m_state.store(state);

        SetEvent(m_changed);
    }
}