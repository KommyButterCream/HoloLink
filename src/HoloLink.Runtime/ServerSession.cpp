#include "ServerSession.h"

#include <winsock2.h> // for IN_ADDR, AF_INET
#include <ws2tcpip.h> // for InetPtonA
#include <d3d11_1.h>   // for ID3D11Device1
#include <dxgi.h>      // for IDXGIDevice, IDXGIAdapter, DXGI_ADAPTER_DESC
#include <wrl/client.h> // for Microsoft::WRL::ComPtr

#include <algorithm> // for std::min, std::max
#include <chrono> // for std::chrono::steady_clock, std::chrono::milliseconds
#include <cstdint> // for std::int32_t, std::uint32_t, std::uint64_t
#include <memory>  // for std::make_unique
#include <mutex>   // for std::lock_guard, std::mutex, std::unique_lock
#include <new>     // for std::bad_alloc
#include <span>    // for std::span, std::as_bytes
#include <utility> // for std::move
#include <vector>  // for std::vector

#pragma comment(lib, "User32.lib")
#pragma comment(lib, "Ws2_32.lib")

// 캡처와 인코더가 동일한 Keyed Mutex 키를 사용해야 한다.
static_assert(FRAME_POOL_MUTEX_KEY == NVENC_SHARED_INPUT_MUTEX_KEY);

namespace HoloLink
{
	HRESULT ServerSession::CheckAccess() const noexcept
	{
		// 미리보기 공개 API 호출을 생성한 UI 스레드에 한정한다.
		return GetCurrentThreadId() == m_uiThreadId ? S_OK : RPC_E_WRONG_THREAD;
	}

    HRESULT ServerSession::Create(
        HWND parent,
        std::int32_t width,
        std::int32_t height)
    {
        // 부모의 클라이언트 영역을 채우는 영상 창을 생성한다.
        if (width <= 0 || height <= 0)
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

        const HRESULT result = m_viewer.SetRenderErrorCallback(&ServerSession::OnRenderError, this);

        return FAILED(result) ? result : m_viewer.CreateDisplayOnly(parent, bounds);
    }

    HRESULT ServerSession::Destroy() noexcept
    {
        // 캡처와 모든 사용권의 정리가 끝나기 전에는 객체를 삭제하지 않는다.
        if (m_run)
        {
            return HRESULT_FROM_WIN32(ERROR_BUSY);
        }

        return m_viewer.Destroy();
    }

    HRESULT ServerSession::Fit() noexcept
    {
        // 현재 이미지가 영상 영역에 맞도록 카메라 조정을 요청한다.
        return m_viewer.FitImage();
    }

    HWND ServerSession::GetWindow() const noexcept
    {
        // 영상 창의 소유권은 ImageView에 유지한다.
        return m_viewer.GetWindow();
    }

    HRESULT ServerSession::GetLastResult() const noexcept
    {
        // 렌더 스레드에서 발생한 비동기 오류도 포함해 조회한다.
        const HRESULT result = m_captureResult.load();

        return FAILED(result) ? result : m_viewer.GetLastResult();
    }

    std::uint32_t ServerSession::GetClientCount() const
    {
        // 실행 객체가 없는 경우 연결된 클라이언트도 없다.
        if (!m_run)
        {
            return 0;
        }

        return static_cast<std::uint32_t>(m_run->server.GetClientCount());
    }

    bool ServerSession::DisconnectDevice(std::uint64_t epoch, IOCPNetwork::ConnectionId id)
    {
        return m_run && m_run->server.DisconnectClient(id, HoloLinkActivityKind::Removed, epoch);
    }

    HRESULT ServerSession::GetConnectedDevices(
        HoloLinkConnectedDevice* devices, 
        std::uint32_t capacity, 
        std::uint32_t& count) const
    {
        // 공유 전과 종료 후에는 빈 목록을 반환한다.
        count = 0;
        if (!m_run)
        {
            return S_OK;
        }

        count = static_cast<std::uint32_t>(m_run->server.CopyConnectedDevices({ devices, capacity }));

        return devices && count > capacity ? HRESULT_FROM_WIN32(ERROR_INSUFFICIENT_BUFFER) : S_OK;
    }

    HRESULT ServerSession::StartCapture(std::uint32_t outputIndex, std::uint32_t targetFps)
    {
        // 미리보기는 네트워크를 열지 않는다.
        auto run = std::make_unique<CaptureRun>();
        run->captureConfig.outputIndex = outputIndex;
        run->captureConfig.targetFps = targetFps;

        return StartRun(std::move(run));
    }

    HRESULT ServerSession::StartSharing(const HoloLinkServerConfig& config)
    {
        // UI를 거치지 않는 호출도 동일한 송출 범위와 IPv4 형식을 지켜야 한다.
        IN_ADDR address{};
        if (!config.bindAddress || InetPtonA(AF_INET, config.bindAddress, &address) != 1 ||
            config.port == 0 || config.bitrateBps < 4'000'000 || config.bitrateBps > 100'000'000 ||
            !config.display.monitor || !config.display.deviceName[0] ||
            !Protocol::IsValidFrameSize(config.display.width, config.display.height))
        {
            return E_INVALIDARG;
        }

        if (config.display.rotationDegrees != 0)
        {
            return DXGI_ERROR_UNSUPPORTED;
        }

        auto run = std::make_unique<CaptureRun>();
        run->display = config.display;
        run->captureConfig.outputIndex = config.display.outputIndex;
        run->captureConfig.targetFps = config.targetFps;
        run->bitrateBps = config.bitrateBps;

        // ServerOptions의 std::string으로 복사한 뒤에만 비동기 실행을 시작한다.
        auto& options = run->serverOptions;
        options.bindAddress = config.bindAddress;
        options.port = config.port;
        options.maxConnections = 8;
        options.network.maxPacketPoolBytes = 128 * 1024 * 1024;
        options.network.maxSendPacketSize = Protocol::MaxWirePacketBytes;
        options.network.maxPendingSendPackets = 1024;
        options.network.maxPendingSendBytes = 32 * 1024 * 1024;

        return StartRun(std::move(run));
    }

    HRESULT ServerSession::StartRun(std::unique_ptr<CaptureRun> run)
    {
        // 미리보기와 송출은 같은 수명 관리 경로에서 실행한다.
        if (m_run)
        {
            return HRESULT_FROM_WIN32(ERROR_BUSY);
        }

        if (!IsWindow(m_viewer.GetWindow()))
        {
            return E_UNEXPECTED;
        }

        if (run->captureConfig.targetFps == 0 || run->captureConfig.targetFps > Protocol::MaxFps)
        {
            return E_INVALIDARG;
        }

        const HRESULT renderResult = m_renderResult.load();
        if (FAILED(renderResult))
        {
            return renderResult;
        }

        const HRESULT viewerResult = m_viewer.GetLastResult();

        if (FAILED(viewerResult))
        {
            return viewerResult;
        }

        m_captureResult.store(S_OK);

        m_firstFrame = true;
        m_fitPending.store(false);

        {
            std::lock_guard<std::mutex> lock(m_controlMutex);
            m_controlWake = false;
        }
        m_retryKeyFrame.store(false);

        m_run = std::move(run);
        m_phase.store(WorkerPhase::Initializing);

        // 창의 렌더 오류가 시작 준비와 겹쳤다면 새 워커를 만들지 않는다.
        const HRESULT pendingFailure = m_renderResult.load();
        if (FAILED(pendingFailure))
        {
            m_run.reset();
            m_phase.store(WorkerPhase::Finished);
            RecordCaptureError(pendingFailure);
            SetEvent(m_changed);

            return pendingFailure;
        }

        try
        {
            // 무거운 초기화 작업은 별도의 제어 스레드에서 수행하도록 한다.
            // UI 스레드가 멈춰 딜레이가 발생되는 것을 예방한다.
            m_run->worker = std::jthread([this]()
            {
                RunCapture(*m_run);
            });
        }
        catch (...)
        {
            m_phase.store(WorkerPhase::Finished);
            m_run.reset();

            throw;
        }

        return S_OK;
    }

    void ServerSession::StopCapture()
    {
        RequestStop();
    }

    void ServerSession::RequestStop() noexcept
    {
        // 실제 종료는 제어 스레드에서 수행하고 호출자는 상태만 변경한다.
        auto current = m_phase.load();

        while (current == WorkerPhase::Initializing || current == WorkerPhase::Capturing)
        {
            if (m_phase.compare_exchange_weak(current, WorkerPhase::Stopping))
            {
                NotifyControlThread();

                SetEvent(m_changed);

                return;
            }
        }
    }

    void ServerSession::NotifyControlThread() noexcept
    {
        // 대기 전에 발생한 요청도 유실되지 않도록 상태를 먼저 기록한다.
        {
            std::lock_guard<std::mutex> lock(m_controlMutex);
            m_controlWake = true;
        }
        m_controlChanged.notify_one();
    }

    void ServerSession::WaitForControlRequests(CaptureRun& run)
    {
        // 서버의 제어 스레드가 캡처를 진행하는 동안 클라이언트의 요청과 제한 시간을 관리

        using Clock = std::chrono::steady_clock;
        
        // 여러 IDR 요청을 모으기 위한 8ms 대기 시간
        constexpr auto batchWindow = std::chrono::milliseconds(8);
        // 새로운 IDR 요청 처리 간 최소 간격 100ms
        constexpr auto minInterval = std::chrono::milliseconds(100);
        // 예약된 IDR 제출 시각
        auto submitAt = Clock::time_point::max();
        // 다음 IDR 요청을 처리할 수 있는 가장 빠른 시각
        auto nextAllowed = Clock::time_point::min();
        auto checkAt = Clock::time_point::min();

        while (m_phase.load() == WorkerPhase::Capturing)
        {
            // 준비 시간 초과 클라이언트 연결 종료, 준비 중인 클라이언트 중 가장 가까운 제한 시각 반환
            const auto readyBy = run.server.ExpireUnreadyClients();

            // 클라이언트들의 대기 송신량을 조회하여 느린 클라이언트인 경우 연결 해제
            if (checkAt == Clock::time_point::max() || Clock::now() >= checkAt)
            {
                checkAt = run.server.CheckSendBacklog();
            }

            // 준비 기한, IDR 제출, 적체 점검 중 가장 이른 시각까지 대기한다.
            const auto deadline = (std::min)((std::min)(readyBy, submitAt), checkAt);

            {
                std::unique_lock<std::mutex> lock(m_controlMutex);

                if (deadline == Clock::time_point::max())
                {
                    // 준비 기한, 송신 점검, IDR 예약이 모두 없으면 알림만 기다린다.
                    m_controlChanged.wait(lock, [this] { return m_controlWake; });
                }
                else
                {
                    // 예약된 작업이 있는 경우 deadline 만큼 대기 후 처리 재시도
                    m_controlChanged.wait_until(lock, deadline, [this] { return m_controlWake; });
                }

                m_controlWake = false;
            }

            if (m_phase.load() != WorkerPhase::Capturing)
            {
                // 대기 중 사용자가 중지 버튼을 누른 경우 IDR 처리 같은게 불필요하므로
                // 대기를 종료하고 리소스를 정리하도록 한다.
                break;
            }

            // 클라이언트로부터 IDR 요청이 들어 왔거나 아직 예약된 IDR 제출이 있는 경우
            const auto now = Clock::now();
            if (run.server.ConsumeKeyFrameRequest() && submitAt == Clock::time_point::max())
            {
                // 제출 시각 설정
                // 이때, batchWindow(8ms) 시간 동안 IDR 요청을 모아서
                // batchWindow 에 한번씩 IDR 을 생성하도록 한다.
                // 매번 생성하면 IDR 프레임은 P 프레임보다 크기가 크므로 불필요한 부하가 발생될 수 있다.
                submitAt = (std::max)(nextAllowed, now + batchWindow);
            }

            // IDR 제출 시각에 도달한 경우
            const bool requested = now >= submitAt;
            if (requested)
            {
                // 아래 두 값 다음 대기를 위해 초기화
                submitAt = Clock::time_point::max();
                nextAllowed = now + minInterval;
            }

            // 캡쳐 스레드와 제어 스레드의 SubmitEncodeFrame 접근 제어 뮤텍스
            std::lock_guard<std::mutex> lock(m_encodeSubmitMutex);

            const bool retry = m_retryKeyFrame.exchange(false);
            if (!requested && !retry)
            {
                // IDR 제출 시각에 도달하지 못하고 이미 IDR 이 제출된 경우에는
                // 조건을 다시 확인 하도록 한다.
                continue;
            }

            // IDR 요청 제출
            const HRESULT result = SubmitRequestedKeyFrame(run);

            if (FAILED(result))
            {
                RecordCaptureError(result);

                break;
            }
        }
    }

    HRESULT ServerSession::SubmitRequestedKeyFrame(CaptureRun& run)
    {
        // 호출자가 제출 잠금을 보유한 상태에서 최신 이미지를 IDR로 다시 제출한다.
        if (m_phase.load() != WorkerPhase::Capturing)
        {
            return S_FALSE;
        }

        run.encoder.RequestKeyFrame();

        FrameLease latestLease = run.capture.AcquireLatestFrame();

        if (!latestLease)
        {
            // 최초 화면이 아직 발행되지 않았다면 다음 캡처 입력에 IDR 요청이 적용된다.
            return S_FALSE;
        }

        // 반납 콜백이 제출 준비와 겹치는 경우에도 재시도 기회를 유지한다.
        m_retryKeyFrame.store(true);

        const HRESULT result = SubmitEncodeFrame(latestLease);

        if (result != S_FALSE)
        {
            m_retryKeyFrame.store(false);
        }

        return result;
    }

    void ServerSession::RunCapture(CaptureRun& run)
    {
        // 시작 실패와 정상 정지 모두 같은 순서로 자원을 정리한다.
        try
        {
            run.server.SetActivityQueue(m_activities);
            run.server.SetKeyFrameRequestCallback([this]() noexcept
            {
                NotifyControlThread();
            });

            run.server.SetClientCountChangedCallback([this]() noexcept
            {
                NotifyControlThread();
                SetEvent(m_changed);
            });

            HRESULT result = InitializeCapture(run);

            if (SUCCEEDED(result) && m_phase.load() == WorkerPhase::Initializing)
            {
                result = InitializeEncoder(run);
            }

            if (SUCCEEDED(result) && m_phase.load() == WorkerPhase::Initializing)
            {
                result = RegisterCapturePool(run);
            }

            if (SUCCEEDED(result) && m_phase.load() == WorkerPhase::Initializing)
            {
                result = StartCaptureThreads(run);
            }

            if (FAILED(result))
            {
                RecordCaptureError(result);
            }
            else if (result == S_OK)
            {
                auto expected = WorkerPhase::Initializing;

                if (m_phase.compare_exchange_strong(expected, WorkerPhase::Capturing))
                {
                    SetEvent(m_changed);
                    WaitForControlRequests(run);
                }
            }
        }
        catch (const std::bad_alloc&)
        {
            RecordCaptureError(E_OUTOFMEMORY);
        }
        catch (...)
        {
            RecordCaptureError(E_FAIL);
        }

        ShutdownCapture(run);
        m_phase.store(WorkerPhase::Finished);
        SetEvent(m_changed);
    }

    HRESULT ServerSession::GetAdapterDescription(const D3D11RenderEngine& engine, DXGI_ADAPTER_DESC& description) noexcept
    {
        // 실제 생성된 D3D11 장치가 사용하는 GPU 정보를 조회한다.
        description = {};

        ID3D11Device1* const device = engine.GetD3DDevice();

        if (!device)
        {
            return E_UNEXPECTED;
        }

        Microsoft::WRL::ComPtr<IDXGIDevice> dxgiDevice;

        HRESULT result = device->QueryInterface(IID_PPV_ARGS(dxgiDevice.GetAddressOf()));
        if (FAILED(result))
        {
            return result;
        }

        Microsoft::WRL::ComPtr<IDXGIAdapter> adapter;
        result = dxgiDevice->GetAdapter(adapter.GetAddressOf());

        if (FAILED(result))
        {
            return result;
        }

        return adapter->GetDesc(&description);
    }

    HRESULT ServerSession::InitializeRenderEngine(D3D11RenderEngine& engine)
    {
        // 캡처와 인코딩에 필요한 D3D11 장치만 초기화한다.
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

        return S_OK;
    }

    HRESULT ServerSession::InitializeCapture(CaptureRun& run)
    {
        // 캡처 장치와 공유 텍스처를 먼저 준비한다.
        const HRESULT result = InitializeRenderEngine(run.captureEngine);

        if (FAILED(result))
        {
            return result;
        }

        if (!run.capture.Initialize(run.captureEngine, run.captureConfig))
        {
            const HRESULT captureResult = run.capture.GetLastCaptureError();

            return FAILED(captureResult) ? captureResult : E_FAIL;
        }

        // 재시작할 때도 새 출력 크기를 확인한 뒤 인코더와 공유 풀을 등록한다.
        if (!Protocol::IsValidFrameSize(run.capture.GetOutputWidth(), run.capture.GetOutputHeight()))
        {
            return WINCODEC_ERR_IMAGESIZEOUTOFRANGE;
        }

        if (run.serverOptions.port != 0)
        {
            const HRESULT displayResult = CheckSelectedDisplay(run);
            if (FAILED(displayResult))
            {
                return displayResult;
            }
        }

        run.capture.SetFrameCaptureCallback(&ServerSession::OnFrameCaptured, this);
        run.capture.SetCaptureEventCallback(&ServerSession::OnCaptureError, this);

        return S_OK;
    }

    HRESULT ServerSession::InitializeEncoder(CaptureRun& run)
    {
        // 인코딩 전용 장치의 호환성을 확인하고 캡처 출력에 맞춰 NVENC를 초기화한다.
        constexpr UINT NvidiaVendorId = 0x10DE;

        HRESULT result = InitializeRenderEngine(run.encodeEngine);

        if (FAILED(result))
        {
            return result;
        }

        DXGI_ADAPTER_DESC captureAdapter{};

        result = GetAdapterDescription(run.captureEngine, captureAdapter);

        if (FAILED(result))
        {
            return result;
        }

        DXGI_ADAPTER_DESC encodeAdapter{};

        result = GetAdapterDescription(run.encodeEngine, encodeAdapter);

        if (FAILED(result))
        {
            return result;
        }

        // NVENC를 사용할 NVIDIA 장치인지 확인한다.
        if (encodeAdapter.VendorId != NvidiaVendorId)
        {
            return DXGI_ERROR_UNSUPPORTED;
        }

        // 서로 다른 GPU에서 생성한 공유 텍스처의 사용을 제한한다.
        if (captureAdapter.AdapterLuid.HighPart != encodeAdapter.AdapterLuid.HighPart ||
            captureAdapter.AdapterLuid.LowPart != encodeAdapter.AdapterLuid.LowPart)
        {
            return DXGI_ERROR_UNSUPPORTED;
        }

        // 캡처 출력 크기와 목표 프레임률을 기준으로 인코더를 구성한다.
        NvEncConfig encoderConfig{};

        encoderConfig.width = run.capture.GetOutputWidth();
        encoderConfig.height = run.capture.GetOutputHeight();

        encoderConfig.frameRateNumerator = static_cast<std::uint32_t>(run.captureConfig.targetFps);
        encoderConfig.frameRateDenominator = 1;

        encoderConfig.averageBitrateBps = run.bitrateBps;
        encoderConfig.gopLengthFrames = NvEncConfig::InfiniteGop;
        encoderConfig.vbvBufferFrames = 8;
        encoderConfig.encodeSlotCount = 4;

        // 인코딩 전용 장치와 해당 장치의 Immediate Context 접근 제어기를 전달한다.
        if (!run.encoder.Initialize(
            run.encodeEngine.GetD3DDevice(),
            encoderConfig,
            run.encodeEngine.GetImmediateContextGate()))
        {
            const NvEncErrorInfo error = run.encoder.GetLastErrorInfo();

            return ToEncoderHResult(error.code, error.nativeHResult);
        }

        // 인코더가 입력 사용을 마치거나 출력 패킷 및 오류를 발생시키면 Runtime에 통지한다.
        run.encoder.SetFrameReleaseCallback(&ServerSession::OnEncodeFrameReleased, this);
        run.encoder.SetEncodedPacketCallback(&ServerSession::OnEncodedPacket, this);
        run.encoder.SetErrorCallback(&ServerSession::OnEncoderError, this);

        return S_OK;
    }

    HRESULT ServerSession::RegisterCapturePool(CaptureRun& run)
    {
        // 같은 캡처 풀을 인코더와 미리보기 장치에 등록한다.
        const std::uint32_t count = run.capture.GetFramePoolCount();

        if (count == 0)
        {
            return E_UNEXPECTED;
        }

        std::vector<HANDLE> sharedHandles(count);
        std::vector<D3D11ImageView::TexturePoolSlot> viewerSlots(count);

        // 동일한 캡처 슬롯을 두 소비자가 같은 인덱스로 참조하도록 구성한다.
        for (std::uint32_t index = 0; index < count; ++index)
        {
            const HANDLE sharedHandle = run.capture.GetFramePoolSharedHandle(index);

            if (sharedHandle == nullptr || sharedHandle == INVALID_HANDLE_VALUE)
            {
                return E_HANDLE;
            }

            sharedHandles[index] = sharedHandle;

            auto& viewerSlot = viewerSlots[index];

            viewerSlot.m_sharedHandle = sharedHandle;
            viewerSlot.m_acquireKey = FRAME_POOL_MUTEX_KEY;
            viewerSlot.m_releaseKey = FRAME_POOL_MUTEX_KEY;
        }

        // 인코딩 장치에서 캡처 공유 텍스처를 열어 입력 풀로 등록한다.
        if (!run.encoder.RegisterSharedInputPool(sharedHandles.data(), count))
        {
            const NvEncErrorInfo error = run.encoder.GetLastErrorInfo();

            return ToEncoderHResult(error.code, error.nativeHResult);
        }

        // 미리보기와 인코더의 사용권을 캡처 슬롯별로 관리한다.
        {
            std::lock_guard<std::mutex> lock(m_framesMutex);
            m_pendingFrames.resize(count);
        }

        // 미리보기 장치에서도 동일한 캡처 공유 텍스처를 연다.
        return m_viewer.RegisterTexturePool(
            viewerSlots,
            &ServerSession::OnPreviewFrameReturned,
            this,
            m_viewerPoolGeneration);
    }

    HRESULT ServerSession::StartStreamingServer(CaptureRun& run)
    {
        // 포트가 지정되지 않은 실행은 기존 미리보기 기능만 사용한다.
        if (run.serverOptions.port == 0)
        {
            return S_OK;
        }

        if (++m_nextStreamEpoch == Protocol::InvalidEpoch)
        {
            ++m_nextStreamEpoch;
        }

        Protocol::StreamInfo info{};

        info.epoch = m_nextStreamEpoch;
        info.codec = Protocol::VideoCodec::H264;
        info.width = run.capture.GetOutputWidth();
        info.height = run.capture.GetOutputHeight();
        info.fps = static_cast<std::uint32_t>(run.captureConfig.targetFps);

        const auto result = run.server.Start(run.serverOptions, info);

        if (!result)
        {
            if (result.nativeError != 0)
            {
                return HRESULT_FROM_WIN32(result.nativeError);
            }

            switch (result.error)
            {
            case IOCPNetwork::StartError::InvalidOptions:
                return E_INVALIDARG;

            case IOCPNetwork::StartError::NoMemory:
                return E_OUTOFMEMORY;

            case IOCPNetwork::StartError::AlreadyRunning:
            case IOCPNetwork::StartError::Busy:
                return HRESULT_FROM_WIN32(ERROR_BUSY);

            default:
                return E_FAIL;
            }
        }

        // 서버 시작에 성공한 이후부터 인코딩 결과를 네트워크에 전달한다.
        run.streamInfo = info;

        return S_OK;
    }

    HRESULT ServerSession::StartCaptureThreads(CaptureRun& run)
    {
        // 첫 프레임 콜백 전에 인코더가 입력을 받을 수 있도록 준비한다.
        if (!run.encoder.StartEncodeThread())
        {
            const NvEncErrorInfo error = run.encoder.GetLastErrorInfo();

            return ToEncoderHResult(error.code, error.nativeHResult);
        }

        if (m_phase.load() != WorkerPhase::Initializing)
        {
            return S_FALSE;
        }

        const HRESULT serverResult = StartStreamingServer(run);

        if (FAILED(serverResult))
        {
            return serverResult;
        }

        if (m_phase.load() != WorkerPhase::Initializing)
        {
            return S_FALSE;
        }

        if (!run.capture.StartThread())
        {
            const HRESULT result = run.capture.GetLastCaptureError();

            return FAILED(result) ? result : E_FAIL;
        }

        return S_OK;
    }

    void ServerSession::OnFrameCaptured(void* userData) noexcept
    {
        auto& self = *static_cast<ServerSession*>(userData);
        const auto phase = self.m_phase.load();

        // StartThread가 반환되기 전에 첫 프레임이 발행될 수 있다.
        if (phase != WorkerPhase::Initializing && phase != WorkerPhase::Capturing)
        {
            return;
        }

        try
        {
            const HRESULT result = self.SubmitLatestFrame();

            if (FAILED(result))
            {
                self.RecordCaptureError(result);
            }
        }
        catch (const std::bad_alloc&)
        {
            self.RecordCaptureError(E_OUTOFMEMORY);
        }
        catch (...)
        {
            self.RecordCaptureError(E_FAIL);
        }
    }

    void ServerSession::OnCaptureError(CaptureEventCode, HRESULT result, void* userData) noexcept
    {
        // 복제 세션을 잃어도 콜백 안에서 재생성하지 않는다. 제어 스레드가 기존 풀을 정리한다.
        static_cast<ServerSession*>(userData)->RecordCaptureError(result);
    }

    void ServerSession::OnRenderError(void* userData, HRESULT result) noexcept
    {
        static_cast<ServerSession*>(userData)->RecordRenderError(result);
    }

    void ServerSession::RecordRenderError(HRESULT result) noexcept
    {
        // 영상 창의 오류는 공유를 다시 시작해도 복구되지 않는다.
        HRESULT expected = S_OK;
        if (FAILED(result) && m_renderResult.compare_exchange_strong(expected, result))
        {
            RecordCaptureError(result);
            SetEvent(m_changed);
        }
    }

    void ServerSession::OnEncodeFrameReleased(const NvEncInputFrame& frame, void* userData) noexcept
    {
        // 인코더가 공유 입력 사용을 마치면 해당 캡처 사용권을 반납한다.
        auto& self = *static_cast<ServerSession*>(userData);

        if (!self.ReleaseEncodeFrame(frame))
        {
            self.RecordCaptureError(E_UNEXPECTED);

            return;
        }

        if (self.m_retryKeyFrame.load())
        {
            self.NotifyControlThread();
        }
    }

    void ServerSession::OnEncodedPacket(const NvEncPacket& packet, void* userData) noexcept
    {
        // NVEncoder 완료 스레드에서 전달한 압축 패킷을 처리한다.
        auto& self = *static_cast<ServerSession*>(userData);

        const HRESULT result = self.ProcessEncodedPacket(packet);

        if (FAILED(result))
        {
            self.RecordCaptureError(result);
        }
    }

    void ServerSession::OnEncoderError(NvEncErrorCode errorCode, void* userData) noexcept
    {
        // 인코더의 치명적 오류를 Runtime 오류로 변환하여 종료를 요청한다.
        auto& self = *static_cast<ServerSession*>(userData);

        self.RecordCaptureError(ToEncoderHResult(errorCode));
    }

    HRESULT ServerSession::SubmitLatestFrame()
    {
        // 최신 캡처 프레임의 사용권을 확보해 인코더와 미리보기에 전달한다.
        FrameLease previewLease = m_run->capture.AcquireLatestFrame();

        if (!previewLease)
        {
            return S_OK;
        }

        {
            // 제어 스레드의 IDR 재제출과 동시에 인코더에 접근하지 않는다.
            std::lock_guard<std::mutex> lock(m_encodeSubmitMutex);

            const HRESULT encodeResult = SubmitEncodeFrame(previewLease);

            if (FAILED(encodeResult))
            {
                return encodeResult;
            }

            if (encodeResult == S_OK)
            {
                m_retryKeyFrame.store(false);
            }
        }

        return SubmitImageViewFrame(std::move(previewLease));
    }

    HRESULT ServerSession::SubmitEncodeFrame(const FrameLease& previewLease)
    {
        // 인코더용 사용권을 확보하고 공유 입력 프레임을 제출한다.
        NvEncInputFrame inputFrame{};

        const HRESULT result = PrepareEncodeFrame(previewLease, inputFrame);

        if (result != S_OK)
        {
            return result;
        }

        // 접수한 입력은 인코더가 반납 콜백을 통해 사용권을 돌려준다.
        const auto enqueueResult = m_run->encoder.TryEnqueueFrame(inputFrame);

        if (enqueueResult == NvEncEnqueueResult::Success)
        {
            return S_OK;
        }

        // 접수하지 않은 입력은 반납 콜백이 호출되지 않는다.
        if (!ReleaseEncodeFrame(inputFrame))
        {
            return E_UNEXPECTED;
        }

        switch (enqueueResult)
        {
        case NvEncEnqueueResult::NotRunning:
            return m_phase.load() == WorkerPhase::Stopping ? S_FALSE : E_UNEXPECTED;

        case NvEncEnqueueResult::InvalidFrame:
            return E_INVALIDARG;

        case NvEncEnqueueResult::EncoderFaulted:
            return ToEncoderHResult(m_run->encoder.GetLastError());

        default:
            return E_UNEXPECTED;
        }
    }

    HRESULT ServerSession::SubmitImageViewFrame(FrameLease previewLease)
    {
        // 미리보기 사용권을 보관하고 등록된 공유 슬롯의 식별 정보를 제출한다.
        const std::int32_t slotId = previewLease.GetSlotId();

        if (slotId < 0 || static_cast<std::uint32_t>(slotId) >= m_pendingFrames.size())
        {
            return E_UNEXPECTED;
        }

        D3D11ImageView::SharedFrameId frame{};
        frame.m_poolGeneration = m_viewerPoolGeneration;
        frame.m_slotIndex = static_cast<std::uint32_t>(slotId);
        frame.m_sequence = previewLease.GetFrameId();

        {
            std::lock_guard<std::mutex> lock(m_framesMutex);

            auto& pending = m_pendingFrames[frame.m_slotIndex];

            if (pending.previewLease)
            {
                return S_OK;
            }

            // 반환 콜백이 제출 함수보다 먼저 끝날 수 있으므로 사용권을 먼저 보관한다.
            pending.previewId = frame;
            pending.previewLease = std::move(previewLease);
        }

        // 공유 텍스처는 이미 등록했으므로 프레임 식별 정보만 전달한다.
        HRESULT result = E_FAIL;
        try
        {
            result = m_viewer.SubmitTextureFrame(frame);
        }
        catch (...)
        {
            (void)ReturnPreviewFrame(frame);
            throw;
        }

        if (result != S_OK)
        {
            // 접수 거부 시에는 반환 콜백이 없으므로 제출자가 회수한다.
            if (!ReturnPreviewFrame(frame))
            {
                return E_UNEXPECTED;
            }

            return FAILED(result) ? result : E_UNEXPECTED;
        }

        if (m_firstFrame)
        {
            m_firstFrame = false;
            m_fitPending.store(true);
            SetEvent(m_changed);
        }

        return S_OK;
    }

    HRESULT ServerSession::PrepareEncodeFrame(const FrameLease& previewLease, NvEncInputFrame& inputFrame)
    {
        // 미리보기와 동일한 캡처 프레임의 독립적인 인코더 사용권을 확보한다.
        inputFrame = {};

        if (!previewLease)
        {
            return E_INVALIDARG;
        }

        FrameLease encodeLease = m_run->capture.AcquireLatestFrame();

        if (!encodeLease)
        {
            return S_FALSE;
        }

        // 두 번의 획득 사이에 최신 프레임이 변경되었다면 이번 입력은 건너뛴다.
        if (encodeLease.GetGeneration() != previewLease.GetGeneration() ||
            encodeLease.GetSlotId() != previewLease.GetSlotId() ||
            encodeLease.GetFrameId() != previewLease.GetFrameId())
        {
            return S_FALSE;
        }

        const std::int32_t slotId = encodeLease.GetSlotId();

        if (slotId < 0)
        {
            return E_UNEXPECTED;
        }

        const auto slotIndex = static_cast<std::uint32_t>(slotId);

        std::lock_guard<std::mutex> lock(m_framesMutex);

        if (slotIndex >= m_pendingFrames.size())
        {
            return E_UNEXPECTED;
        }

        auto& pending = m_pendingFrames[slotIndex];

        // 이미 인코더가 해당 슬롯을 사용 중이면 중복 제출하지 않는다.
        if (pending.encodeLease)
        {
            return S_FALSE;
        }

        // 0은 NVEncoder에서 유효하지 않은 토큰으로 사용한다.
        if (++m_nextInputToken == 0)
        {
            ++m_nextInputToken;
        }

        inputFrame.sourceSlotId = slotId;
        inputFrame.frameId = encodeLease.GetFrameId();
        inputFrame.inputToken = m_nextInputToken;

        // 제출 함수가 반환되기 전에 반납 콜백이 실행될 수 있다.
        pending.inputToken = inputFrame.inputToken;
        pending.encodeLease = std::move(encodeLease);

        return S_OK;
    }

    bool ServerSession::ReleaseEncodeFrame(const NvEncInputFrame& inputFrame) noexcept
    {
        // 제출 당시의 슬롯과 토큰을 확인한 뒤 인코더 사용권만 반납한다.
        if (inputFrame.sourceSlotId < 0 || inputFrame.inputToken == 0)
        {
            return false;
        }

        const auto slotIndex = static_cast<std::uint64_t>(inputFrame.sourceSlotId);

        FrameLease returnedLease;

        {
            std::lock_guard<std::mutex> lock(m_framesMutex);

            if (slotIndex >= m_pendingFrames.size())
            {
                return false;
            }

            auto& pending = m_pendingFrames[slotIndex];

            if (!pending.encodeLease ||
                pending.inputToken != inputFrame.inputToken ||
                pending.encodeLease.GetFrameId() != inputFrame.frameId)
            {
                return false;
            }

            pending.inputToken = 0;
            returnedLease = std::move(pending.encodeLease);
        }

        // Runtime의 잠금을 해제한 후 캡처 풀에 사용권을 반납한다.
        returnedLease.Reset();

        return true;
    }

    HRESULT ServerSession::ProcessEncodedPacket(const NvEncPacket& packet) noexcept
    {
        // 압축 데이터는 콜백 동안만 유효하므로 포인터를 보관하지 않는다.
        if (packet.data == nullptr || packet.size == 0)
        {
            return E_UNEXPECTED;
        }

        auto& run = *m_run;

        // 서버가 시작되기 전에는 인코딩 결과를 소비하지 않는다.
        if (run.streamInfo.epoch == Protocol::InvalidEpoch)
        {
            return S_OK;
        }

        Protocol::EncodedFrameView frame{};
        frame.epoch = run.streamInfo.epoch;
        frame.frameId = ++run.nextStreamFrameId;
        frame.isIdr = packet.isKeyFrame;
        frame.data = std::as_bytes(std::span{ packet.data, packet.size });

        if (!run.server.BroadcastFrame(frame))
        {
            return E_FAIL;
        }

        return S_OK;
    }

    void ServerSession::OnPreviewFrameReturned(void* userData, const D3D11ImageView::FrameReturnInfo& info) noexcept
    {
        auto& self = *static_cast<ServerSession*>(userData);

        if (info.m_reason == D3D11ImageView::FrameReturnReason::Failed || FAILED(info.m_result))
        {
            // 공유 접근권을 보장할 수 없어 생산자와 렌더러 종료 후에만 사용권을 회수한다.
            self.RecordRenderError(FAILED(info.m_result) ? info.m_result : E_FAIL);
            return;
        }

        if (!self.ReturnPreviewFrame(info.m_frame))
        {
            self.RecordCaptureError(E_UNEXPECTED);
        }
    }

    bool ServerSession::ReturnPreviewFrame(const D3D11ImageView::SharedFrameId& id) noexcept
    {
        // 이전 세대나 중복 반환으로 새 사용권을 해제하지 않는다.
        FrameLease lease;
        {
            std::lock_guard<std::mutex> lock(m_framesMutex);
            if (id.m_slotIndex >= m_pendingFrames.size())
            {
                return false;
            }

            auto& pending = m_pendingFrames[id.m_slotIndex];
            if (!pending.previewLease ||
                pending.previewId.m_poolGeneration != id.m_poolGeneration ||
                pending.previewId.m_sequence != id.m_sequence)
            {
                return false;
            }

            lease = std::move(pending.previewLease);
            pending.previewId = {};
        }

        // 잠금을 해제한 뒤 지역 사용권이 소멸하면서 풀로 돌아간다.
        return true;
    }

    void ServerSession::ShutdownCapture(CaptureRun& run)
    {
        // 새로운 프레임 생산과 실행 중인 캡처 콜백을 먼저 종료한다.
        run.capture.StopThread();

        if (run.capture.IsFaulted())
        {
            RecordCaptureError(run.capture.GetLastCaptureError());
        }

        // 마지막 인코딩 결과가 서버에 전달될 때까지 서버를 유지한다.
        ShutdownEncoder(run);

        const auto result = run.server.Stop();

        if (result == IOCPNetwork::StopResult::InvalidCallContext)
        {
            RecordCaptureError(E_UNEXPECTED);
        }

        UnregisterCapturePool();

        run.capture.Shutdown();
        run.captureEngine.Shutdown();
    }

    void ServerSession::ShutdownEncoder(CaptureRun& run)
    {
        // 인코더가 참조하는 장치와 Context Gate를 마지막에 해제한다.
        run.encoder.Destroy();

        const NvEncErrorCode errorCode = run.encoder.GetLastError();

        if (errorCode != NvEncErrorCode::None)
        {
            RecordCaptureError(ToEncoderHResult(errorCode));
        }

        run.encodeEngine.Shutdown();
    }

    void ServerSession::UnregisterCapturePool()
    {
        // 미리보기 풀 해제 후 남아 있는 캡처 사용권을 회수한다.
        if (m_viewerPoolGeneration != 0)
        {
            const HRESULT result = m_viewer.UnregisterTexturePool(m_viewerPoolGeneration);

            if (FAILED(result))
            {
                // 콜백 종료 전에는 미리보기 사용권을 회수할 수 없다.
                m_viewer.AbortRendering(result);
                RecordRenderError(result);
            }

            m_viewerPoolGeneration = 0;
        }

        // 두 소비자의 종료가 완료된 후 남아 있는 사용권을 회수한다.
        std::vector<PendingFrame> remainingFrames;

        {
            std::lock_guard<std::mutex> lock(m_framesMutex);

            remainingFrames.swap(m_pendingFrames);
        }
    }

    HoloLinkCaptureState ServerSession::ProcessCaptureEvent()
    {
        // 알림이 합쳐져도 UI는 현재 상태만 읽는다. 영상 자체는 캡처 스레드가 전달한다.
        switch (m_phase.load())
        {
        case WorkerPhase::Initializing:
            return HoloLinkCaptureState::Starting;

        case WorkerPhase::Capturing:
            if (m_fitPending.exchange(false))
            {
                const HRESULT result = Fit();

                if (FAILED(result))
                {
                    RecordCaptureError(result);

                    return HoloLinkCaptureState::Stopping;
                }
            }

            return HoloLinkCaptureState::Running;

        case WorkerPhase::Stopping:
            return HoloLinkCaptureState::Stopping;

        case WorkerPhase::Finished:
            if (m_run)
            {
                m_run->worker.join();
                m_run.reset();

                // 풀 해제 후에도 뷰어가 보관하는 마지막 복사본을 지운다.
                if (m_viewer.GetWindow() && SUCCEEDED(m_renderResult.load()))
                {
                    const HRESULT result = m_viewer.ClearImage();

                    if (FAILED(result))
                    {
                        RecordCaptureError(result);
                    }
                }
            }

            // HWND의 파괴는 호스트에 맡기고 복구 불가능한 마지막 화면만 숨긴다.
            if (FAILED(m_renderResult.load()))
            {
                if (const HWND window = m_viewer.GetWindow(); window && IsWindowVisible(window))
                {
                    ShowWindow(window, SW_HIDE);
                }
            }

            return FAILED(m_captureResult.load())
                ? HoloLinkCaptureState::Faulted
                : HoloLinkCaptureState::Idle;
        }

        return HoloLinkCaptureState::Faulted;
    }

    HRESULT ServerSession::ToEncoderHResult(NvEncErrorCode errorCode, HRESULT nativeHResult) noexcept
    {
        // 원래 HRESULT가 있으면 유지하고, 없으면 인코더 오류 분류를 변환한다.
        if (FAILED(nativeHResult))
        {
            return nativeHResult;
        }

        switch (errorCode)
        {
        case NvEncErrorCode::OutputTimeout:
            return HRESULT_FROM_WIN32(ERROR_TIMEOUT);

        case NvEncErrorCode::SlotRingCorrupted:
            return E_UNEXPECTED;

        case NvEncErrorCode::OutputReadFailed:
        case NvEncErrorCode::OutputUnmapFailed:
        case NvEncErrorCode::EncoderFaulted:
        case NvEncErrorCode::SharedInputFailed:
        case NvEncErrorCode::None:
        default:
            return E_FAIL;
        }
    }

    void ServerSession::RecordCaptureError(HRESULT result) noexcept
    {
        // 최초 실패만 저장하고 제어 스레드와 UI에 상태 변경을 알린다.
        if (SUCCEEDED(result))
        {
            result = E_FAIL;
        }

        HRESULT expected = S_OK;

        if (m_captureResult.compare_exchange_strong(expected, result))
        {
            RequestStop();
            SetEvent(m_changed);
        }
    }
}
