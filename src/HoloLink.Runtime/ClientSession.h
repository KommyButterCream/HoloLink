#pragma once

#include "HoloLinkRuntimeApi.h"
#include "StreamingClient.h"
#include "StreamProtocol.h"

#include "D3D11Engine/Core/D3D11RenderEngine.h"
#include "D3D11ImageView/D3D11ImageView/ImageView.h"
#include "NVCodec/NvDecode/D3D11NvDecoder.h"

#include <chrono> // for std::chrono::steady_clock
#include <condition_variable> // for std::condition_variable
#include <array>    // for std::array
#include <mutex>    // for std::mutex
#include <atomic>   // for std::atomic
#include <cstdint>  // for std::int32_t, std::uint16_t, std::uint32_t, std::uint64_t
#include <thread>   // for std::jthread

namespace HoloLink
{
    class ClientSession final
    {
    public:
        // =====================================================================
        // 생성 / 소멸
        // =====================================================================

        explicit ClientSession(HANDLE changed)
            : m_changed(changed)
        {
        }

        ~ClientSession() noexcept;

        ClientSession(const ClientSession&) = delete;
        ClientSession& operator=(const ClientSession&) = delete;

        ClientSession(ClientSession&&) = delete;
        ClientSession& operator=(ClientSession&&) = delete;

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

        // =====================================================================
        // 연결 제어
        // =====================================================================

        [[nodiscard]] HRESULT Connect(const char* serverAddress, std::uint16_t port);

        void Disconnect() noexcept;

        [[nodiscard]] HoloLinkConnectionState ProcessConnectionEvent();

    private:
        // =====================================================================
        // 연결 실행 리소스
        // =====================================================================

        static constexpr std::uint32_t OutputSlotCount = 8;

        enum class ControlRequest
        {
            Idle,
            RegisterPool,
            Stop
        };

        struct IdrWait
        {
            using Clock = std::chrono::steady_clock;
            std::uint64_t epoch = Protocol::InvalidEpoch;
            Clock::time_point deadline = Clock::time_point::max();
            Clock::time_point nextRequest = Clock::time_point::max();
            std::uint32_t remaining = 0;
        };

        struct PendingFrame
        {
            const D3D11NvDecoder::Frame* frame = nullptr;
            D3D11ImageView::SharedFrameId id{};
        };

        struct ConnectionRun
        {
            explicit ConnectionRun(ClientSession& session)
                : owner(session)
            {
            }

            ClientSession& owner;

            // 디코더 출력 풀 정보
            D3D11NvDecoder::SharedOutputPool pool{};

            std::uint64_t viewerGeneration = 0;
            std::uint64_t sequence = 0;

            bool fitOnCopy = true;

            std::mutex framesMutex;

            // ImageView에 제출한 프레임 사용권
            std::array<PendingFrame, OutputSlotCount> pending{};

            // 역순 소멸 중에도 콜백이 참조하는 위 멤버들은 유지한다.
            StreamingClient client;
        };

        // =====================================================================
        // 제어 스레드
        // =====================================================================

        void FinishConnection();
        void RunConnection(IOCPNetwork::ClientOptions options) noexcept;

        [[nodiscard]] HRESULT StartConnection(ConnectionRun& run, const IOCPNetwork::ClientOptions& options);

        [[nodiscard]] StreamingClient::Callbacks CreateCallbacks();

        void WaitForControlRequests(ConnectionRun& run) noexcept;
        void BeginIdrWait(std::uint64_t epoch, bool initial) noexcept;
        [[nodiscard]] bool PostControlRequest(ControlRequest request) noexcept;

        [[nodiscard]] bool IsReceiving() const noexcept;

        void MarkConnected() noexcept;

        void RecordRenderError(HRESULT result) noexcept;
        void RequestStop(HRESULT result = S_OK) noexcept;

        // =====================================================================
        // 디코더 초기화 및 종료
        // =====================================================================

        [[nodiscard]] HRESULT InitializeDecodeEngine();

        [[nodiscard]] HRESULT InitializeDecoder();

        [[nodiscard]] HRESULT StartDecoder(ConnectionRun& run);

        void ShutdownConnection(ConnectionRun& run);

        // =====================================================================
        // 스트리밍 콜백
        // =====================================================================

        [[nodiscard]] bool OnStreamInfo(const Protocol::StreamInfo& info) noexcept;

        [[nodiscard]] bool OnEncodedFrame(const Protocol::EncodedFrameView& frame) noexcept;

        void OnDisconnected(IOCPNetwork::DisconnectInfo info) noexcept;

        // =====================================================================
        // NVDecoder 콜백
        // =====================================================================

        static void OnDecodedFrame(const D3D11NvDecoder::Frame& frame, void* userData) noexcept;

        static void OnDecoderError(NvDecErrorCode errorCode, void* userData) noexcept;

        // =====================================================================
        // ImageView 콜백
        // =====================================================================

        static void OnFrameReturned(void* userData, const D3D11ImageView::FrameReturnInfo& info) noexcept;

        static void OnRenderError(void* userData, HRESULT result) noexcept;

        // =====================================================================
        // 공유 출력 풀 및 프레임 사용권
        // =====================================================================

        [[nodiscard]] bool PrepareOutputPool(ConnectionRun& run, const D3D11NvDecoder::Frame& frame);

        [[nodiscard]] HRESULT RegisterOutputPool(ConnectionRun& run);

        [[nodiscard]] HRESULT UnregisterOutputPool(ConnectionRun& run);

        [[nodiscard]] HRESULT SubmitDecodedFrame(ConnectionRun& run, const D3D11NvDecoder::Frame& frame);

        [[nodiscard]] bool ReturnFrame(ConnectionRun& run, const D3D11ImageView::SharedFrameId& id, bool retire = false);

        // =====================================================================
        // 오류 변환 및 상태 변경
        // =====================================================================

        [[nodiscard]] static HRESULT ToStartHResult(IOCPNetwork::StartResult result) noexcept;

        [[nodiscard]] static HRESULT ToDisconnectHResult(IOCPNetwork::DisconnectInfo info) noexcept;

        [[nodiscard]] static HRESULT ToDecoderHResult(const NvDecErrorInfo& error) noexcept;

        void CompleteConnection() noexcept;

    private:
        // =====================================================================
        // UI 스레드 및 이벤트
        // =====================================================================

        const DWORD m_uiThreadId = GetCurrentThreadId();

        // 관리 코드가 소유하며 세션 소멸까지 유효해야 한다.
        const HANDLE m_changed;

        // =====================================================================
        // 연결 제어 및 실행 상태
        // =====================================================================

        std::atomic<HoloLinkConnectionState> m_state = HoloLinkConnectionState::Idle;

        std::atomic<HRESULT> m_connectionResult = S_OK;

        // 렌더 오류는 재접속 시 유지하고 영상 창을 다시 생성할 때 초기화한다.
        std::atomic<HRESULT> m_renderResult = S_OK;

        // =====================================================================
        // 제어 요청 / IDR 복구
        // =====================================================================

        std::mutex m_controlMutex;
        std::condition_variable m_controlChanged;
        IdrWait m_idrWait;
        std::atomic<ControlRequest> m_control = ControlRequest::Stop;

        // =====================================================================
        // 영상 출력
        // =====================================================================
        std::atomic<bool> m_fitPending = false;

        D3D11ImageView::ImageView m_viewer;

        // =====================================================================
        // 디코딩 리소스
        // =====================================================================

        // 디코더가 빌린 게이트는 엔진의 멤버다. 역순 소멸로 디코더부터 정리한다.
        D3D11RenderEngine m_decodeEngine;
        D3D11NvDecoder m_decoder;

        // =====================================================================
        // 제어 스레드
        // =====================================================================

        std::jthread m_worker;
    };
}
