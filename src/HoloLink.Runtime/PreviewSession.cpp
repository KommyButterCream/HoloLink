#include "PreviewSession.h"

#include <memory>  // for std::make_unique
#include <mutex>   // for std::lock_guard
#include <new>     // for std::bad_alloc
#include <utility> // for std::move

#pragma comment(lib, "User32.lib")

namespace HoloLink
{
	HRESULT PreviewSession::CheckAccess() const noexcept
	{
		// 미리보기 공개 API 호출을 생성한 UI 스레드에 한정한다.
		return GetCurrentThreadId() == m_uiThreadId ? S_OK : RPC_E_WRONG_THREAD;
	}

    HRESULT PreviewSession::Create(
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

        const HRESULT result = m_viewer.SetRenderErrorCallback(&PreviewSession::OnRenderError, this);

        return FAILED(result) ? result : m_viewer.Create(parent, bounds);
    }

    HRESULT PreviewSession::Destroy() noexcept
    {
        // 캡처와 모든 사용권의 정리가 끝나기 전에는 객체를 삭제하지 않는다.
        if (m_run)
        {
            return HRESULT_FROM_WIN32(ERROR_BUSY);
        }

        return m_viewer.Destroy();
    }

    HRESULT PreviewSession::Resize(std::int32_t width, std::int32_t height) noexcept
    {
        // 최소화 시 전달될 수 있는 빈 영역은 허용한다.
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

    HRESULT PreviewSession::Fit() noexcept
    {
        // 현재 이미지가 영상 영역에 맞도록 카메라 조정을 요청한다.
        return m_viewer.FitImage();
    }

    HWND PreviewSession::GetWindow() const noexcept
    {
        // 영상 창의 소유권은 ImageView에 유지한다.
        return m_viewer.GetWindow();
    }

    HRESULT PreviewSession::GetLastResult() const noexcept
    {
        // 렌더 스레드에서 발생한 비동기 오류도 포함해 조회한다.
        const HRESULT result = m_captureResult.load();

        return FAILED(result) ? result : m_viewer.GetLastResult();
    }

    HRESULT PreviewSession::StartCapture(std::uint32_t outputIndex, std::uint32_t targetFps)
    {
        if (m_run)
        {
            return HRESULT_FROM_WIN32(ERROR_BUSY);
        }

        if (!IsWindow(m_viewer.GetWindow()))
        {
            return E_UNEXPECTED;
        }

        if (targetFps == 0 || targetFps > 240)
        {
            return E_INVALIDARG;
        }

        const HRESULT viewerResult = m_viewer.GetLastResult();

        if (FAILED(viewerResult))
        {
            return viewerResult;
        }

        CaptureConfig config{};
        config.outputIndex = outputIndex;
        config.targetFps = targetFps;

        m_captureResult.store(S_OK);
        m_firstFrame = true;
        m_fitPending.store(false);
        m_run = std::make_unique<CaptureRun>();
        m_phase.store(WorkerPhase::Initializing);

        // 콜백이 첫 프레임부터 실행 객체를 참조할 수 있도록 먼저 소유한다.
        try
        {
            // 무거운 초기화 작업은 별도의 제어 스레드에서 수행하도록 한다.
            // UI 스레드가 멈춰 딜레이가 발생되는 것을 예방한다.
            m_run->worker = std::jthread([this, config]()
            {
                RunCapture(*m_run, config);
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

    void PreviewSession::StopCapture()
    {
        RequestStop();
    }

    void PreviewSession::RequestStop() noexcept
    {
        // 콜백에서는 정지만 요청하고 실제 스레드 종료는 제어 스레드에 맡긴다.
        auto& phase = m_phase;
        auto current = phase.load();

        while (current == WorkerPhase::Initializing || current == WorkerPhase::Capturing)
        {
            if (phase.compare_exchange_weak(current, WorkerPhase::Stopping))
            {
                phase.notify_one();
                SetEvent(m_changed);
                return;
            }
        }
    }

    void PreviewSession::RunCapture(CaptureRun& run, CaptureConfig config)
    {
        // 시작 실패와 정상 정지 모두 같은 순서로 자원을 정리한다.
        try
        {
            HRESULT result = InitializeCapture(run, config);

            if (SUCCEEDED(result) && m_phase.load() == WorkerPhase::Initializing)
            {
                result = RegisterCapturePool(run);
            }

            if (FAILED(result))
            {
                RecordCaptureError(result);
            }
            else if (m_phase.load() == WorkerPhase::Initializing)
            {
                if (!run.capture.StartThread())
                {
                    RecordCaptureError(run.capture.GetLastCaptureError());
                }
                else
                {
                    auto expected = WorkerPhase::Initializing;

                    if (m_phase.compare_exchange_strong(expected, WorkerPhase::Capturing))
                    {
                        SetEvent(m_changed);
                        
                        // 제어 스레드 대기 상태 전환.
                        // WorkerPhase::AwaitingViewerDestroy 상태에서 깨어난다.
                        m_phase.wait(WorkerPhase::Capturing);
                    }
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

    HRESULT PreviewSession::InitializeCapture(CaptureRun& run, const CaptureConfig& config)
    {
        // 캡처 장치와 공유 텍스처를 먼저 준비한다.
        RenderEngineConfig engineConfig{};
        engineConfig.initDebugLayer = false;
        engineConfig.initD3D = true;
        engineConfig.initD2D = false;
        engineConfig.initFontManager = false;

        if (!run.engine.SetImmediateContextGateEnabled(true) ||
            !run.engine.Initialize(engineConfig))
        {
            return E_FAIL;
        }

        if (!run.capture.Initialize(run.engine, config))
        {
            const HRESULT result = run.capture.GetLastCaptureError();

            return FAILED(result) ? result : E_FAIL;
        }

        run.capture.SetFrameCaptureCallback(&PreviewSession::OnFrameCaptured, this);
        run.capture.SetCaptureEventCallback(&PreviewSession::OnCaptureError, this);

        return S_OK;
    }

    HRESULT PreviewSession::RegisterCapturePool(CaptureRun& run)
    {
        const std::uint32_t count = run.capture.GetFramePoolCount();

        if (count == 0)
        {
            return E_UNEXPECTED;
        }

        std::vector<D3D11ImageView::TexturePoolSlot> slots(count);

        // 캡처의 공유 핸들을 획득
        for (std::uint32_t index = 0; index < count; ++index)
        {
            auto& slot = slots[index];

            slot.m_sharedHandle = run.capture.GetFramePoolSharedHandle(index);

            if (slot.m_sharedHandle == nullptr)
            {
                return E_HANDLE;
            }

            slot.m_acquireKey = FRAME_POOL_MUTEX_KEY;
            slot.m_releaseKey = FRAME_POOL_MUTEX_KEY;
        }

        // 제출 중에는 슬롯별 사용권 하나만 보관한다.
        {
            std::lock_guard<std::mutex> lock(m_framesMutex);
            m_pendingFrames.resize(count);
        }

        // 이미지 뷰어 공유 풀에 캡처풀 핸들 등록
        return m_viewer.RegisterTexturePool(
            slots,
            &PreviewSession::OnFrameReturned,
            this,
            m_viewerPoolGeneration);
    }

    void PreviewSession::OnFrameCaptured(void* userData) noexcept
    {
        auto& self = *static_cast<PreviewSession*>(userData);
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

    void PreviewSession::OnCaptureError(CaptureEventCode, HRESULT result, void* userData) noexcept
    {
        static_cast<PreviewSession*>(userData)->RecordCaptureError(result);
    }

    void PreviewSession::OnRenderError(void* userData, HRESULT result) noexcept
    {
        static_cast<PreviewSession*>(userData)->RecordCaptureError(result);
    }

    HRESULT PreviewSession::SubmitLatestFrame()
    {
        // 최신 캡처 프레임을 이미지 뷰어로 전달
        FrameLease lease = m_run->capture.AcquireLatestFrame();

        if (!lease)
        {
            return S_OK;
        }

        const std::int32_t slotId = lease.GetSlotId();

        if (slotId < 0 || static_cast<std::uint32_t>(slotId) >= m_pendingFrames.size())
        {
            return E_UNEXPECTED;
        }

        D3D11ImageView::SharedFrameId frame{};
        frame.m_poolGeneration = m_viewerPoolGeneration;
        frame.m_slotIndex = static_cast<std::uint32_t>(slotId);
        frame.m_sequence = lease.GetFrameId();

        {
            std::lock_guard<std::mutex> lock(m_framesMutex);

            // 캡쳐된 프레임 정보를 저장해두었다가
            // OnFrameReturned 에서 받은 프레임 정보와 매칭되는지 확인 후 정리한다.
            // 정상적인 프레임 정보를 반환 받는지 확인 하기 위해 PreviewSession 이 소유한다.
            auto& pending = m_pendingFrames[frame.m_slotIndex];

            if (pending.lease)
            {
                // 인코더에서 가져가고 이미지 뷰어에서도 동일한 프레임을 가져갈 수 있다.
                // 그러므로 이미 pending 에 등록된 경우는 중복 저장되지 않도록 한다.
                return S_OK;
            }

            // 반환 콜백이 제출 함수보다 먼저 끝날 수 있으므로 사용권을 먼저 보관한다.
            pending.id = frame;
            pending.lease = std::move(lease);
        }

        // 실제 텍스처를 넘기지는 않고 인덱스 정보만 넘긴다.
        // Shared Texture 는 이미 사전에 Register 되어 있다.
        const HRESULT result = m_viewer.SubmitTextureFrame(frame);

        if (FAILED(result))
        {
            std::lock_guard<std::mutex> lock(m_framesMutex);

            auto& pending = m_pendingFrames[frame.m_slotIndex];
            pending.lease.Reset();
            pending.id = {};

            return result;
        }

        if (m_firstFrame)
        {
            m_firstFrame = false;
            m_fitPending.store(true);
            SetEvent(m_changed);
        }

        return S_OK;
    }

    void PreviewSession::OnFrameReturned(void* userData, const D3D11ImageView::FrameReturnInfo& info) noexcept
    {
        // ImageView 가 제출받은 프레임 처리를 끝내고 사용권을 돌려줄때 호출되는 콜백
        auto& self = *static_cast<PreviewSession*>(userData);

        std::lock_guard<std::mutex> lock(self.m_framesMutex);

        if (info.m_frame.m_slotIndex >= self.m_pendingFrames.size())
        {
            self.RecordCaptureError(E_UNEXPECTED);
            return;
        }

        auto& pending = self.m_pendingFrames[info.m_frame.m_slotIndex];

        // 반환받은 프레임이 이전에 기록해둔 정보와 일치하는지 확인
        if (!pending.lease ||
            pending.id.m_poolGeneration != info.m_frame.m_poolGeneration ||
            pending.id.m_sequence != info.m_frame.m_sequence)
        {
            self.RecordCaptureError(E_UNEXPECTED);
            return;
        }

        if (info.m_reason == D3D11ImageView::FrameReturnReason::Failed || FAILED(info.m_result))
        {
            // 재사용 안전성이 불명확하므로 생산자 정지와 풀 해제까지 lease를 유지한다.
            self.RecordCaptureError(info.m_result);
            return;
        }

        // 일치하는 경우 해당 프레임 사용이 완료되었으므로 슬롯 초기화
        pending.lease.Reset();
        pending.id = {};
    }

    void PreviewSession::ShutdownCapture(CaptureRun& run)
    {
        // 생산자를 정지한 뒤 소비자의 반환이 끝나야 캡처 풀을 파괴할 수 있다.
        run.capture.StopThread();

        if (run.capture.IsFaulted())
        {
            RecordCaptureError(run.capture.GetLastCaptureError());
        }

        UnregisterCapturePool();
        run.capture.Shutdown();
        run.engine.Shutdown();
    }

    void PreviewSession::UnregisterCapturePool()
    {
        if (m_viewerPoolGeneration != 0)
        {
            const HRESULT result = m_viewer.UnregisterTexturePool(m_viewerPoolGeneration);

            if (FAILED(result))
            {
                // 해제 실패 시 UI가 렌더 스레드를 종료하기 전까지 사용권을 유지한다.
                RecordCaptureError(result);
                m_phase.store(WorkerPhase::AwaitingViewerDestroy);
                SetEvent(m_changed);
                m_phase.wait(WorkerPhase::AwaitingViewerDestroy);
            }

            m_viewerPoolGeneration = 0;
        }

        std::lock_guard<std::mutex> lock(m_framesMutex);
        m_pendingFrames.clear();
    }

    HoloLinkCaptureState PreviewSession::ProcessCaptureEvent()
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

        case WorkerPhase::AwaitingViewerDestroy:
        {
            const HRESULT result = m_viewer.Destroy();

            if (FAILED(result))
            {
                RecordCaptureError(result);
                SetEvent(m_changed);

                return HoloLinkCaptureState::Stopping;
            }

            m_phase.store(WorkerPhase::Stopping);
            m_phase.notify_one();

            return HoloLinkCaptureState::Stopping;
        }

        case WorkerPhase::Stopping:
            return HoloLinkCaptureState::Stopping;

        case WorkerPhase::Finished:
            if (m_run)
            {
                m_run->worker.join();
                m_run.reset();
            }

            return FAILED(m_captureResult.load())
                ? HoloLinkCaptureState::Faulted
                : HoloLinkCaptureState::Idle;
        }

        return HoloLinkCaptureState::Faulted;
    }

    void PreviewSession::RecordCaptureError(HRESULT result) noexcept
    {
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