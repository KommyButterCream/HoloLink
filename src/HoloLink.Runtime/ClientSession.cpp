#include "ClientSession.h"

#include <d3d11_1.h> // for ID3D11Device1

#include <cstdint>   // for std::int32_t, std::uint8_t, std::uint16_t
#include <exception> // for std::terminate
#include <new>       // for std::bad_alloc
#include <thread>    // for std::jthread
#include <utility>   // for std::move

#pragma comment(lib, "User32.lib")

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

    HRESULT ClientSession::Create(HWND parent, std::int32_t width, std::int32_t height)
    {
        // 부모 HWND의 클라이언트 영역에 원격 영상 출력 창을 생성한다.
        if (parent == nullptr ||
            width <= 0 ||
            height <= 0)
        {
            return E_INVALIDARG;
        }

        const auto state = m_state.load();

        if (state != HoloLinkConnectionState::Idle &&
            state != HoloLinkConnectionState::Faulted)
        {
            return HRESULT_FROM_WIN32(ERROR_BUSY);
        }

        if (m_viewer.GetWindow() != nullptr)
        {
            return HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS);
        }

        const RECT bounds
        {
            0,
            0,
            static_cast<LONG>(width),
            static_cast<LONG>(height)
        };

        const HRESULT result = m_viewer.SetRenderErrorCallback(&ClientSession::OnRenderError, this);

        if (FAILED(result))
        {
            return result;
        }

        m_renderResult.store(S_OK);

        return m_viewer.Create(parent, bounds);
    }

    HRESULT ClientSession::Destroy() noexcept
    {
        // 네트워크 및 영상 생산 스레드가 종료된 후 출력 창을 해제한다.
        const auto state = m_state.load();

        if (state != HoloLinkConnectionState::Idle &&
            state != HoloLinkConnectionState::Faulted)
        {
            return HRESULT_FROM_WIN32(ERROR_BUSY);
        }

        if (m_worker.joinable())
        {
            m_worker.join();
        }

        return m_viewer.Destroy();
    }

    HRESULT ClientSession::Resize(std::int32_t width, std::int32_t height) noexcept
    {
        // 최소화 시 전달되는 0 크기는 허용한다.
        if (width < 0 || height < 0)
        {
            return E_INVALIDARG;
        }

        const RECT bounds
        {
            0,
            0,
            static_cast<LONG>(width),
            static_cast<LONG>(height)
        };

        return m_viewer.SetBounds(bounds);
    }

    HRESULT ClientSession::Fit() noexcept
    {
        // 원격 영상 전체가 현재 출력 영역에 들어오도록 화면 맞춤을 요청한다.
        return m_viewer.FitImage();
    }

    HWND ClientSession::GetWindow() const noexcept
    {
        // ImageView가 소유한 자식 HWND를 빌려 반환한다.
        return m_viewer.GetWindow();
    }

    HRESULT ClientSession::GetLastResult() const noexcept
    {
        // 연결 오류를 우선 반환하고 렌더 스레드 오류도 함께 확인한다.
        const HRESULT connectionResult = m_connectionResult.load();

        if (FAILED(connectionResult))
        {
            return connectionResult;
        }

        const HRESULT renderResult = m_renderResult.load();

        if (FAILED(renderResult))
        {
            return renderResult;
        }

        return m_viewer.GetLastResult();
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

        const HRESULT renderResult = m_renderResult.load();

        if (FAILED(renderResult))
        {
            return renderResult;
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

            // 연결 준비 중 발생한 렌더 오류가 종료 요청에서 누락되지 않도록 확인한다.
            const HRESULT pendingRenderResult = m_renderResult.load();

            if (FAILED(pendingRenderResult))
            {
                m_state.store(HoloLinkConnectionState::Faulted);

                SetEvent(m_changed);

                return pendingRenderResult;
            }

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
        // 종료된 제어 스레드를 정리하고 UI에 최종 상태를 전달한다.
        auto state = m_state.load();

        if (state == HoloLinkConnectionState::Idle ||
            state == HoloLinkConnectionState::Faulted)
        {
            if (m_worker.joinable())
            {
                m_worker.join();
            }

            // 연결하지 않은 상태에서도 ImageView의 렌더 오류가 발생할 수 있다.
            if (FAILED(m_renderResult.load()))
            {
                state = HoloLinkConnectionState::Faulted;

                m_state.store(state);
            }
        }

        return state;
    }

    void ClientSession::RunConnection(IOCPNetwork::ClientOptions options) noexcept
    {
        // 디코더를 먼저 준비하고 네트워크 수신을 시작한다.
        try
        {
            ConnectionRun run;

            auto isConnecting = [this]() noexcept
                {
                    return m_state.load() == HoloLinkConnectionState::Connecting;
                };

            HRESULT result = S_OK;

            if (isConnecting())
            {
                result = InitializeDecodeEngine(run.decodeEngine);
            }

            if (SUCCEEDED(result) && isConnecting())
            {
                result = InitializeDecoder(run);
            }

            if (SUCCEEDED(result) && isConnecting())
            {
                result = StartDecoder(run);
            }

            if (SUCCEEDED(result) && isConnecting())
            {
                const auto startResult = run.client.Start(options, CreateCallbacks(run));

                if (!startResult)
                {
                    result = ToStartHResult(startResult);
                }
                else
                {
                    WaitForStopRequest();
                }
            }

            if (FAILED(result))
            {
                RequestStop(result);
            }

            ShutdownConnection(run);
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

    StreamingClient::Callbacks ClientSession::CreateCallbacks(ConnectionRun& run)
    {
        // 네트워크 콜백과 현재 연결의 디코더를 연결한다.
        StreamingClient::Callbacks callbacks{};

        callbacks.streamInfo =
            [this](const Protocol::StreamInfo& info)
            {
                return OnStreamInfo(info);
            };

        callbacks.frame =
            [this, &run](const Protocol::EncodedFrameView& frame)
            {
                return OnEncodedFrame(run, frame);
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

    HRESULT ClientSession::InitializeDecodeEngine(D3D11RenderEngine& engine)
    {
        // CUDA Interop에 사용할 디코더 전용 D3D11 장치를 초기화한다.
        RenderEngineConfig config{};

        config.initDebugLayer = false;
        config.initD3D = true;
        config.initD2D = false;
        config.initFontManager = false;

        if (!engine.SetImmediateContextGateEnabled(true))
        {
            return E_FAIL;
        }

        if (!engine.Initialize(config))
        {
            return E_FAIL;
        }

        if (engine.GetD3DDevice() == nullptr)
        {
            return E_POINTER;
        }

        return S_OK;
    }

    HRESULT ClientSession::InitializeDecoder(ConnectionRun& run)
    {
        // 디코더 입력 큐와 Legacy 공유 출력 텍스처 설정을 준비한다.
        NvDecConfig config{};

        config.inputQueueDepth = 8;
        config.initialPacketCapacity = 512 * 1024;
        config.maxPacketSize = Protocol::MaxFrameBytes;

        config.outputSlotCount = 8;

        config.sharedOutputTextureMode = true;
        config.sharedOutputKeyedMutex = true;

        config.maxOutputLagFrames = 3;
        config.maxDecodeSurfaces = 20;

        if (!run.decoder.Initialize(
            run.decodeEngine.GetD3DDevice(),
            config,
            run.decodeEngine.GetImmediateContextGate()))
        {
            return ToDecoderHResult(run.decoder.GetLastErrorInfo());
        }

        return S_OK;
    }

    HRESULT ClientSession::StartDecoder(ConnectionRun& run)
    {
        // 디코딩 스레드가 시작되기 전에 오류 콜백을 등록한다.
        run.decoder.SetErrorCallback(&ClientSession::OnDecoderError, this);

        if (!run.decoder.StartDecodeThread())
        {
            return ToDecoderHResult(run.decoder.GetLastErrorInfo());
        }

        return S_OK;
    }

    void ClientSession::ShutdownConnection(ConnectionRun& run)
    {
        // 네트워크 입력을 차단한 후 디코더 워커와 GPU 리소스를 정리한다.
        const auto result = run.client.Stop();

        if (result == IOCPNetwork::StopResult::InvalidCallContext)
        {
            std::terminate();
        }

        run.decoder.StopDecodeThread();

        run.decoder.Destroy();
    }

    bool ClientSession::OnStreamInfo(const Protocol::StreamInfo& info) noexcept
    {
        // 디코더가 준비된 연결에서 지원하는 스트림만 승인한다.
        if (m_state.load() != HoloLinkConnectionState::Connecting)
        {
            return false;
        }

        if (info.codec != Protocol::VideoCodec::H264)
        {
            RequestStop(HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED));

            return false;
        }

        return true;
    }

    bool ClientSession::OnEncodedFrame(ConnectionRun& run, const Protocol::EncodedFrameView& frame) noexcept
    {
        // 네트워크 수신 버퍼가 유효한 동안 디코더 입력 큐에 패킷을 제출한다.
        auto state = m_state.load();

        if (state != HoloLinkConnectionState::Connecting &&
            state != HoloLinkConnectionState::Connected)
        {
            return false;
        }

        if (frame.data.empty() || frame.data.size() > Protocol::MaxFrameBytes)
        {
            RequestStop(HRESULT_FROM_WIN32(ERROR_INVALID_DATA));

            return false;
        }

        if (state == HoloLinkConnectionState::Connecting && !frame.isIdr)
        {
            return true;
        }

        NvDecPacket packet{};

        packet.data = reinterpret_cast<const std::uint8_t*>(frame.data.data());
        packet.size = frame.data.size();
        packet.timestamp = frame.frameId;

        if (!run.decoder.EnqueuePacket(packet))
        {
            const HRESULT result = run.decoder.IsFaulted()
                ? ToDecoderHResult(run.decoder.GetLastErrorInfo())
                : HRESULT_FROM_WIN32(ERROR_BUSY);

            RequestStop(result);

            return false;
        }

        if (state == HoloLinkConnectionState::Connecting)
        {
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

    void ClientSession::OnDecoderError(NvDecErrorCode errorCode, void* userData) noexcept
    {
        // 일시적인 출력 부족은 허용하고 복구할 수 없는 디코더 오류만 종료한다.
        auto& self = *static_cast<ClientSession*>(userData);

        switch (errorCode)
        {
        case NvDecErrorCode::None:
        case NvDecErrorCode::OutputUnavailable:
        case NvDecErrorCode::OutputNotConsumed:
            return;

        case NvDecErrorCode::ParseFailed:
            self.RequestStop(
                HRESULT_FROM_WIN32(ERROR_INVALID_DATA));

            return;

        case NvDecErrorCode::DecodeFailed:
        case NvDecErrorCode::DisplayFailed:
        case NvDecErrorCode::ReconfigureFailed:
        case NvDecErrorCode::DecoderFaulted:
        default:
            self.RequestStop(E_FAIL);

            return;
        }
    }

    void ClientSession::OnRenderError(void* userData, HRESULT result) noexcept
    {
        // 렌더 스레드에서는 오류를 보존하고 연결 종료만 요청한다.
        auto& self = *static_cast<ClientSession*>(userData);

        if (SUCCEEDED(result))
        {
            return;
        }

        self.m_renderResult.store(result);

        self.RequestStop();

        // 연결 대기 중 발생한 렌더 오류도 UI에 전달한다.
        SetEvent(self.m_changed);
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
        // 종료 대기 중 발생한 타임아웃보다 최초 연결 오류를 우선한다.
        if (info.nativeError != 0)
        {
            return HRESULT_FROM_WIN32(info.nativeError);
        }

        switch (info.reason)
        {
        case IOCPNetwork::DisconnectReason::LocalRequest:
        case IOCPNetwork::DisconnectReason::EngineStopping:
            return info.shutdownTimedOut ? HRESULT_FROM_WIN32(ERROR_TIMEOUT) : S_OK;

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

    HRESULT ClientSession::ToDecoderHResult(const NvDecErrorInfo& error) noexcept
    {
        // 네이티브 HRESULT가 존재하면 원본 오류를 우선 반환한다.
        if (FAILED(error.nativeHResult))
        {
            return static_cast<HRESULT>(error.nativeHResult);
        }

        switch (error.code)
        {
        case NvDecErrorCode::ParseFailed:
            return HRESULT_FROM_WIN32(ERROR_INVALID_DATA);

        case NvDecErrorCode::OutputUnavailable:
        case NvDecErrorCode::OutputNotConsumed:
            return HRESULT_FROM_WIN32(ERROR_BUSY);

        case NvDecErrorCode::None:
        case NvDecErrorCode::DecodeFailed:
        case NvDecErrorCode::DisplayFailed:
        case NvDecErrorCode::ReconfigureFailed:
        case NvDecErrorCode::DecoderFaulted:
        default:
            return E_FAIL;
        }
    }

    void ClientSession::CompleteConnection() noexcept
    {
        // 네트워크와 렌더링 오류를 함께 확인하고 최종 연결 상태를 결정한다.
        const HRESULT connectionResult = m_connectionResult.load();
        const HRESULT renderResult = m_renderResult.load();

        const auto state =
            FAILED(connectionResult) || FAILED(renderResult)
            ? HoloLinkConnectionState::Faulted
            : HoloLinkConnectionState::Idle;

        m_state.store(state);

        SetEvent(m_changed);
    }
}
