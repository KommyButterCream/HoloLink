#pragma once

#include "HoloLinkRuntimeApi.h"
#include "StreamingClient.h"
#include "StreamProtocol.h"

#include "D3D11Engine/Device/D3D11Device.h"
#include "D3D11ImageView/D3D11ImageView/ImageView.h"
#include "NVCodec/NvDecode/D3D11NvDecoder.h"

#include <array> // for std::array
#include <atomic> // for std::atomic
#include <chrono> // for std::chrono::steady_clock, std::chrono::microseconds
#include <condition_variable> // for std::condition_variable
#include <cstddef> // for std::size_t
#include <cstdint> // for std::int16_t, std::int32_t, std::uint8_t, std::uint16_t, std::uint32_t, std::uint64_t
#include <mutex> // for std::mutex
#include <optional> // for std::optional
#include <thread> // for std::jthread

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

		[[nodiscard]] HRESULT QueueMouseMove(std::int32_t x, std::int32_t y) noexcept;

		[[nodiscard]] HRESULT QueueMouseButton(
		    std::int32_t x,
		    std::int32_t y,
		    Protocol::MouseButton button,
		    Protocol::ButtonAction action) noexcept;

		[[nodiscard]] HRESULT QueueMouseWheel(
		    std::int32_t x,
		    std::int32_t y,
		    Protocol::WheelDirection direction,
		    std::int16_t delta) noexcept;

		[[nodiscard]] HRESULT QueueKeyboard(
		    std::uint16_t scanCode,
		    Protocol::ButtonAction action,
		    std::uint8_t keyFlags) noexcept;

		[[nodiscard]] HRESULT QueueReleaseAll() noexcept;

		[[nodiscard]] HWND GetWindow() const noexcept;

		[[nodiscard]] HRESULT GetLastResult() const noexcept;

		[[nodiscard]] HoloLinkErrorInfo GetErrorInfo() const noexcept
		{
			return m_error.load();
		}

		[[nodiscard]] HRESULT GetRenderResult() const noexcept
		{
			// 일반 명령의 마지막 오류는 렌더 중단을 뜻하지 않는다.
			return m_renderResult.load();
		}

		// =====================================================================
		// 연결 제어
		// =====================================================================

		[[nodiscard]] HRESULT Connect(const char* serverAddress, std::uint16_t port);

		void Disconnect() noexcept;

		[[nodiscard]] HoloLinkConnectionState ProcessConnectionEvent();

		// =====================================================================
		// 수신 통계
		// =====================================================================

		struct Statistics
		{
			Protocol::StreamInfo m_stream{};
			double m_presentedFps = 0.0;
			double m_receivedMbps = 0.0;
			bool m_hasRates = false;
			std::optional<std::chrono::microseconds> m_roundTripTime;
		};

		// UI 스레드에서 조회한다. 연결 전후에는 통계가 없고 첫 구간은 측정 중일 수 있다.
		[[nodiscard]] std::optional<Statistics> GetStatistics() noexcept;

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
			std::uint64_t m_epoch = Protocol::InvalidEpoch;
			Clock::time_point m_deadline = Clock::time_point::max();
			Clock::time_point m_nextRequest = Clock::time_point::max();
			std::uint32_t m_remaining = 0;

			bool IsWaiting() const noexcept
			{
				return m_epoch != Protocol::InvalidEpoch;
			}

			void Begin(std::uint64_t streamEpoch, bool initial) noexcept;
			std::uint64_t ConsumeRequest(Clock::time_point now) noexcept;
		};

		struct PendingFrame
		{
			const D3D11NvDecoder::Frame* m_frame = nullptr;
			D3D11ImageView::SharedFrameId m_id{};
		};

		struct ConnectionRun
		{
			explicit ConnectionRun(ClientSession& session)
				: m_owner(session)
			{
			}

			ClientSession& m_owner;

			// 디코더 출력 풀 정보
			D3D11NvDecoder::SharedOutputPool m_pool{};

			std::uint64_t m_viewerGeneration = 0;
			std::uint64_t m_sequence = 0;

			std::mutex m_framesMutex;

			// ImageView에 제출한 프레임 사용권
			std::array<PendingFrame, OutputSlotCount> m_pending{};
		};

		struct StatisticsWindow
		{
			Statistics m_snapshot{};
			std::chrono::steady_clock::time_point m_startedAt{};
			std::uint64_t m_presentedAtStart = 0;
			std::uint64_t m_receivedBytes = 0;
			void Update(std::uint64_t presented) noexcept;
		};

		// =====================================================================
		// 제어 스레드
		// =====================================================================

		[[nodiscard]] HRESULT QueueInput(Protocol::InputEvent input, std::int32_t x, std::int32_t y) noexcept;
		[[nodiscard]] bool PushInputLocked(Protocol::InputEvent& input) noexcept;
		void ClearInputsLocked() noexcept;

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
		void RequestStop(HoloLinkErrorInfo info = {}) noexcept;
		HRESULT StopForDecoderError(HoloLinkErrorSource source) noexcept;

		// =====================================================================
		// 디코더 초기화 및 종료
		// =====================================================================

		[[nodiscard]] HRESULT InitializeDecoder();

		[[nodiscard]] HRESULT StartDecoder(ConnectionRun& run);

		void ShutdownConnection(ConnectionRun& run);
		void ReleaseOutputFrame(const D3D11NvDecoder::Frame& frame, bool retire);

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

		[[nodiscard]] bool ReturnFrame(
			ConnectionRun& run,
			const D3D11ImageView::SharedFrameId& id,
			bool retire = false);

		// =====================================================================
		// 오류 변환 및 상태 변경
		// =====================================================================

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

		// 첫 실패의 HRESULT와 상세 정보를 한 번에 게시한다.
		std::atomic<HoloLinkErrorInfo> m_error{};

		// 렌더 오류는 재접속 시 유지하고 영상 창을 다시 생성할 때 초기화한다.
		std::atomic<HRESULT> m_renderResult = S_OK;

		// =====================================================================
		// 제어 요청 / IDR 복구
		// =====================================================================

		std::mutex m_controlMutex;
		std::condition_variable m_controlChanged;
		IdrWait m_idrWait;
		std::atomic<ControlRequest> m_control = ControlRequest::Stop;

		// UI 조회와 제어 스레드의 Stop이 겹쳐도 네트워크 객체는 세션과 함께 유지한다.
		StreamingClient m_client;
		StatisticsWindow m_statistics; // m_controlMutex로 보호한다.

		// 입력 큐는 UI 스레드와 제어 스레드가 m_controlMutex로 보호한다.
		static constexpr std::size_t InputCapacity = 256;
		std::array<Protocol::InputEvent, InputCapacity> m_inputs{};
		std::size_t m_inputHead = 0;
		std::size_t m_inputCount = 0;

		// =====================================================================
		// 영상 출력
		// =====================================================================
		D3D11ImageView::ImageView m_viewer;

		// =====================================================================
		// 디코딩 리소스
		// =====================================================================

		// 디코더가 빌린 게이트가 유지되도록 장치를 먼저 선언한다.
		D3D11Engine::D3D11Device m_decodeDevice;
		D3D11NvDecoder m_decoder;

		// =====================================================================
		// 제어 스레드
		// =====================================================================

		std::jthread m_worker;
	};
}
