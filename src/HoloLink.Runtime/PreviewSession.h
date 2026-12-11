#pragma once

#include "HoloLinkRuntimeApi.h"

#include "D3D11Engine/Core/D3D11RenderEngine.h"
#include "D3D11DuplicateEngine/D3D11DuplicateEngine/D3D11DuplicateEngine.h"
#include "D3D11ImageView/D3D11ImageView/ImageView.h"

#include <atomic>             // for std::atomic
#include <condition_variable> // for std::condition_variable
#include <cstdint>            // for std::int32_t, std::uint32_t, std::uint64_t
#include <memory>             // for std::unique_ptr
#include <mutex>              // for std::mutex
#include <thread>             // for std::jthread
#include <vector>             // for std::vector
namespace HoloLink
{
    class PreviewSession final
    {
    public:
        // =====================================================================
        // 생성 / 소멸
        // =====================================================================

        PreviewSession() = default;
        ~PreviewSession() noexcept = default;

        PreviewSession(const PreviewSession&) = delete;
        PreviewSession& operator=(const PreviewSession&) = delete;
        PreviewSession(PreviewSession&&) = delete;
        PreviewSession& operator=(PreviewSession&&) = delete;

        // =====================================================================
        // 영상 창 / 호출 스레드
        // =====================================================================

        [[nodiscard]] HRESULT CheckAccess() const noexcept;

        [[nodiscard]] HRESULT Create(HWND parent, std::int32_t width, std::int32_t height);

        [[nodiscard]] HRESULT Destroy() noexcept;

        [[nodiscard]] HRESULT Resize(std::int32_t width, std::int32_t height) noexcept;

        [[nodiscard]] HRESULT Fit() noexcept;
        [[nodiscard]] HWND GetWindow() const noexcept;
        [[nodiscard]] HRESULT GetLastResult() const noexcept;

        // =====================================================================
        // 캡처 제어
        // =====================================================================

        [[nodiscard]] HRESULT StartCapture(std::uint32_t outputIndex, std::uint32_t targetFps);

        void StopCapture();

        [[nodiscard]] HoloLinkCaptureState PumpCapture();

    private:
        // =====================================================================
        // 실행 중 자원
        // =====================================================================

        enum class WorkerPhase
        {
            Initializing,
            Capturing,
            Stopped,
            Finished
        };

        struct CaptureRun
        {
            // 선언 역순으로 파괴되므로 캡처 엔진보다 device가 오래 유지된다.
            D3D11RenderEngine engine;
            D3D11DuplicateEngine capture;

            std::atomic<WorkerPhase> phase = WorkerPhase::Initializing;

            std::mutex mutex;
            std::condition_variable changed;
            bool stopRequested = false;
            bool consumersReleased = false;

            // 정상 종료 완료를 확인한 뒤에만 CaptureRun을 삭제한다.
            std::jthread worker;
        };

        struct PendingFrame
        {
            FrameLease lease;
            D3D11ImageView::SharedFrameId id;
        };

        // =====================================================================
        // 제어 스레드
        // =====================================================================

        void RunCapture(CaptureRun& run, CaptureConfig config);

        // =====================================================================
        // UI 스레드 표시 처리
        // =====================================================================

        [[nodiscard]] HRESULT RegisterCapturePool();
        [[nodiscard]] HRESULT SubmitLatestFrame();
        [[nodiscard]] bool ReleaseCapturePool();

        // =====================================================================
        // 렌더 콜백 / 오류
        // =====================================================================

        static void OnFrameReturned(void* userData, const D3D11ImageView::FrameReturnInfo& info) noexcept;

        void RecordCaptureError(HRESULT result) noexcept;

    private:
        // =====================================================================
        // 소유 자원 / UI 상태
        // =====================================================================

        const DWORD m_uiThreadId = GetCurrentThreadId();
        D3D11ImageView::ImageView m_viewer;

        std::unique_ptr<CaptureRun> m_run;
        HoloLinkCaptureState m_state = HoloLinkCaptureState::Idle;

        std::uint64_t m_viewerPoolGeneration = 0;
        std::uint64_t m_lastSubmittedFrame = 0;

        // 첫 실패를 보존하며 제어·렌더 스레드에서도 기록할 수 있다.
        std::atomic<HRESULT> m_captureResult = S_OK;

        // UI 제출과 렌더 반환 콜백이 함께 접근한다.
        std::mutex m_framesMutex;
        std::vector<PendingFrame> m_pendingFrames;
    };
}