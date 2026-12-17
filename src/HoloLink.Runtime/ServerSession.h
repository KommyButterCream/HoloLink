#pragma once

#include "HoloLinkRuntimeApi.h"
#include "StreamingServer.h"
#include "ServerActivityQueue.h"

#include "D3D11Engine/Core/D3D11RenderEngine.h"
#include "D3D11DuplicateEngine/D3D11DuplicateEngine/D3D11DuplicateEngine.h"
#include "D3D11ImageView/D3D11ImageView/ImageView.h"
#include "NVCodec/NvEncode/D3D11NvEncoder.h"

#include <dxgi.h>   // for DXGI_ADAPTER_DESC
#include <condition_variable> // for std::condition_variable
#include <atomic>   // for std::atomic
#include <cstdint>  // for std::int32_t, std::uint32_t, std::uint64_t
#include <memory>   // for std::unique_ptr
#include <mutex>    // for std::mutex
#include <span>    // for std::span
#include <thread>   // for std::jthread
#include <vector>   // for std::vector

namespace HoloLink
{
    class ServerSession final
    {
    public:
        // =====================================================================
        // 생성 / 소멸
        // =====================================================================

        explicit ServerSession(HANDLE changed) : m_changed(changed) {}
        ~ServerSession() noexcept = default;

        ServerSession(const ServerSession&) = delete;
        ServerSession& operator=(const ServerSession&) = delete;
        ServerSession(ServerSession&&) = delete;
        ServerSession& operator=(ServerSession&&) = delete;

        // =====================================================================
        // 영상 창 / 호출 스레드
        // =====================================================================

        [[nodiscard]] HRESULT CheckAccess() const noexcept;

        [[nodiscard]] HRESULT Create(HWND parent, std::int32_t width, std::int32_t height);

        [[nodiscard]] HRESULT Destroy() noexcept;

        [[nodiscard]] HRESULT Fit() noexcept;
        [[nodiscard]] HWND GetWindow() const noexcept;
        [[nodiscard]] HRESULT GetLastResult() const noexcept;
        [[nodiscard]] HRESULT GetRenderResult() const noexcept
        {
            return m_renderResult.load();
        }
        [[nodiscard]] std::uint32_t GetClientCount() const;
        [[nodiscard]] std::uint32_t DrainActivities(
            std::span<HoloLinkServerActivity> items, std::uint32_t& dropped)
        {
            return m_activities.Drain(items, dropped);
        }

        [[nodiscard]] bool DisconnectDevice(std::uint64_t epoch, IOCPNetwork::ConnectionId id);
        [[nodiscard]] HRESULT GetConnectedDevices(
            HoloLinkConnectedDevice* devices, std::uint32_t capacity, std::uint32_t& count) const;

        // =====================================================================
        // 캡처 제어
        // =====================================================================

        [[nodiscard]] HRESULT GetDisplays(
            HoloLinkDisplayInfo* displays,
            std::uint32_t capacity,
            std::uint32_t& count) const;

        [[nodiscard]] HRESULT StartCapture(std::uint32_t outputIndex, std::uint32_t targetFps);
        [[nodiscard]] HRESULT StartSharing(const HoloLinkServerConfig& config);

        void StopCapture();

        // C#에서 이벤트를 수신하면 ProcessCaptureEvent 를 호출하여 처리한다.
        [[nodiscard]] HoloLinkCaptureState ProcessCaptureEvent();

    private:
        // =====================================================================
        // 실행 중 자원
        // =====================================================================

        enum class WorkerPhase
        {
            Initializing,
            Capturing,
            Stopping,
            Finished
        };

        struct CaptureRun
        {
            // 선언 역순으로 파괴되므로 캡처 엔진보다 device가 오래 유지된다.
            D3D11RenderEngine captureEngine;
            D3D11DuplicateEngine capture;

            // 호출자 메모리를 참조하지 않도록 제어 스레드 시작 전에 실행별 설정을 소유한다.
            CaptureConfig captureConfig{};
            HoloLinkDisplayInfo display{};
            std::uint32_t bitrateBps = 40'000'000;
            IOCPNetwork::ServerOptions serverOptions{};

            // 인코더의 마지막 출력 콜백까지 서버와 스트림 정보를 유지한다.
            Protocol::StreamInfo streamInfo{};
            StreamingServer server;

            // 네트워크에 전달하는 영상 프레임의 순번
            std::uint64_t nextStreamFrameId = Protocol::InvalidFrameId;

            // 인코딩 전용 장치와 H.264 인코더
            D3D11RenderEngine encodeEngine;
            D3D11NvEncoder encoder;

            // 정상 종료 완료를 확인한 뒤에만 CaptureRun을 삭제한다.
            std::jthread worker;
        };

        struct PendingFrame
        {
            // ImageView에 제출한 프레임의 사용권과 식별 정보
            FrameLease previewLease;
            D3D11ImageView::SharedFrameId previewId{};

            // NVEncoder에 제출할 프레임의 사용권과 반납 식별자
            FrameLease encodeLease;
            std::uint64_t inputToken = 0;
        };

        // =====================================================================
        // 제어 스레드
        // =====================================================================

        [[nodiscard]] HRESULT StartRun(std::unique_ptr<CaptureRun> run);
        void RunCapture(CaptureRun& run);
        void RequestStop() noexcept;
        void NotifyControlThread() noexcept;

        void WaitForControlRequests(CaptureRun& run);

        [[nodiscard]] HRESULT SubmitRequestedKeyFrame(CaptureRun& run);

        // =====================================================================
        // D3D11 장치 초기화
        // =====================================================================

        [[nodiscard]] static HRESULT InitializeRenderEngine(D3D11RenderEngine& engine);

        [[nodiscard]] static HRESULT GetAdapterDescription(const D3D11RenderEngine& engine, DXGI_ADAPTER_DESC& description) noexcept;

        // =====================================================================
        // 캡처 및 인코더 초기화
        // =====================================================================

        [[nodiscard]] HRESULT InitializeCapture(CaptureRun& run);
        [[nodiscard]] static HRESULT CheckSelectedDisplay(const CaptureRun& run);
        [[nodiscard]] HRESULT InitializeEncoder(CaptureRun& run);
        [[nodiscard]] HRESULT RegisterCapturePool(CaptureRun& run);
        [[nodiscard]] HRESULT StartStreamingServer(CaptureRun& run);
        [[nodiscard]] HRESULT StartCaptureThreads(CaptureRun& run);

        // =====================================================================
        // 캡처 및 인코더 종료
        // =====================================================================

        void ShutdownCapture(CaptureRun& run);
        void ShutdownEncoder(CaptureRun& run);
        void UnregisterCapturePool();

        // =====================================================================
        // 캡처 콜백
        // =====================================================================

        static void OnFrameCaptured(void* userData) noexcept;
        static void OnCaptureError(CaptureEventCode code, HRESULT result, void* userData) noexcept;

        // =====================================================================
        // 미리보기 콜백
        // =====================================================================

        static void OnPreviewFrameReturned(void* userData, const D3D11ImageView::FrameReturnInfo& info) noexcept;
        static void OnRenderError(void* userData, HRESULT result) noexcept;

        // =====================================================================
        // 인코더 콜백
        // =====================================================================

        static void OnEncodeFrameReleased(const NvEncInputFrame& frame, void* userData) noexcept;
        static void OnEncodedPacket(const NvEncPacket& packet, void* userData) noexcept;
        static void OnEncoderError(NvEncErrorCode errorCode, void* userData) noexcept;

        // =====================================================================
        // 프레임 전달 및 사용권 관리
        // =====================================================================

        [[nodiscard]] HRESULT SubmitLatestFrame();
        [[nodiscard]] HRESULT SubmitEncodeFrame(const FrameLease& previewLease);
        [[nodiscard]] HRESULT SubmitImageViewFrame(FrameLease previewLease);
        [[nodiscard]] HRESULT PrepareEncodeFrame(const FrameLease& previewLease, NvEncInputFrame& inputFrame);
        [[nodiscard]] bool ReleaseEncodeFrame(const NvEncInputFrame& inputFrame) noexcept;

        // =====================================================================
        // 인코딩 결과 처리
        // =====================================================================

        [[nodiscard]] HRESULT ProcessEncodedPacket(const NvEncPacket& packet) noexcept;

        // =====================================================================
        // 오류 처리
        // =====================================================================
        [[nodiscard]] static HRESULT ToEncoderHResult(NvEncErrorCode errorCode, HRESULT nativeHResult = S_OK) noexcept;
        [[nodiscard]] bool ReturnPreviewFrame(const D3D11ImageView::SharedFrameId& id) noexcept;
        void RecordRenderError(HRESULT result) noexcept;
        void RecordCaptureError(HRESULT result) noexcept;

    private:
        // =====================================================================
        // 소유 자원 / UI 상태
        // =====================================================================

        const DWORD m_uiThreadId = GetCurrentThreadId();
        D3D11ImageView::ImageView m_viewer;

        const HANDLE m_changed;
        ServerActivityQueue m_activities{ m_changed };
        std::unique_ptr<CaptureRun> m_run;

        std::atomic<WorkerPhase> m_phase = WorkerPhase::Finished;
        // 정지 및 IDR 요청이 발생하면 대기 중인 제어 스레드를 깨운다.
        std::mutex m_controlMutex;
        std::condition_variable m_controlChanged;
        bool m_controlWake = false;

        // 최신 프레임 사용권을 즉시 확보하지 못한 경우 반납 시 재시도한다.
        std::atomic<bool> m_retryKeyFrame = false;
        std::atomic<bool> m_fitPending = false;

        std::uint64_t m_viewerPoolGeneration = 0;
        bool m_firstFrame = true;

        // 공유를 시작할 때마다 이전 스트림과 구분되는 세대를 발급한다.
        std::uint64_t m_nextStreamEpoch = Protocol::InvalidEpoch;

        // 첫 실패를 보존하며 제어·렌더 스레드에서도 기록할 수 있다.
        std::atomic<HRESULT> m_renderResult = S_OK;
        std::atomic<HRESULT> m_captureResult = S_OK;

        // 캡처 스레드와 제어 스레드의 인코더 입력 제출을 직렬화한다.
        std::mutex m_encodeSubmitMutex; // 인코더 입력 준비와 제출 순서

        // 캡처 제출과 미리보기 및 인코더 반납 콜백이 함께 접근한다.
        std::mutex m_framesMutex;   // 프레임 사용권 및 입력 토큰
        std::vector<PendingFrame> m_pendingFrames;

        // m_framesMutex를 잡은 상태에서 발급하며 0은 사용하지 않는다.
        std::uint64_t m_nextInputToken = 0;
    };
}
