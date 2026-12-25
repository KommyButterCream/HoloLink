#pragma once

#include "HoloLinkRuntimeApi.h"
#include "StreamingServer.h"
#include "ServerActivityQueue.h"
#include "RemoteInputController.h"

#include "D3D11Engine/Device/D3D11Device.h"
#include "D3D11DuplicateEngine/D3D11DuplicateEngine/D3D11DuplicateEngine.h"
#include "D3D11ImageView/D3D11ImageView/ImageView.h"
#include "NVCodec/NvEncode/D3D11NvEncoder.h"

#include <atomic> // for std::atomic
#include <condition_variable> // for std::condition_variable
#include <cstdint> // for std::int32_t, std::uint32_t, std::uint64_t
#include <memory> // for std::unique_ptr
#include <mutex> // for std::mutex
#include <span> // for std::span
#include <thread> // for std::jthread
#include <vector> // for std::vector

namespace HoloLink
{
	class ServerSession final
	{
	public:
		// =====================================================================
		// 생성 / 소멸
		// =====================================================================

		explicit ServerSession(HANDLE changed)
			: m_changed(changed)
		{
		}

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

		[[nodiscard]] std::uint32_t GetClientCount() const;

		[[nodiscard]] std::uint32_t DrainActivities(std::span<HoloLinkServerActivity> items, std::uint32_t& dropped)
		{
			return m_activities.Drain(items, dropped);
		}

		[[nodiscard]] bool DisconnectDevice(std::uint64_t epoch, IOCPNetwork::ConnectionId id);
		[[nodiscard]] HRESULT GetConnectedDevices(
			HoloLinkConnectedDevice* devices,
			std::uint32_t capacity,
			std::uint32_t& count) const;

		// =====================================================================
		// 화면 공유 제어
		// =====================================================================

		[[nodiscard]] HRESULT GetDisplays(
			HoloLinkDisplayInfo* displays,
			std::uint32_t capacity,
			std::uint32_t& count) const;

		[[nodiscard]] HRESULT StartSharing(const HoloLinkServerConfig& config);

		void StopSharing();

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

		struct PendingFrame
		{
			// ImageView에 제출한 프레임의 사용권과 식별 정보
			FrameLease m_previewLease;
			D3D11ImageView::SharedFrameId m_previewId{};

			// NVEncoder에 제출할 프레임의 사용권과 반납 식별자
			FrameLease m_encodeLease;
			std::uint64_t m_inputToken = 0;
		};

		struct CaptureRun
		{
			// 캡처와 인코더가 빌린 게이트는 각 장치와 함께 마지막에 해제한다.
			D3D11Engine::D3D11Device m_captureDevice;
			D3D11DuplicateEngine m_capture;

			// 호출자 메모리를 참조하지 않도록 제어 스레드 시작 전에 실행별 설정을 소유한다.
			CaptureConfig m_captureConfig{};
			HoloLinkDisplayInfo m_display{};
			std::uint32_t m_bitrateBps = 0;
			IOCPNetwork::ServerOptions m_serverOptions{};

			RemoteInputController m_remoteInput;
			StreamingServer m_server;

			// 인코딩 전용 장치와 H.264 인코더
			D3D11Engine::D3D11Device m_encodeDevice;
			D3D11NvEncoder m_encoder;

			// 캡처 스레드와 제어 스레드의 인코더 입력 제출을 직렬화한다.
			std::mutex m_encodeSubmitMutex; // 인코더 입력 준비와 제출 순서

			// 캡처 제출과 미리보기 및 인코더 반납 콜백이 함께 접근한다.
			std::mutex m_framesMutex;   // 프레임 사용권 및 입력 토큰
			std::vector<PendingFrame> m_pendingFrames;

			// m_framesMutex를 잡은 상태에서 발급하며 0은 사용하지 않는다.
			std::uint64_t m_nextInputToken = 0;
			// 최신 프레임 사용권을 즉시 확보하지 못한 경우 반납 시 재시도한다.
			std::atomic<bool> m_retryKeyFrame = false;

			std::uint64_t m_viewerPoolGeneration = 0;

			std::jthread m_worker;
		};

		// =====================================================================
		// 제어 스레드
		// =====================================================================

		[[nodiscard]] HRESULT StartWorker(std::unique_ptr<CaptureRun> run);
		void RunCapture(CaptureRun& run);
		void RequestStop() noexcept;
		void NotifyControlThread() noexcept;

		void WaitForControlRequests(CaptureRun& run);
		void ProcessRemoteInput(CaptureRun& run);

		[[nodiscard]] HRESULT SubmitRequestedKeyFrame(CaptureRun& run);

		// =====================================================================
		// 캡처 및 인코더 초기화
		// =====================================================================

		[[nodiscard]] HRESULT InitializeRun(CaptureRun& run);
		[[nodiscard]] HRESULT InitializeCapture(CaptureRun& run);
		[[nodiscard]] static HRESULT CheckSelectedDisplay(const CaptureRun& run);
		[[nodiscard]] HRESULT InitializeEncoder(CaptureRun& run);
		[[nodiscard]] HRESULT RegisterCapturePool(CaptureRun& run);
		[[nodiscard]] HRESULT StartStreamingServer(CaptureRun& run);
		[[nodiscard]] HRESULT StartSharingThreads(CaptureRun& run);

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
		[[nodiscard]] HRESULT SubmitEncodeFrame(FrameLease lease);
		[[nodiscard]] HRESULT SubmitImageViewFrame(FrameLease previewLease);
		[[nodiscard]] HRESULT PrepareEncodeFrame(FrameLease lease, NvEncInputFrame& inputFrame);
		[[nodiscard]] bool ReleaseEncodeFrame(const NvEncInputFrame& inputFrame) noexcept;

		// =====================================================================
		// 인코딩 결과 처리
		// =====================================================================

		[[nodiscard]] HRESULT ProcessEncodedPacket(const NvEncPacket& packet) noexcept;

		// =====================================================================
		// 오류 처리
		// =====================================================================
		[[nodiscard]] static HRESULT ToEncoderHResult(NvEncErrorCode errorCode, HRESULT nativeHResult) noexcept;
		[[nodiscard]] bool ReturnPreviewFrame(const D3D11ImageView::SharedFrameId& id) noexcept;
		void RecordRenderError(HRESULT result) noexcept;
		HRESULT RecordEncoderError(const NvEncErrorInfo& error, HoloLinkErrorSource source) noexcept;
		void RecordCaptureError(HoloLinkErrorInfo info) noexcept;

	private:
		// =====================================================================
		// 소유 자원 / UI 상태
		// =====================================================================

		const DWORD m_uiThreadId = GetCurrentThreadId();			// 객체를 생성한 UI 스레드 식별
		D3D11ImageView::ImageView m_viewer;							// 서버 화면 미리보기

		const HANDLE m_changed;										// C#에 상태 변경을 알리는 Event Handle
		ServerActivityQueue m_activities{ m_changed };				// 접속 및 종료 기록 보관
		std::unique_ptr<CaptureRun> m_run;							// 현재 실행 중인 캡처 및 공유 자원

		std::atomic<WorkerPhase> m_phase = WorkerPhase::Finished;	// 내부 실행 상태
		std::mutex m_controlMutex;									// 제어 스레드 대기 상태 보호
		std::condition_variable m_controlChanged;					// 제어 스레드를 깨우는 조건 변수
		bool m_controlWake = false;									// 처리할 제어 요청이 있음을 기록

		std::uint64_t m_nextStreamEpoch = Protocol::InvalidEpoch;	// 새로운 스트림 세대 발급

		std::atomic<HRESULT> m_renderResult = S_OK;					// ImageView 렌더링 오류 보관
		std::atomic<HoloLinkErrorInfo> m_error{};					// 실행 중 발생한 첫 번째 오류 정보 보관
	};
}
