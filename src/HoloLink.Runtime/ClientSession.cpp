#include "ClientSession.h"

#include <d3d11_1.h> // for ID3D11Device1

#include <array>     // for std::array
#include <mutex>     // for std::lock_guard, std::mutex
#include <cstdint>   // for std::int32_t, std::uint8_t, std::uint16_t, std::uint32_t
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

            m_hasViewer = GetWindow() != nullptr;
            m_control.store(ControlRequest::Idle);
            m_fitPending.store(false);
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
        // 풀 해제 실패 시 렌더 콜백이 모두 끝나야 제어 스레드를 진행시킬 수 있다.
        if (m_destroyViewerPending.load())
        {
            const HRESULT result = m_viewer.Destroy();

            if (FAILED(result))
            {
                m_renderResult.store(result);
                SetEvent(m_changed);

                return HoloLinkConnectionState::Disconnecting;
            }

            m_destroyViewerPending.store(false);
            m_destroyViewerPending.notify_one();
        }

        if (m_fitPending.exchange(false) && m_state.load() == HoloLinkConnectionState::Connected)
        {
            const HRESULT result = Fit();

            if (FAILED(result))
            {
                RequestStop(result);
            }
        }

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
            ConnectionRun run(*this);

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
                    WaitForControlRequests(run);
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

    void ClientSession::WaitForControlRequests(ConnectionRun& run) noexcept
    {
        // 최초 등록과 세대 변경만 제어 스레드에서 처리한다.
        while (IsReceiving())
        {
            m_control.wait(ControlRequest::Idle);

            if (m_control.load() != ControlRequest::RegisterPool || !IsReceiving())
            {
                break;
            }

            HRESULT result = E_FAIL;

            try
            {
                result = RegisterOutputPool(run);
            }
            catch (const std::bad_alloc&)
            {
                result = E_OUTOFMEMORY;
            }
            catch (...)
            {
                result = E_FAIL;
            }

            if (FAILED(result))
            {
                RequestStop(result);
                break;
            }

            m_control.store(ControlRequest::Idle);
            m_control.notify_all();
        }
    }

    bool ClientSession::IsReceiving() const noexcept
    {
        // 첫 영상이 도착하기 전에도 패킷과 디코딩 결과를 받는다.
        const auto state = m_state.load();

        return state == HoloLinkConnectionState::Connecting ||
               state == HoloLinkConnectionState::Connected;
    }

    void ClientSession::MarkConnected() noexcept
    {
        // 종료 요청이 먼저 처리됐다면 다시 Connected로 돌아가지 않는다.
        auto expected = HoloLinkConnectionState::Connecting;

        if (m_state.compare_exchange_strong(expected, HoloLinkConnectionState::Connected))
        {
            SetEvent(m_changed);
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

                // 등록 중에는 제어 스레드만 요청을 완료할 수 있다. 핸들을 빌려준 콜백을 먼저 깨우지 않는다.
                auto idle = ControlRequest::Idle;
                if (m_control.compare_exchange_strong(idle, ControlRequest::Stop))
                {
                    m_control.notify_all();
                }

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

        config.outputSlotCount = OutputSlotCount;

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
        // 디코딩 스레드가 시작되기 전에 콜백과 실행 컨텍스트를 확정한다.
        if (m_hasViewer)
        {
            run.decoder.SetFrameCallback(&ClientSession::OnDecodedFrame, &run);
        }

        run.decoder.SetErrorCallback(&ClientSession::OnDecoderError, &run);

        if (!run.decoder.StartDecodeThread())
        {
            return ToDecoderHResult(run.decoder.GetLastErrorInfo());
        }

        return S_OK;
    }

    void ClientSession::ShutdownConnection(ConnectionRun& run)
    {
        // 등록을 기다리는 디코더를 먼저 깨운 뒤 워커를 합류시킨다.
        m_control.store(ControlRequest::Stop);
        m_control.notify_all();

        const auto result = run.client.Stop();

        if (result == IOCPNetwork::StopResult::InvalidCallContext)
        {
            std::terminate();
        }

        run.decoder.StopDecodeThread();

        const HRESULT poolResult = UnregisterOutputPool(run);

        if (FAILED(poolResult))
        {
            // UI의 Destroy가 완료되기 전에는 run을 참조하는 반환 콜백이 남을 수 있다.
            HRESULT expected = S_OK;

            m_connectionResult.compare_exchange_strong(expected, poolResult);
            m_renderResult.store(poolResult);
            m_destroyViewerPending.store(true);
            SetEvent(m_changed);
            m_destroyViewerPending.wait(true);
            run.viewerGeneration = 0;
        }

        // 양쪽 워커가 모두 정지한 뒤에만 남은 참조를 회수한다.
        for (auto& entry : run.pending)
        {
            if (entry.frame)
            {
                run.decoder.ReleaseFrame(const_cast<D3D11NvDecoder::Frame*>(entry.frame));
                entry = {};
            }
        }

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
        if (!IsReceiving())
        {
            return false;
        }

        if (frame.data.empty() || frame.data.size() > Protocol::MaxFrameBytes)
        {
            RequestStop(HRESULT_FROM_WIN32(ERROR_INVALID_DATA));

            return false;
        }

        // 최초 IDR 필터는 StreamingClient가 담당한다. 출력 대기 중에도 후속 P 프레임이 필요하다.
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

        if (!m_hasViewer)
        {
            MarkConnected();
        }

        return true;
    }

    void ClientSession::OnDisconnected(IOCPNetwork::DisconnectInfo info) noexcept
    {
        // 연결 종료 원인을 기록하고 제어 스레드에 정리를 요청한다.
        RequestStop(ToDisconnectHResult(info));
    }

    void ClientSession::OnDecodedFrame(const D3D11NvDecoder::Frame& frame, void* userData) noexcept
    {
        // 최초 프레임은 풀 등록이 끝날 때까지 콜백 안에서 원본 참조를 유지한다.
        auto& run = *static_cast<ConnectionRun*>(userData);
        auto& self = run.owner;

        try
        {
            if (!self.IsReceiving() || !self.PrepareOutputPool(run, frame) || !self.IsReceiving())
            {
                return;
            }

            const HRESULT result = self.SubmitDecodedFrame(run, frame);

            if (FAILED(result))
            {
                self.RequestStop(result);
            }
        }
        catch (const std::bad_alloc&)
        {
            self.RequestStop(E_OUTOFMEMORY);
        }
        catch (...)
        {
            self.RequestStop(E_FAIL);
        }
    }

    void ClientSession::OnDecoderError(NvDecErrorCode errorCode, void* userData) noexcept
    {
        // 출력 부족은 일시적인 알림이며, 치명적인 오류만 종료로 전달한다.
        if (errorCode == NvDecErrorCode::None ||
            errorCode == NvDecErrorCode::OutputUnavailable ||
            errorCode == NvDecErrorCode::OutputNotConsumed)
        {
            return;
        }

        auto& run = *static_cast<ConnectionRun*>(userData);
        run.owner.RequestStop(ToDecoderHResult(run.decoder.GetLastErrorInfo()));
    }

    void ClientSession::OnFrameReturned(void* userData, const D3D11ImageView::FrameReturnInfo& info) noexcept
    {
        auto& run = *static_cast<ConnectionRun*>(userData);
        auto& self = run.owner;

        // 복사, 교체, 취소, 실패 모두 하나의 참조를 반납한다.
        const bool failed = info.m_reason == D3D11ImageView::FrameReturnReason::Failed || FAILED(info.m_result);

        if (failed)
        {
            self.RequestStop(FAILED(info.m_result) ? info.m_result : E_FAIL);
        }

        if (!ReturnFrame(run, info.m_frame))
        {
            self.RequestStop(E_UNEXPECTED);
            return;
        }

        if (!failed && 
            info.m_reason == D3D11ImageView::FrameReturnReason::Copied &&
            run.fitOnCopy && self.IsReceiving())
        {
            run.fitOnCopy = false;
            self.MarkConnected();
            self.m_fitPending.store(true);
            SetEvent(self.m_changed);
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

    bool ClientSession::PrepareOutputPool(ConnectionRun& run, const D3D11NvDecoder::Frame& frame)
    {
        // 같은 세대의 일반 프레임은 제어 스레드를 거치지 않는다.
        if (run.viewerGeneration != 0 && frame.poolGeneration == run.pool.generation)
        {
            return true;
        }

        if (!run.decoder.GetSharedOutputPool(run.pool) ||
            run.pool.generation == 0 ||
            run.pool.generation != frame.poolGeneration ||
            run.pool.count != OutputSlotCount)
        {
            RequestStop(E_UNEXPECTED);
            return false;
        }

        // 이 콜백이 반환되기 전까지 디코더가 원본 프레임과 Legacy 핸들을 유지한다.
        auto expected = ControlRequest::Idle;

        if (!m_control.compare_exchange_strong(expected, ControlRequest::RegisterPool))
        {
            if (expected != ControlRequest::Stop)
            {
                RequestStop(E_UNEXPECTED);
            }

            return false;
        }

        m_control.notify_all();
        m_control.wait(ControlRequest::RegisterPool);

        return m_control.load() == ControlRequest::Idle && run.viewerGeneration != 0;
    }

    HRESULT ClientSession::RegisterOutputPool(ConnectionRun& run)
    {
        // 디코더의 출력 풀 세대와 ImageView가 발급하는 세대는 서로 독립적이다.
        const HRESULT result = UnregisterOutputPool(run);

        if (FAILED(result))
        {
            return result;
        }

        std::array<D3D11ImageView::TexturePoolSlot, OutputSlotCount> slots{};

        for (std::uint32_t index = 0; index < OutputSlotCount; ++index)
        {
            slots[index].m_sharedHandle = run.pool.handles[index];
            slots[index].m_acquireKey = 0;
            slots[index].m_releaseKey = 0;
        }

        run.fitOnCopy = true;

        return m_viewer.RegisterLegacyTexturePool(
            slots,
            &ClientSession::OnFrameReturned,
            &run,
            run.viewerGeneration);
    }

    HRESULT ClientSession::UnregisterOutputPool(ConnectionRun& run)
    {
        // 성공 시 이 세대의 반환 콜백은 모두 종료되어 있다.
        if (run.viewerGeneration == 0)
        {
            return S_OK;
        }

        const HRESULT result = m_viewer.UnregisterTexturePool(run.viewerGeneration);

        if (SUCCEEDED(result))
        {
            run.viewerGeneration = 0;
        }

        return result;
    }

    HRESULT ClientSession::SubmitDecodedFrame(ConnectionRun& run, const D3D11NvDecoder::Frame& frame)
    {
        // 슬롯을 재사용해도 이전 제출과 구분할 수 있도록 매번 새 순번을 발급한다.
        if (frame.slot >= OutputSlotCount ||
            frame.sharedHandle != run.pool.handles[frame.slot] ||
            frame.poolGeneration != run.pool.generation ||
            run.viewerGeneration == 0)
        {
            return E_UNEXPECTED;
        }

        D3D11ImageView::SharedFrameId id{};
        id.m_poolGeneration = run.viewerGeneration;
        id.m_slotIndex = frame.slot;
        id.m_sequence = ++run.sequence;

        if (id.m_sequence == 0)
        {
            return HRESULT_FROM_WIN32(ERROR_ARITHMETIC_OVERFLOW);
        }

        {
            std::lock_guard<std::mutex> lock(run.framesMutex);
            auto& entry = run.pending[frame.slot];

            if (entry.frame != nullptr || !run.decoder.RetainFrame(frame))
            {
                return E_UNEXPECTED;
            }

            entry = { &frame, id };
        }

        // 반환 콜백이 SubmitTextureFrame보다 먼저 끝날 수 있으므로 잠금 밖에서 제출한다.
        HRESULT result = E_FAIL;

        try
        {
            result = m_viewer.SubmitTextureFrame(id);
        }
        catch (...)
        {
            (void)ReturnFrame(run, id);
            throw;
        }

        if (result != S_OK)
        {
            // 접수 실패 시 반환 콜백은 없으므로 제출자가 회수한다.
            if (!ReturnFrame(run, id))
            {
                return E_UNEXPECTED;
            }

            return FAILED(result) ? result : E_UNEXPECTED;
        }

        return S_OK;
    }

    bool ClientSession::ReturnFrame(ConnectionRun& run, const D3D11ImageView::SharedFrameId& id)
    {
        // 같은 슬롯의 이전 제출에 대한 반환이 새 프레임을 해제하지 않도록 한다.
        if (id.m_slotIndex >= OutputSlotCount)
        {
            return false;
        }

        const D3D11NvDecoder::Frame* frame = nullptr;

        {
            std::lock_guard<std::mutex> lock(run.framesMutex);
            auto& entry = run.pending[id.m_slotIndex];

            if (!entry.frame ||
                entry.id.m_poolGeneration != id.m_poolGeneration ||
                entry.id.m_sequence != id.m_sequence)
            {
                return false;
            }

            frame = entry.frame;
            entry = {};
        }

        // DLL은 const 참조로 빌려주지만 반납 시에는 원본 슬롯의 비상수 포인터를 받는다.
        run.decoder.ReleaseFrame(const_cast<D3D11NvDecoder::Frame*>(frame));

        return true;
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
