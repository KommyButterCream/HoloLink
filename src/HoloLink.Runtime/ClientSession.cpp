#include "ClientSession.h"

#include "SessionDevice.h"
#include "SessionSupport.h"
#include "StreamProtocol.h"

#include <Windows.h> // for RECT, HWND, GetClientRect, HRESULT_FROM_WIN32, ERROR_CONNECTION_ABORTED

#include <algorithm> // for std::min
#include <array> // for std::array
#include <chrono> // for std::chrono::steady_clock, std::chrono::duration, std::chrono::microseconds, std::chrono::milliseconds, std::chrono::seconds
#include <cstdint> // for std::int16_t, std::int32_t, std::uint8_t, std::uint16_t, std::uint32_t, std::uint64_t
#include <exception> // for std::terminate
#include <mutex> // for std::lock_guard, std::mutex, std::unique_lock
#include <new> // for std::bad_alloc
#include <optional> // for std::optional, std::nullopt
#include <thread> // for std::jthread
#include <utility> // for std::move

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

		bool TryMapInputPoint(
		    const RECT& bounds,
		    const Protocol::StreamInfo& stream,
		    std::int32_t x,
		    std::int32_t y,
		    Protocol::InputEvent& input) noexcept
		{
			const double width = bounds.right - bounds.left;
			const double height = bounds.bottom - bounds.top;

			if (width <= 0 || height <= 0 || !Protocol::IsValidFrameSize(stream.m_width, stream.m_height))
			{
				return false;
			}

			// Camera::Fit과 같은 배율과 여백을 사용한다.
			const double scale = (std::min)(width / stream.m_width, height / stream.m_height);
			const double offsetX = (width - stream.m_width * scale) * 0.5;
			const double offsetY = (height - stream.m_height * scale) * 0.5;
			const double sourceX = (x + 0.5 - offsetX) / scale;
			const double sourceY = (y + 0.5 - offsetY) / scale;

			if (sourceX < 0 || sourceY < 0 || sourceX >= stream.m_width || sourceY >= stream.m_height)
			{
				return false;
			}

			input.m_x = static_cast<std::uint16_t>(sourceX);
			input.m_y = static_cast<std::uint16_t>(sourceY);

			return true;
		}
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
		return GetCurrentThreadId() == m_uiThreadId ? S_OK : RPC_E_WRONG_THREAD;
	}

	HRESULT ClientSession::Create(HWND parent, std::int32_t width, std::int32_t height)
	{
		// 부모 HWND의 클라이언트 영역에 원격 영상 출력 창을 생성한다.
		if (parent == nullptr || width <= 0 || height <= 0)
		{
			return E_INVALIDARG;
		}

		const auto state = m_state.load();

		if (state != HoloLinkConnectionState::Idle && state != HoloLinkConnectionState::Faulted)
		{
			return HRESULT_FROM_WIN32(ERROR_BUSY);
		}

		if (m_viewer.GetWindow() != nullptr)
		{
			return HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS);
		}

		const RECT bounds{ 0, 0, static_cast<LONG>(width), static_cast<LONG>(height) };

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

		if (state != HoloLinkConnectionState::Idle && state != HoloLinkConnectionState::Faulted)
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

	HRESULT ClientSession::QueueMouseMove(std::int32_t x, std::int32_t y) noexcept
	{
		Protocol::InputEvent input{};
		input.m_type = Protocol::InputType::MouseMove;

		return QueueInput(input, x, y);
	}

	HRESULT ClientSession::QueueMouseButton(
	    std::int32_t x,
	    std::int32_t y,
	    Protocol::MouseButton button,
	    Protocol::ButtonAction action) noexcept
	{
		Protocol::InputEvent input{};
		input.m_type = Protocol::InputType::MouseButton;
		input.m_button = button;
		input.m_action = action;

		return QueueInput(input, x, y);
	}

	HRESULT ClientSession::QueueMouseWheel(
	    std::int32_t x,
	    std::int32_t y,
	    Protocol::WheelDirection direction,
	    std::int16_t delta) noexcept
	{
		Protocol::InputEvent input{};
		input.m_type = Protocol::InputType::MouseWheel;
		input.m_direction = direction;
		input.m_delta = delta;

		return QueueInput(input, x, y);
	}

	HRESULT ClientSession::QueueKeyboard(
	    std::uint16_t scanCode,
	    Protocol::ButtonAction action,
	    std::uint8_t keyFlags) noexcept
	{
		Protocol::InputEvent input{};
		input.m_type = Protocol::InputType::Keyboard;
		input.m_scanCode = scanCode;
		input.m_action = action;
		input.m_keyFlags = keyFlags;

		return QueueInput(input, 0, 0);
	}

	HRESULT ClientSession::QueueReleaseAll() noexcept
	{
		Protocol::InputEvent input{};
		input.m_type = Protocol::InputType::ReleaseAll;

		return QueueInput(input, 0, 0);
	}

	HWND ClientSession::GetWindow() const noexcept
	{
		// ImageView가 소유한 자식 HWND를 빌려 반환한다.
		return m_viewer.GetWindow();
	}

	HRESULT ClientSession::GetLastResult() const noexcept
	{
		// 연결 오류를 우선 반환하고 렌더 스레드 오류도 함께 확인한다.
		const HRESULT connectionResult = GetErrorInfo().result;

		if (FAILED(connectionResult))
		{
			return connectionResult;
		}

		const HRESULT renderResult = GetRenderResult();

		return FAILED(renderResult) ? renderResult : m_viewer.GetLastResult();
	}

	HRESULT ClientSession::Connect(const char* serverAddress, std::uint16_t port)
	{
		// 연결할 주소와 네트워크 설정을 준비하고 제어 스레드를 시작한다.
		if (serverAddress == nullptr || serverAddress[0] == '\0' || port == 0)
		{
			return E_INVALIDARG;
		}

		const auto state = m_state.load();

		if (state != HoloLinkConnectionState::Idle && state != HoloLinkConnectionState::Faulted)
		{
			return HRESULT_FROM_WIN32(ERROR_BUSY);
		}

		// 이전 연결 정리
		FinishConnection();

		const HRESULT renderResult = GetRenderResult();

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
			m_error.store({});
			IOCPNetwork::ClientOptions options{};

			options.serverAddress = serverAddress;
			options.port = port;
			options.network.noDelay = true;
			options.network.heartbeatInterval = std::chrono::seconds(1);

			options.network.maxRecvPacketSize = Protocol::MaxWirePacketBytes;
			options.network.maxSendPacketSize = Protocol::MaxWirePacketBytes;
			options.network.maxPacketPoolBytes = 64 * 1024 * 1024;
			options.network.maxPendingJobs = 1024;
			options.network.maxPendingPacketBytes = 32 * 1024 * 1024;

			m_control.store(ControlRequest::Idle);

			m_state.store(HoloLinkConnectionState::Connecting);

			// 연결 준비 중 발생한 렌더 오류가 종료 요청에서 누락되지 않도록 확인한다.
			const HRESULT pendingRenderResult = m_renderResult.load();

			if (FAILED(pendingRenderResult))
			{
				StoreFirstError(m_error, { pendingRenderResult });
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
			StoreFirstError(m_error, { E_OUTOFMEMORY });
		}
		catch (...)
		{
			StoreFirstError(m_error, { E_FAIL });
		}

		m_state.store(HoloLinkConnectionState::Faulted);

		SetEvent(m_changed);

		return GetErrorInfo().result;
	}

	void ClientSession::Disconnect() noexcept
	{
		// UI 스레드에서는 종료만 요청하고 실제 네트워크 정리는 제어 스레드에 맡긴다.
		RequestStop();
	}

	HoloLinkConnectionState ClientSession::ProcessConnectionEvent()
	{
		auto state = m_state.load();

		if (state == HoloLinkConnectionState::Idle || state == HoloLinkConnectionState::Faulted)
		{
			// 이전 연결 정리
			FinishConnection();

			// 연결하지 않은 상태에서도 ImageView의 렌더 오류가 발생할 수 있다.
			if (FAILED(m_renderResult.load()))
			{
				// WPF가 없는 네이티브 호스트에서도 마지막 화면이 남지 않게 한다.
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
				m_statistics.m_snapshot.m_stream.m_epoch == Protocol::InvalidEpoch)
			{
				return std::nullopt;
			}

			// 연결 직후나 연속 조회 시 짧은 구간으로 계산한 값이 튀지 않게 한다.
			m_statistics.Update(m_viewer.GetPresentedFrameCount());
			result = m_statistics.m_snapshot;
		}

		// 엔진의 세션 락과 제어 락을 중첩하지 않는다. 첫 응답 전에는 RTT만 비어 있다.
		std::chrono::microseconds elapsed{};
		if (m_client.TryGetRoundTripTime(elapsed))
		{
			result.m_roundTripTime = elapsed;
		}

		if (m_state.load() != HoloLinkConnectionState::Connected)
		{
			return std::nullopt;
		}

		return result;
	}

	void ClientSession::IdrWait::Begin(std::uint64_t streamEpoch, bool initial) noexcept
	{
		const auto now = Clock::now();
		m_epoch = streamEpoch;
		m_deadline = now + (initial ? InitialIdrTimeout : RecoveryTimeout);
		// 최초 Ready는 이미 IDR을 요청했다. 복구는 즉시 요청한다.
		m_nextRequest = initial ? now + RetryInterval : now;
		m_remaining = initial ? MaxRetries : MaxRetries + 1;
	}

	std::uint64_t ClientSession::IdrWait::ConsumeRequest(Clock::time_point now) noexcept
	{
		m_nextRequest = --m_remaining == 0 ? Clock::time_point::max() : now + RetryInterval;

		return m_epoch;
	}

	void ClientSession::StatisticsWindow::Update(std::uint64_t presented) noexcept
	{
		const auto now = std::chrono::steady_clock::now();
		const auto elapsed = now - m_startedAt;

		if (elapsed >= std::chrono::milliseconds(500))
		{
			const double seconds = std::chrono::duration<double>(elapsed).count();

			m_snapshot.m_presentedFps = static_cast<double>(presented - m_presentedAtStart) / seconds;
			m_snapshot.m_receivedMbps = static_cast<double>(m_receivedBytes) * 8.0 / 1'000'000.0 / seconds;
			m_snapshot.m_hasRates = true;
			m_startedAt = now;
			m_presentedAtStart = presented;
			m_receivedBytes = 0;
		}
	}

	HRESULT ClientSession::QueueInput(Protocol::InputEvent input, std::int32_t x, std::int32_t y) noexcept
	{
		if (m_state.load() != HoloLinkConnectionState::Connected)
		{
			return S_FALSE;
		}

		const bool hasPoint = input.m_type == Protocol::InputType::MouseMove ||
		                      input.m_type == Protocol::InputType::MouseButton ||
		                      input.m_type == Protocol::InputType::MouseWheel;

		const bool canRelease =
		    input.m_type == Protocol::InputType::MouseButton || input.m_type == Protocol::InputType::Keyboard;

		const bool up = canRelease && input.m_action == Protocol::ButtonAction::Up;

		RECT bounds{};

		// 마우스 좌표가 필요한 입력만 영상 창 크기를 조회한다.
		if (hasPoint)
		{
			const HWND window = GetWindow();

			if (!window || !GetClientRect(window, &bounds))
			{
				bounds = {};
			}
		}

		{
			std::lock_guard<std::mutex> lock(m_controlMutex);

			const auto& stream = m_statistics.m_snapshot.m_stream;

			if (m_state.load() != HoloLinkConnectionState::Connected ||
				stream.m_epoch == Protocol::InvalidEpoch)
			{
				return S_FALSE;
			}

			input.m_epoch = stream.m_epoch;

			if (!Protocol::IsValidInputEvent(input))
			{
				return S_FALSE;
			}

			if (hasPoint && !TryMapInputPoint(bounds, stream, x, y, input))
			{
				if (!up)
				{
					return S_FALSE;
				}

				// 영상 밖에서 버튼을 놓아도 서버의 눌림 상태가 남지 않게 한다.
				input = { stream.m_epoch, Protocol::InputType::ReleaseAll };
			}

			if (!PushInputLocked(input))
			{
				return S_FALSE;
			}
		}

		m_controlChanged.notify_one();

		return up && input.m_type == Protocol::InputType::ReleaseAll ? HoloLinkReleaseAllQueued : S_OK;
	}

	bool ClientSession::PushInputLocked(Protocol::InputEvent& input) noexcept
	{
		if (m_inputCount != 0 && input.m_type == Protocol::InputType::MouseMove)
		{
			// 연속 MouseMove 병합
			auto& last = m_inputs[(m_inputHead + m_inputCount - 1) % InputCapacity];

			if (last.m_type == Protocol::InputType::MouseMove && last.m_epoch == input.m_epoch)
			{
				last = input;

				return true;
			}
		}

		if (m_inputCount == InputCapacity)
		{
			const bool canRelease =
			    input.m_type == Protocol::InputType::MouseButton || input.m_type == Protocol::InputType::Keyboard;

			const bool up = canRelease && input.m_action == Protocol::ButtonAction::Up;

			if (!up && input.m_type != Protocol::InputType::ReleaseAll)
			{
				return false;
			}

			ClearInputsLocked();
			// 호출자도 실제로 등록된 해제 범위를 확인할 수 있게 한다.
			input = { input.m_epoch, Protocol::InputType::ReleaseAll };
			m_inputs[0] = input;
			m_inputCount = 1;

			return true;
		}

		m_inputs[(m_inputHead + m_inputCount) % InputCapacity] = input;
		++m_inputCount;

		return true;
	}


	void ClientSession::ClearInputsLocked() noexcept
	{
		m_inputHead = 0;
		m_inputCount = 0;
	}

	void ClientSession::FinishConnection()
	{
		// 이전 연결 정리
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
			const HRESULT result = TrySessionAction(
				[&]
				{
					return StartConnection(run, options);
				});
			if (FAILED(result))
			{
				RequestStop({ result });
			}
			else if (IsReceiving())
			{
				WaitForControlRequests(run);
			}

			ShutdownConnection(run);
		}
		catch (const std::bad_alloc&)
		{
			RequestStop({ E_OUTOFMEMORY });
		}
		catch (...)
		{
			RequestStop({ E_FAIL });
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

		HRESULT result = InitializeSessionDevice(m_decodeDevice);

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
		m_idrWait.m_deadline = IdrWait::Clock::now() + StreamInfoTimeout;
		const auto started = m_client.Start(options, CreateCallbacks());

		return started ? S_OK : ToStartHResult(started);
	}

	StreamingClient::Callbacks ClientSession::CreateCallbacks()
	{
		// 네트워크 콜백과 현재 연결의 디코더를 연결한다.
		StreamingClient::Callbacks callbacks{};

		callbacks.m_streamInfo = [this](const Protocol::StreamInfo& info)
		{
			return OnStreamInfo(info);
		};

		callbacks.m_frame = [this](const Protocol::EncodedFrameView& frame)
		{
			return OnEncodedFrame(frame);
		};

		callbacks.m_disconnected = [this](IOCPNetwork::DisconnectInfo info)
		{
			OnDisconnected(info);
		};

		return callbacks;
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
				if (now >= m_idrWait.m_deadline)
				{
					// IDR 복구 제한 시간을 넘기는 경우 연결 종료
					// 스트리밍 정상 상태에서는 deadline 이 max 값으로 설정되어
					// 있으므로 이곳을 타지 않는다.
					const auto source = m_idrWait.m_epoch == Protocol::InvalidEpoch ? HoloLinkErrorSource::StreamInfo
																					: HoloLinkErrorSource::KeyFrame;
					lock.unlock();
					RequestStop({ HRESULT_FROM_WIN32(ERROR_TIMEOUT), source });
					break;
				}

				if (now >= m_idrWait.m_nextRequest)
				{
					// BeginIdrWait 에서 설정한 요청 시각에 도달한 경우
					// IDR 프레임 요청 패킷을 서버로 보낸다.
					const auto epoch = m_idrWait.ConsumeRequest(now);
					lock.unlock();
					if (IsReceiving() && !m_client.RequestKeyFrame(epoch))
					{
						RequestStop({ HRESULT_FROM_WIN32(ERROR_CONNECTION_ABORTED) });
					}

					continue;
				}

				if (m_inputCount != 0)
				{
					// 잠금 해제 후 UI가 같은 슬롯을 덮어쓸 수 있으므로 값으로 복사한다.
					const auto input = m_inputs[m_inputHead];

					m_inputHead = (m_inputHead + 1) % InputCapacity;
					--m_inputCount;

					lock.unlock();

					if (m_state.load() == HoloLinkConnectionState::Connected && !m_client.SendInputEvent(input))
					{
						// 버튼 상태가 어긋나면 연결 종료 경로로 서버의 보유 상태를 정리한다.
						if (input.m_type == Protocol::InputType::MouseButton ||
						    input.m_type == Protocol::InputType::Keyboard ||
						    input.m_type == Protocol::InputType::ReleaseAll)
						{
							RequestStop({ HRESULT_FROM_WIN32(ERROR_CONNECTION_ABORTED) });
						}
					}

					continue;
				}

				// 제어 스레드가 다음에 언제 깨어나야 하는지 시각 결정.
				// deadline — 복구 실패를 판단할 시각
				// nextRequest — 다음 IDR 요청을 보낼 시각
				const auto wakeAt = (std::min)(m_idrWait.m_deadline, m_idrWait.m_nextRequest);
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
			const HRESULT result = TrySessionAction(
				[&]
				{
					return RegisterOutputPool(run);
				});
			if (FAILED(result))
			{
				RequestStop({ result });
				break;
			}

			m_control.store(ControlRequest::Idle);
			m_control.notify_all();
		}
	}

	void ClientSession::BeginIdrWait(std::uint64_t epoch, bool initial) noexcept
	{
		if (m_idrWait.IsWaiting())
		{
			return;
		}
		m_idrWait.Begin(epoch, initial);
		// 제어스레드에 상태 변경을 알려 RequestKeyFrame 을 호출하도록 한다.
		m_controlChanged.notify_one();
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

	bool ClientSession::IsReceiving() const noexcept
	{
		// 첫 영상이 도착하기 전에도 패킷과 디코딩 결과를 받는다.
		const auto state = m_state.load();

		return state == HoloLinkConnectionState::Connecting || state == HoloLinkConnectionState::Connected;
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

	void ClientSession::RecordRenderError(HRESULT result) noexcept
	{
		// 최초 세션 오류와 재연결을 막는 렌더 오류를 별도로 보존한다.
		HRESULT expected = S_OK;
		if (FAILED(result) && m_renderResult.compare_exchange_strong(expected, result))
		{
			StoreFirstError(m_error, { result });
			RequestStop();
			SetEvent(m_changed);
		}
	}

	void ClientSession::RequestStop(HoloLinkErrorInfo info) noexcept
	{
		// 최초 종료 요청만 상태와 오류를 확정하고 제어 스레드를 깨운다.
		auto state = m_state.load();

		while (state == HoloLinkConnectionState::Connecting || state == HoloLinkConnectionState::Connected)
		{
			if (m_state.compare_exchange_weak(state, HoloLinkConnectionState::Disconnecting))
			{
				StoreFirstError(m_error, info);
				// 등록 중에는 제어 스레드만 요청을 완료할 수 있다. 핸들을 빌려준 콜백을 먼저 깨우지 않는다.
				static_cast<void>(PostControlRequest(ControlRequest::Stop));

				SetEvent(m_changed);

				return;
			}
		}
	}

	HRESULT ClientSession::StopForDecoderError(HoloLinkErrorSource source) noexcept
	{
		const auto error = m_decoder.GetLastErrorInfo();
		const HRESULT result = ToDecoderHResult(error);
		HoloLinkErrorInfo info{ result, source };
		info.codecCode = static_cast<std::uint32_t>(error.code);
		info.cudaResult = error.cudaResult;
		info.cudaRuntimeResult = error.cudaRuntimeResult;
		info.operation = error.operation;
		RequestStop(info);

		return result;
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

		if (!m_decoder.Initialize(m_decodeDevice.GetDevice(), config, m_decodeDevice.GetImmediateContextGate()))
		{
			return StopForDecoderError(HoloLinkErrorSource::DecoderInit);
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
			return StopForDecoderError(HoloLinkErrorSource::DecoderInit);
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
			run.m_viewerGeneration = 0;
		}

		// 디코딩 작업과 ImageView 반환 콜백이 끝난 뒤에만 남은 참조를 회수한다.
		for (auto& entry : run.m_pending)
		{
			if (entry.m_frame)
			{
				ReleaseOutputFrame(*entry.m_frame, false);
				entry = {};
			}
		}

		// CUDA 연동 자원과 디코더 콜백이 정리될 때까지 장치와 게이트를 유지한다.
		m_decoder.Destroy();
		ShutdownSessionDevice(m_decodeDevice);
	}

	void ClientSession::ReleaseOutputFrame(const D3D11NvDecoder::Frame& frame, bool retire)
	{
		if (retire)
		{
			m_decoder.RetireFrame(frame);
		}
		else
		{
			// NVDEC의 공개 반납 함수는 원본 프레임의 비상수 주소를 받는다.
			m_decoder.ReleaseFrame(const_cast<D3D11NvDecoder::Frame*>(&frame));
		}
	}

	bool ClientSession::OnStreamInfo(const Protocol::StreamInfo& info) noexcept
	{
		// 디코더가 준비된 연결에서 지원하는 스트림만 승인한다.
		if (m_state.load() != HoloLinkConnectionState::Connecting)
		{
			return false;
		}

		if (info.m_codec != Protocol::VideoCodec::H264)
		{
			RequestStop({ HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED) });

			return false;
		}

		std::lock_guard<std::mutex> lock(m_controlMutex);
		// ImageView는 연결 간에 재사용하므로 현재 누적값부터 새 구간을 시작한다.
		m_statistics = {};
		ClearInputsLocked();
		m_statistics.m_snapshot.m_stream = info;
		m_statistics.m_startedAt = std::chrono::steady_clock::now();
		m_statistics.m_presentedAtStart = m_viewer.GetPresentedFrameCount();

		BeginIdrWait(info.m_epoch, true);

		return true;
	}

	bool ClientSession::OnEncodedFrame(const Protocol::EncodedFrameView& frame) noexcept
	{
		// 네트워크 수신 버퍼가 유효한 동안 디코더 입력 큐에 패킷을 제출한다.
		if (!IsReceiving())
		{
			return false;
		}

		if (frame.m_data.empty() || frame.m_data.size() > Protocol::MaxFrameBytes)
		{
			RequestStop({ HRESULT_FROM_WIN32(ERROR_INVALID_DATA) });

			return false;
		}

		std::unique_lock<std::mutex> lock(m_controlMutex);

		// IDR 대기나 디코더 큐 포화로 버리더라도 이미 수신한 영상 본문이다.
		m_statistics.m_receivedBytes += frame.m_data.size();

		// 누락 직후 프레임 자체가 IDR이면 별도 요청 없이 그 자리에서 재동기화한다.
		if (!frame.m_isIdr)
		{
			if (frame.m_discontinuity)
			{
				// IDR 프레임도 아닌데 프레임ID 순서가 연속적이지 않은 경우
				// IDR 을 새롭게 요청한다.
				BeginIdrWait(frame.m_epoch, false);
			}

			if (m_idrWait.IsWaiting())
			{
				// IDR 설정이 완료되면 epoch 가 InvalidEpoch 가 아니므로
				// 이 조건을 빠져나가 다음 IDR 프레임 수신을 대기하도록 한다.
				return true;
			}
		}

		NvDecPacket packet{};
		packet.data = reinterpret_cast<const std::uint8_t*>(frame.m_data.data());
		packet.size = frame.m_data.size();
		packet.timestamp = frame.m_frameId;

		const auto result = m_decoder.TryEnqueuePacket(packet);
		if (result == NvDecEnqueueResult::Success)
		{
			if (frame.m_isIdr && m_idrWait.IsWaiting())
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
			BeginIdrWait(frame.m_epoch, false);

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
			StopForDecoderError(HoloLinkErrorSource::Decoder);

			return false;
		case NvDecEnqueueResult::NotRunning:
			error = HRESULT_FROM_WIN32(ERROR_INVALID_STATE);
			break;
		default:
			break;
		}

		RequestStop({ error });

		return false;
	}

	void ClientSession::OnDisconnected(IOCPNetwork::DisconnectInfo info) noexcept
	{
		// 연결 종료 원인을 기록하고 제어 스레드에 정리를 요청한다.
		const auto source = info.reason == IOCPNetwork::DisconnectReason::HeartbeatTimeout
								? HoloLinkErrorSource::Heartbeat
								: HoloLinkErrorSource::Network;
		RequestStop({ ToDisconnectHResult(info), source });
	}

	void ClientSession::OnDecodedFrame(const D3D11NvDecoder::Frame& frame, void* userData) noexcept
	{
		// 최초 프레임은 풀 등록이 끝날 때까지 콜백 안에서 원본 참조를 유지한다.
		auto& run = *static_cast<ConnectionRun*>(userData);
		auto& self = run.m_owner;

		try
		{
			if (!self.IsReceiving() || !self.PrepareOutputPool(run, frame) || !self.IsReceiving())
			{
				return;
			}

			const HRESULT result = self.SubmitDecodedFrame(run, frame);

			if (FAILED(result))
			{
				self.RequestStop({ result });
			}
		}
		catch (const std::bad_alloc&)
		{
			self.RequestStop({ E_OUTOFMEMORY });
		}
		catch (...)
		{
			self.RequestStop({ E_FAIL });
		}
	}

	void ClientSession::OnDecoderError(NvDecErrorCode errorCode, void* userData) noexcept
	{
		// 출력 부족은 일시적인 알림이며, 치명적인 오류만 종료로 전달한다.
		if (errorCode == NvDecErrorCode::None || errorCode == NvDecErrorCode::OutputUnavailable ||
			errorCode == NvDecErrorCode::OutputNotConsumed)
		{
			return;
		}

		auto& self = *static_cast<ClientSession*>(userData);
		self.StopForDecoderError(HoloLinkErrorSource::Decoder);
	}

	void ClientSession::OnFrameReturned(void* userData, const D3D11ImageView::FrameReturnInfo& info) noexcept
	{
		auto& run = *static_cast<ConnectionRun*>(userData);
		auto& self = run.m_owner;

		// 실패한 슬롯은 디코더에서 격리한다. 렌더 중단은 별도 콜백으로 처리한다.
		const bool failed = info.m_reason == D3D11ImageView::FrameReturnReason::Failed || FAILED(info.m_result);

		if (failed)
		{
			const HRESULT result = FAILED(info.m_result) ? info.m_result : E_FAIL;
			self.RequestStop({ result, HoloLinkErrorSource::SharedFrame });
		}

		if (!self.ReturnFrame(run, info.m_frame, failed))
		{
			self.RequestStop({ E_UNEXPECTED });

			return;
		}

		// 첫 복사 성공만 연결 완료로 알린다. 화면 맞춤은 ImageView가 담당한다.
		if (info.m_reason == D3D11ImageView::FrameReturnReason::Copied &&
			self.m_state.load() == HoloLinkConnectionState::Connecting)
		{
			self.MarkConnected();
		}
	}

	void ClientSession::OnRenderError(void* userData, HRESULT result) noexcept
	{
		static_cast<ClientSession*>(userData)->RecordRenderError(result);
	}

	bool ClientSession::PrepareOutputPool(ConnectionRun& run, const D3D11NvDecoder::Frame& frame)
	{
		// 같은 세대의 일반 프레임은 제어 스레드를 거치지 않는다.
		if (run.m_viewerGeneration != 0 && frame.poolGeneration == run.m_pool.generation)
		{
			// 이미 등록된 경우 generation 이 0 이 아닐 것이다.
			return true;
		}

		// 최초 1회 등록 진행.
		if (!m_decoder.GetSharedOutputPool(run.m_pool) || run.m_pool.generation == 0 ||
			run.m_pool.generation != frame.poolGeneration || run.m_pool.count != OutputSlotCount)
		{
			RequestStop({ E_UNEXPECTED });

			return false;
		}

		// 이 콜백이 반환되기 전까지 디코더가 원본 프레임과 Legacy 핸들을 유지한다.
		if (!PostControlRequest(ControlRequest::RegisterPool))
		{
			if (m_control.load() != ControlRequest::Stop)
			{
				RequestStop({ E_UNEXPECTED });
			}

			return false;
		}

		// 제어 스레드에서 등록을 마무리한 후 Idle 상태로 변경하는 것을 대기한다.
		m_control.wait(ControlRequest::RegisterPool);

		return m_control.load() == ControlRequest::Idle && run.m_viewerGeneration != 0;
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
			slots[index].m_sharedHandle = run.m_pool.handles[index];
			slots[index].m_acquireKey = 0;
			slots[index].m_releaseKey = 0;
		}

		return m_viewer.RegisterLegacyTexturePool(slots, &ClientSession::OnFrameReturned, &run, run.m_viewerGeneration);
	}

	HRESULT ClientSession::UnregisterOutputPool(ConnectionRun& run)
	{
		// 성공 시 이 세대의 반환 콜백은 모두 종료되어 있다.
		if (run.m_viewerGeneration == 0)
		{
			return S_OK;
		}

		const HRESULT result = m_viewer.UnregisterTexturePool(run.m_viewerGeneration);

		if (SUCCEEDED(result))
		{
			run.m_viewerGeneration = 0;
		}

		return result;
	}

	HRESULT ClientSession::SubmitDecodedFrame(ConnectionRun& run, const D3D11NvDecoder::Frame& frame)
	{
		// 슬롯을 재사용해도 이전 제출과 구분할 수 있도록 매번 새 순번을 발급한다.
		if (frame.slot >= OutputSlotCount || frame.sharedHandle != run.m_pool.handles[frame.slot] ||
			frame.poolGeneration != run.m_pool.generation || run.m_viewerGeneration == 0)
		{
			return E_UNEXPECTED;
		}

		D3D11ImageView::SharedFrameId id{};
		id.m_poolGeneration = run.m_viewerGeneration;
		id.m_slotIndex = frame.slot;
		id.m_sequence = ++run.m_sequence;

		if (id.m_sequence == 0)
		{
			return HRESULT_FROM_WIN32(ERROR_ARITHMETIC_OVERFLOW);
		}

		{
			std::lock_guard<std::mutex> lock(run.m_framesMutex);
			auto& entry = run.m_pending[frame.slot];

			// 디코더에 프레임 참조 유지 요청
			if (entry.m_frame != nullptr || !m_decoder.RetainFrame(frame))
			{
				return E_UNEXPECTED;
			}

			entry = { &frame, id };
		}

		// 반환 콜백이 SubmitTextureFrame보다 먼저 끝날 수 있으므로 잠금 밖에서 제출한다.
		return SubmitViewerFrame(
			[&]
			{
				return m_viewer.SubmitTextureFrame(id);
			},
			[&]
			{
				return ReturnFrame(run, id);
			});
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
			std::lock_guard<std::mutex> lock(run.m_framesMutex);
			auto& entry = run.m_pending[id.m_slotIndex];

			if (!entry.m_frame || entry.m_id.m_poolGeneration != id.m_poolGeneration ||
				entry.m_id.m_sequence != id.m_sequence)
			{
				return false;
			}

			frame = entry.m_frame;
			entry = {};
		}

		// 참조는 즉시 반납해 풀 재구성 대기를 풀고 실패한 슬롯만 재사용에서 제외한다.
		ReleaseOutputFrame(*frame, retire);

		return true;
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
			ClearInputsLocked();
		}

		// 네트워크와 렌더링 오류를 함께 확인하고 최종 연결 상태를 결정한다.
		const HRESULT connectionResult = GetErrorInfo().result;
		const HRESULT renderResult = m_renderResult.load();

		const auto state = FAILED(connectionResult) || FAILED(renderResult) ? HoloLinkConnectionState::Faulted
																			: HoloLinkConnectionState::Idle;

		m_state.store(state);

		SetEvent(m_changed);
	}
}
