#include "PreviewSession.h"

#include <memory>  // for std::make_unique
#include <mutex>   // for std::lock_guard, std::unique_lock
#include <new>     // for std::bad_alloc
#include <utility> // for std::move

#pragma comment(lib, "User32.lib")

namespace HoloLink
{
	HRESULT PreviewSession::CheckAccess() const noexcept
	{
		// ImageView의 수명과 공개 호출을 생성한 UI 스레드에 한정한다.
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

        return m_viewer.Create(parent, bounds);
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

    HRESULT PreviewSession::Resize(
        std::int32_t width,
        std::int32_t height) noexcept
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

        auto run = std::make_unique<CaptureRun>();

        m_captureResult.store(S_OK);
        m_lastSubmittedFrame = 0;

        run->worker = std::jthread(
            [this, current = run.get(), config]()
            {
                RunCapture(*current, config);
            });

        m_run = std::move(run);
        m_state = HoloLinkCaptureState::Starting;

        return S_OK;
    }

    void PreviewSession::StopCapture()
    {
        if (!m_run)
        {
            return;
        }

        m_state = HoloLinkCaptureState::Stopping;

        {
            std::lock_guard<std::mutex> lock(m_run->mutex);
            m_run->stopRequested = true;
        }

        m_run->changed.notify_one();
    }

    void PreviewSession::RunCapture(CaptureRun& run, CaptureConfig config)
    {
        bool started = false;

        try
        {
            RenderEngineConfig engineConfig{};
            engineConfig.initDebugLayer = false;
            engineConfig.initD3D = true;
            engineConfig.initD2D = false;
            engineConfig.initFontManager = false;

            // 엔진 초기화, 캡쳐 초기화, 캡쳐 스레드 시작
            if (!run.engine.SetImmediateContextGateEnabled(true) ||
                !run.engine.Initialize(engineConfig))
            {
                RecordCaptureError(E_FAIL);
            }
            else if (!run.capture.Initialize(run.engine, config))
            {
                RecordCaptureError(run.capture.GetLastCaptureError());
            }
            else if (!run.capture.StartThread())
            {
                RecordCaptureError(run.capture.GetLastCaptureError());
            }
            else
            {
                started = true;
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

        if (started)
        {
            run.phase.store(WorkerPhase::Capturing);

            {
                // 종료 이벤트가 수신 될 때까지 스레드 대기
                std::unique_lock<std::mutex> lock(run.mutex);

                run.changed.wait(lock, [&run]()
                    {
                        return run.stopRequested;
                    });
            }

            // 캡쳐 스레드 중지
            run.capture.StopThread();

            if (run.capture.IsFaulted())
            {
                RecordCaptureError(run.capture.GetLastCaptureError());
            }

            run.phase.store(WorkerPhase::Stopped);

            // 소비자가 작업을 마무리 할 때까지 대기
            {
                std::unique_lock<std::mutex> lock(run.mutex);

                // 
                run.changed.wait(lock, [&run]()
                    {
                        return run.consumersReleased;
                    });
            }
        }

        run.capture.Shutdown();
        run.engine.Shutdown();

        run.phase.store(WorkerPhase::Finished);
    }

    HRESULT PreviewSession::RegisterCapturePool()
    {
        const std::uint32_t count = m_run->capture.GetFramePoolCount();

        if (count == 0)
        {
            return E_UNEXPECTED;
        }

        std::vector<D3D11ImageView::TexturePoolSlot> slots(count);

        // 캡쳐의 공유 핸들을 획득
        for (std::uint32_t index = 0; index < count; ++index)
        {
            auto& slot = slots[index];

            slot.m_sharedHandle = m_run->capture.GetFramePoolSharedHandle(index);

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

        // 이미지 뷰어 공유 풀에 캡쳐풀 핸들 등록
        return m_viewer.RegisterTexturePool(
            slots,
            &PreviewSession::OnFrameReturned,
            this,
            m_viewerPoolGeneration);
    }

    HRESULT PreviewSession::SubmitLatestFrame()
    {
        // 최신 캡쳐 프레임을 이미지 뷰어로 전달
        FrameLease lease = m_run->capture.AcquireLatestFrame();

        if (!lease || lease.GetFrameId() <= m_lastSubmittedFrame)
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

            auto& pending = m_pendingFrames[frame.m_slotIndex];

            if (pending.lease)
            {
                return S_OK;
            }

            // 반환 콜백이 제출 함수보다 먼저 끝날 수 있으므로 사용권을 먼저 보관한다.
            pending.id = frame;
            pending.lease = std::move(lease);
        }

        // 실제 텍스처를 넘기지는 않고 인덱스 정보만 넘긴다.
        const HRESULT result = m_viewer.SubmitTextureFrame(frame);

        if (FAILED(result))
        {
            std::lock_guard<std::mutex> lock(m_framesMutex);

            auto& pending = m_pendingFrames[frame.m_slotIndex];
            pending.lease.Reset();
            pending.id = {};

            return result;
        }

        const bool firstFrame = m_lastSubmittedFrame == 0;
        m_lastSubmittedFrame = frame.m_sequence;

        if (firstFrame)
        {
            return m_viewer.FitImage();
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

        pending.lease.Reset();
        pending.id = {};
    }

    bool PreviewSession::ReleaseCapturePool()
    {
        if (m_viewerPoolGeneration != 0)
        {
            const HRESULT result = m_viewer.UnregisterTexturePool(m_viewerPoolGeneration);

            if (FAILED(result))
            {
                RecordCaptureError(result);

                const HRESULT destroyResult = m_viewer.Destroy();

                if (FAILED(destroyResult))
                {
                    RecordCaptureError(destroyResult);
                    return false;
                }
            }

            m_viewerPoolGeneration = 0;
        }

        {
            std::lock_guard<std::mutex> lock(m_framesMutex);
            m_pendingFrames.clear();
        }

        return true;
    }

    HoloLinkCaptureState PreviewSession::PumpCapture()
    {
        if (!m_run)
        {
            return m_state;
        }

        if (FAILED(m_captureResult.load()))
        {
            StopCapture();
        }

        WorkerPhase phase = m_run->phase.load();

        if (phase == WorkerPhase::Capturing &&
            m_state != HoloLinkCaptureState::Stopping)
        {
            try
            {
                HRESULT result = S_OK;

                if (m_run->capture.IsFaulted())
                {
                    result = m_run->capture.GetLastCaptureError();

                    if (SUCCEEDED(result))
                    {
                        result = E_FAIL;
                    }
                }
                else
                {
                    if (m_viewerPoolGeneration == 0)
                    {
                        result = RegisterCapturePool();
                    }

                    if (SUCCEEDED(result))
                    {
                        m_state = HoloLinkCaptureState::Running;
                        result = SubmitLatestFrame();
                    }

                    if (SUCCEEDED(result))
                    {
                        result = m_viewer.GetLastResult();
                    }
                }

                if (FAILED(result))
                {
                    RecordCaptureError(result);
                    StopCapture();
                }
            }
            catch (const std::bad_alloc&)
            {
                RecordCaptureError(E_OUTOFMEMORY);
                StopCapture();
            }
            catch (...)
            {
                RecordCaptureError(E_FAIL);
                StopCapture();
            }
        }

        phase = m_run->phase.load();

        if (phase == WorkerPhase::Stopped)
        {
            if (!ReleaseCapturePool())
            {
                return m_state;
            }

            {
                std::lock_guard<std::mutex> lock(m_run->mutex);
                m_run->consumersReleased = true;
            }

            m_run->changed.notify_one();
        }

        if (m_run->phase.load() == WorkerPhase::Finished)
        {
            m_run->worker.join();
            m_run.reset();

            m_state = FAILED(m_captureResult.load())
                ? HoloLinkCaptureState::Faulted
                : HoloLinkCaptureState::Idle;
        }

        return m_state;
    }

    void PreviewSession::RecordCaptureError(HRESULT result) noexcept
    {
        if (SUCCEEDED(result))
        {
            result = E_FAIL;
        }

        HRESULT expected = S_OK;
        m_captureResult.compare_exchange_strong(expected, result);
    }
}