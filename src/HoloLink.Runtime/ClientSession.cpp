#include "ClientSession.h"

#include <d3d11_1.h> // for ID3D11Device1

#include <algorithm> // for std::min
#include <chrono> // for std::chrono::steady_clock, std::chrono::duration, std::chrono::microseconds, std::chrono::milliseconds, std::chrono::seconds
#include <optional> // for std::optional, std::nullopt
#include <array>     // for std::array
#include <mutex>     // for std::lock_guard, std::mutex, std::unique_lock
#include <cstdint>   // for std::int32_t, std::uint8_t, std::uint16_t, std::uint32_t, std::uint64_t
#include <exception> // for std::terminate
#include <new>       // for std::bad_alloc
#include <thread>    // for std::jthread
#include <utility>   // for std::move

#pragma comment(lib, "User32.lib")

namespace HoloLink
{
    namespace
    {
        constexpr auto StreamInfoTimeout = std::chrono::seconds(5);
        constexpr auto InitialIdrTimeout = std::chrono::seconds(5);
        constexpr auto RecoveryTimeout = std::chrono::seconds(3);
        constexpr auto RetryInterval = std::chrono::milliseconds(500);
        constexpr std::uint32_t MaxRetries = 3;
    }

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

        return m_viewer.CreateDisplayOnly(parent, bounds);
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

        FinishConnection();

        const HRESULT renderResult = m_renderResult.load();

        if (FAILED(renderResult))
        {
            return renderResult;
        }

        if (GetWindow() == nullptr)
        {
            return HRESULT_FROM_WIN32(ERROR_INVALID_WINDOW_HANDLE);
        }

        try
        {
            IOCPNetwork::ClientOptions options{};

            options.serverAddress = serverAddress;
            options.port = port;
            options.network.heartbeatInterval = std::chrono::seconds(1);

            options.network.maxRecvPacketSize = Protocol::MaxWirePacketBytes;
            options.network.maxSendPacketSize = Protocol::MaxWirePacketBytes;
            options.network.maxPacketPoolBytes = 64 * 1024 * 1024;
            options.network.maxPendingJobs = 1024;
            options.network.maxPendingPacketBytes = 32 * 1024 * 1024;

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

            // 제어 스레드 생성 후 내부에서 연결 수행
            m_worker = std::jthread(
                [this, options = std::move(options)]() mutable
                {
                    RunConnection(std::move(options));
                });

            return S_OK;
        }
        catch (const std::bad_alloc&)
        {
            HRESULT expected = S_OK;
            m_connectionResult.compare_exchange_strong(expected, E_OUTOFMEMORY);
        }
        catch (...)
        {
            HRESULT expected = S_OK;
            m_connectionResult.compare_exchange_strong(expected, E_FAIL);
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
            FinishConnection();

            // 연결하지 않은 상태에서도 ImageView의 렌더 오류가 발생할 수 있다.
            if (FAILED(m_renderResult.load()))
            {
                // 종료된 렌더러는 ClearImage를 처리할 수 없어 마지막 영상을 창과 함께 숨긴다.
                if (const HWND window = m_viewer.GetWindow(); window && IsWindowVisible(window))
                {
                    ShowWindow(window, SW_HIDE);
                }

                state = HoloLinkConnectionState::Faulted;

                m_state.store(state);
            }
        }

        return state;
    }

    std::optional<ClientSession::Statistics> ClientSession::GetStatistics() noexcept
    {
        Statistics result{};
        {
            std::lock_guard<std::mutex> lock(m_controlMutex);

            if (m_state.load() != HoloLinkConnectionState::Connected ||
                m_statistics.snapshot.stream.epoch == Protocol::InvalidEpoch)
            {
                return std::nullopt;
            }

            // 연결 직후나 연속 조회 시 짧은 구간으로 계산한 값이 튀지 않게 한다.
            auto& window = m_statistics;
            const auto now = std::chrono::steady_clock::now();
            const auto elapsed = now - window.startedAt;

            if (elapsed >= std::chrono::milliseconds(500))
            {
                const double seconds = std::chrono::duration<double>(elapsed).count();
                const auto presented = m_viewer.GetPresentedFrameCount();

                window.snapshot.presentedFps = static_cast<double>(presented - window.presentedAtStart) / seconds;
                window.snapshot.receivedMbps = static_cast<double>(window.receivedBytes) * 8.0 / 1'000'000.0 / seconds;
                window.snapshot.hasRates = true;
                window.startedAt = now;
                window.presentedAtStart = presented;
                window.receivedBytes = 0;
            }

            result = window.snapshot;
        }

        // 엔진의 세션 락과 제어 락을 중첩하지 않는다. 첫 응답 전에는 RTT만 비어 있다.
        std::chrono::microseconds elapsed{};
        if (m_client.TryGetRoundTripTime(elapsed))
        {
            result.roundTripTime = elapsed;
        }

        if (m_state.load() != HoloLinkConnectionState::Connected)
        {
            return std::nullopt;
        }

        return result;
    }

    void ClientSession::FinishConnection()
    {
        // 종료 알림보다 재연결이 먼저 와도 이전 연결의 마지막 화면을 한 번만 지운다.
        if (!m_worker.joinable())
        {
            return;
        }

        m_worker.join();

        if (m_viewer.GetWindow() && SUCCEEDED(m_renderResult.load()))
        {
            const HRESULT result = m_viewer.ClearImage();

            if (FAILED(result))
            {
                RecordRenderError(result);
            }
        }
    }

    void ClientSession::RunConnection(IOCPNetwork::ClientOptions options) noexcept
    {
        // 디코더와 ImageView 콜백이 참조하는 run을 종료 처리까지 유지한다.
        try
        {
            ConnectionRun run(*this);

            // 시작 과정에서 예외가 나도 run이 살아 있을 때 작업을 정리한다.
            HRESULT result = E_FAIL;

            try
            {
                result = StartConnection(run, options);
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
            }
            else if (IsReceiving())
            {
                WaitForControlRequests(run);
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

    HRESULT ClientSession::StartConnection(ConnectionRun& run, const IOCPNetwork::ClientOptions& options)
    {
        // 초기화 도중 연결 취소가 들어오면 다음 단계로 넘어가지 않는다.
        if (!IsReceiving())
        {
            return S_FALSE;
        }

        HRESULT result = InitializeDecodeEngine();

        if (FAILED(result) || !IsReceiving())
        {
            return result;
        }

        result = InitializeDecoder();

        if (FAILED(result) || !IsReceiving())
        {
            return result;
        }

        result = StartDecoder(run);

        if (FAILED(result) || !IsReceiving())
        {
            return result;
        }

        // 첫 스트림 정보가 오지 않는 연결도 무기한 유지하지 않는다.
        m_idrWait = {};
        m_idrWait.deadline = IdrWait::Clock::now() + StreamInfoTimeout;
        const auto started = m_client.Start(options, CreateCallbacks());

        return started ? S_OK : ToStartHResult(started);
    }

    StreamingClient::Callbacks ClientSession::CreateCallbacks()
    {
        // 네트워크 콜백과 현재 연결의 디코더를 연결한다.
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

    bool ClientSession::PostControlRequest(ControlRequest request) noexcept
    {
        // 제어 스레드가 조건을 검사하고 잠들기 사이에 알림을 놓치지 않도록 한다.
        {
            std::lock_guard<std::mutex> lock(m_controlMutex);
            auto idle = ControlRequest::Idle;
            if (!m_control.compare_exchange_strong(idle, request))
            {
                return false;
            }
        }

        m_controlChanged.notify_one();

        return true;
    }

    void ClientSession::BeginIdrWait(std::uint64_t epoch, bool initial) noexcept
    {
        if (m_idrWait.epoch != Protocol::InvalidEpoch)
        {
            // 이미 IDR 대기 중인지 확인, 최초 대기 진입 시점 상태 유지
            return;
        }

        // IDR 을 기다려야하는 스트림 Epoch 를 기록.
        const auto now = IdrWait::Clock::now();
        m_idrWait.epoch = epoch;
        m_idrWait.deadline = now + (initial ? InitialIdrTimeout : RecoveryTimeout);
        
        // StreamReady 를 보내면 IDR 생성된 첫 프레임을 받으므로 추가 RetryInterval 만큼 기다린다.
        // 만약 스트리밍 중 발생된 문제라면 QueueFull 이나 프레임 누락이므로
        // 즉시 RequestKeyFrame 전송 필요하므로 now 로 설정한다.
        m_idrWait.nextRequest = initial ? now + RetryInterval : now;
        m_idrWait.remaining = initial ? MaxRetries : MaxRetries + 1;

        // 제어스레드에 상태 변경을 알려 RequestKeyFrame 을 호출하도록 한다.
        m_controlChanged.notify_one();
    }

    void ClientSession::WaitForControlRequests(ConnectionRun& run) noexcept
    {
        // 평소에는 무기한 대기하고 최초 수신과 복구 중에만 기한을 사용한다.
        using Clock = IdrWait::Clock;
        for (;;)
        {
            std::unique_lock<std::mutex> lock(m_controlMutex);

            if (!IsReceiving())
            {
                break;
            }

            if (m_control.load() == ControlRequest::Idle)
            {
                const auto now = Clock::now();
                if (now >= m_idrWait.deadline)
                {
                    // IDR 복구 제한 시간을 넘기는 경우 연결 종료
                    // 스트리밍 정상 상태에서는 deadline 이 max 값으로 설정되어
                    // 있으므로 이곳을 타지 않는다.
                    lock.unlock();
                    RequestStop(HRESULT_FROM_WIN32(ERROR_TIMEOUT));
                    break;
                }

                if (now >= m_idrWait.nextRequest)
                {
                    // BeginIdrWait 에서 설정한 요청 시각에 도달한 경우
                    // IDR 프레임 요청 패킷을 서버로 보낸다.
                    const auto epoch = m_idrWait.epoch;

                    --m_idrWait.remaining;

                    // 다음 요청 시각 업데이트 및 요청 횟수 감소
                    // Retry 회수가 바닥나면 max 로 설정하여 이 조건문을 못타도록 한다.
                    // 즉, Retry 회수 + 시간 이내에는 반복하여 IDR 을 요청한다.
                    m_idrWait.nextRequest = m_idrWait.remaining == 0
                        ? Clock::time_point::max()
                        : now + RetryInterval;

                    lock.unlock();
                    if (IsReceiving() && !m_client.RequestKeyFrame(epoch))
                    {
                        RequestStop(HRESULT_FROM_WIN32(ERROR_CONNECTION_ABORTED));
                    }

                    continue;
                }

                // 제어 스레드가 다음에 언제 깨어나야 하는지 시각 결정.
                // deadline — 복구 실패를 판단할 시각
                // nextRequest — 다음 IDR 요청을 보낼 시각
                const auto wakeAt = (std::min)(m_idrWait.deadline, m_idrWait.nextRequest);
                if (wakeAt == Clock::time_point::max())
                {
                    // 정상 스트리밍 상태에서는 두 값 모두 max 이므로
                    // 이 조건문을 만족하여 제어 스레드가 대기하도록 한다.
                    m_controlChanged.wait(lock);
                }
                else
                {
                    // IDR 요청이나 제한 시간이 설정된 경우에는
                    // wakeAt 만큼 대기 후 스레드가 깨어나도록 한다.
                    m_controlChanged.wait_until(lock, wakeAt);
                }

                continue;
            }

            if (m_control.load() != ControlRequest::RegisterPool)
            {
                // IDR 처리 관련은 여기서 빠져나가도록 한다.
                break;
            }

            // 여기서부터는 RegisterPool 요청이 들어왔을 때를 처리한다.
            // 디코더 콜백은 등록 결과가 나올 때까지 공유 핸들을 유지한다.
            lock.unlock();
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
                    HRESULT expected = S_OK;
                    m_connectionResult.compare_exchange_strong(expected, result);
                }

                // 등록 중에는 제어 스레드만 요청을 완료할 수 있다. 핸들을 빌려준 콜백을 먼저 깨우지 않는다.
                static_cast<void>(PostControlRequest(ControlRequest::Stop));

                SetEvent(m_changed);

                return;
            }
        }
    }

    HRESULT ClientSession::InitializeDecodeEngine()
    {
        // CUDA Interop에 사용할 디코더 전용 D3D11 장치를 초기화한다.
        RenderEngineConfig config{};

        config.initDebugLayer = false;
        config.initD3D = true;
        config.initD2D = false;
        config.initFontManager = false;

        if (!m_decodeEngine.SetImmediateContextGateEnabled(true))
        {
            return E_FAIL;
        }

        if (!m_decodeEngine.Initialize(config))
        {
            return E_FAIL;
        }

        if (m_decodeEngine.GetD3DDevice() == nullptr)
        {
            return E_POINTER;
        }

        return S_OK;
    }

    HRESULT ClientSession::InitializeDecoder()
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

        if (!m_decoder.Initialize(
            m_decodeEngine.GetD3DDevice(),
            config,
            m_decodeEngine.GetImmediateContextGate()))
        {
            return ToDecoderHResult(m_decoder.GetLastErrorInfo());
        }

        return S_OK;
    }

    HRESULT ClientSession::StartDecoder(ConnectionRun& run)
    {
        // 워커에 새 큐를 연결하기 전에 이번 연결의 콜백을 등록한다.
        m_decoder.SetFrameCallback(&ClientSession::OnDecodedFrame, &run);
        m_decoder.SetErrorCallback(&ClientSession::OnDecoderError, this);

        if (!m_decoder.StartDecodeThread())
        {
            return ToDecoderHResult(m_decoder.GetLastErrorInfo());
        }

        return S_OK;
    }

    void ClientSession::ShutdownConnection(ConnectionRun& run)
    {
        // 등록을 기다리는 디코더를 먼저 깨워 작업 중지와 맞물린 대기를 방지한다.
        m_control.store(ControlRequest::Stop);
        m_control.notify_all();

        const auto result = m_client.Stop();

        if (result == IOCPNetwork::StopResult::InvalidCallContext)
        {
            std::terminate();
        }

        m_decoder.StopDecodeThread();

        const HRESULT poolResult = UnregisterOutputPool(run);

        if (FAILED(poolResult))
        {
            // HWND는 UI가 소유한다. 렌더 콜백과 GPU 자원 정리만 기다린다.
            m_viewer.AbortRendering(poolResult);
            RecordRenderError(poolResult);
            run.viewerGeneration = 0;
        }

        // 디코딩 작업과 ImageView 반환 콜백이 끝난 뒤에만 남은 참조를 회수한다.
        for (auto& entry : run.pending)
        {
            if (entry.frame)
            {
                m_decoder.ReleaseFrame(const_cast<D3D11NvDecoder::Frame*>(entry.frame));
                entry = {};
            }
        }

        // 디코더의 CUDA 자원을 먼저 정리하고 엔진 객체와 게이트는 유지한다.
        m_decoder.Destroy();
        m_decodeEngine.Shutdown();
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

        std::lock_guard<std::mutex> lock(m_controlMutex);
        // ImageView는 연결 간에 재사용하므로 현재 누적값부터 새 구간을 시작한다.
        m_statistics = {};
        m_statistics.snapshot.stream = info;
        m_statistics.startedAt = std::chrono::steady_clock::now();
        m_statistics.presentedAtStart = m_viewer.GetPresentedFrameCount();

        BeginIdrWait(info.epoch, true);

        return true;
    }

    bool ClientSession::OnEncodedFrame(const Protocol::EncodedFrameView& frame) noexcept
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

        std::unique_lock<std::mutex> lock(m_controlMutex);

        // IDR 대기나 디코더 큐 포화로 버리더라도 이미 수신한 영상 본문이다.
        m_statistics.receivedBytes += frame.data.size();

        // 누락 직후 프레임 자체가 IDR이면 별도 요청 없이 그 자리에서 재동기화한다.
        if (!frame.isIdr)
        {
            if (frame.discontinuity)
            {
                // IDR 프레임도 아닌데 프레임ID 순서가 연속적이지 않은 경우
                // IDR 을 새롭게 요청한다.
                BeginIdrWait(frame.epoch, false);
            }

            if (m_idrWait.epoch != Protocol::InvalidEpoch)
            {
                // IDR 설정이 완료되면 epoch 가 InvalidEpoch 가 아니므로
                // 이 조건을 빠져나가 다음 IDR 프레임 수신을 대기하도록 한다.
                return true;
            }
        }

        NvDecPacket packet{};
        packet.data = reinterpret_cast<const std::uint8_t*>(frame.data.data());
        packet.size = frame.data.size();
        packet.timestamp = frame.frameId;

        const auto result = m_decoder.TryEnqueuePacket(packet);
        if (result == NvDecEnqueueResult::Success)
        {
            if (frame.isIdr && m_idrWait.epoch != Protocol::InvalidEpoch)
            {
                // IDR 대기 상태 해제, 초기화
                m_idrWait = {};
                m_controlChanged.notify_one();
            }

            return true;
        }

        if (result == NvDecEnqueueResult::QueueFull)
        {
            // Decoder Pool 이 꽉 찬 경우에는 IDR 을 요청한다.
            BeginIdrWait(frame.epoch, false);

            return true;
        }

        lock.unlock();

        HRESULT error = E_UNEXPECTED;
        switch (result)
        {
        case NvDecEnqueueResult::InvalidPacket:
            error = HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
            break;
        case NvDecEnqueueResult::PacketTooLarge:
            error = HRESULT_FROM_WIN32(ERROR_FILE_TOO_LARGE);
            break;
        case NvDecEnqueueResult::OutOfMemory:
            error = E_OUTOFMEMORY;
            break;
        case NvDecEnqueueResult::DecoderFaulted:
            error = ToDecoderHResult(m_decoder.GetLastErrorInfo());
            break;
        case NvDecEnqueueResult::NotRunning:
            error = HRESULT_FROM_WIN32(ERROR_INVALID_STATE);
            break;
        default:
            break;
        }

        RequestStop(error);

        return false;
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

        auto& self = *static_cast<ClientSession*>(userData);
        self.RequestStop(ToDecoderHResult(self.m_decoder.GetLastErrorInfo()));
    }

    void ClientSession::OnFrameReturned(void* userData, const D3D11ImageView::FrameReturnInfo& info) noexcept
    {
        auto& run = *static_cast<ConnectionRun*>(userData);
        auto& self = run.owner;

        // 복사, 교체, 취소, 실패 모두 하나의 참조를 반납한다.
        const bool failed = info.m_reason == D3D11ImageView::FrameReturnReason::Failed || FAILED(info.m_result);

        if (failed)
        {
            self.RecordRenderError(FAILED(info.m_result) ? info.m_result : E_FAIL);
        }

        if (!self.ReturnFrame(run, info.m_frame, failed))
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
        static_cast<ClientSession*>(userData)->RecordRenderError(result);
    }

    void ClientSession::RecordRenderError(HRESULT result) noexcept
    {
        // 최초 세션 오류와 재연결을 막는 렌더 오류를 별도로 보존한다.
        HRESULT expected = S_OK;
        if (FAILED(result) && m_renderResult.compare_exchange_strong(expected, result))
        {
            expected = S_OK;
            m_connectionResult.compare_exchange_strong(expected, result);
            RequestStop();
            SetEvent(m_changed);
        }
    }

    bool ClientSession::PrepareOutputPool(ConnectionRun& run, const D3D11NvDecoder::Frame& frame)
    {
        // 같은 세대의 일반 프레임은 제어 스레드를 거치지 않는다.
        if (run.viewerGeneration != 0 && frame.poolGeneration == run.pool.generation)
        {
            // 이미 등록된 경우 generation 이 0 이 아닐 것이다.
            return true;
        }

        // 최초 1회 등록 진행.
        if (!m_decoder.GetSharedOutputPool(run.pool) ||
            run.pool.generation == 0 ||
            run.pool.generation != frame.poolGeneration ||
            run.pool.count != OutputSlotCount)
        {
            RequestStop(E_UNEXPECTED);
            return false;
        }

        // 이 콜백이 반환되기 전까지 디코더가 원본 프레임과 Legacy 핸들을 유지한다.
        if (!PostControlRequest(ControlRequest::RegisterPool))
        {
            if (m_control.load() != ControlRequest::Stop)
            {
                RequestStop(E_UNEXPECTED);
            }

            return false;
        }

        // 제어 스레드에서 등록을 마무리한 후 Idle 상태로 변경하는 것을 대기한다.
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

            // 디코더에 프레임 참조 유지 요청
            if (entry.frame != nullptr || !m_decoder.RetainFrame(frame))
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

    bool ClientSession::ReturnFrame(ConnectionRun& run, const D3D11ImageView::SharedFrameId& id, bool retire)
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

        // 참조는 즉시 반납해 풀 재구성 대기를 풀고 실패한 슬롯만 재사용에서 제외한다.
        if (retire)
        {
            m_decoder.RetireFrame(*frame);
        }
        else
        {
            m_decoder.ReleaseFrame(const_cast<D3D11NvDecoder::Frame*>(frame));
        }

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
        {
            std::lock_guard<std::mutex> lock(m_controlMutex);
            m_statistics = {};
        }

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
