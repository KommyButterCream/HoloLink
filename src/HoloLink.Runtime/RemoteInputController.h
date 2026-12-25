#pragma once

#include "HoloLinkRuntimeApi.h"
#include "StreamProtocol.h"

#include "IOCPNetwork/IOCPNetwork/ConnectionId.h"

#include <Windows.h> // for POINT

#include <array> // for std::array
#include <cstddef> // for std::size_t
#include <mutex> // for std::mutex

namespace HoloLink
{
	class StreamingServer;

	class RemoteInputController final
	{
	public:
		// 송신자(클라이언트) id 와 input 을 묶어서 Queue 에 관리
		struct PendingInput
		{
			IOCPNetwork::ConnectionId m_id{};
			Protocol::InputEvent m_event{};
		};

		static constexpr std::size_t Capacity = 256;
		static constexpr std::size_t MaxClients = 8;

		[[nodiscard]] bool Enqueue(IOCPNetwork::ConnectionId id, const Protocol::InputEvent& input);
		[[nodiscard]] bool TryDequeue(PendingInput& input);

		// 아래 메서드는 서버 제어 스레드에서만 호출한다.
		void Apply(const PendingInput& pending, const HoloLinkDisplayInfo& display) noexcept;
		void ReleaseDisconnected(StreamingServer& server);
		[[nodiscard]] bool RetryReleases() noexcept;
		[[nodiscard]] bool Shutdown() noexcept;

	private:
		static constexpr std::size_t ButtonCount = static_cast<std::size_t>(Protocol::MouseButton::X2);

		struct ButtonState
		{
			std::array<IOCPNetwork::ConnectionId, MaxClients> m_owners{};	// 현재 해당 버튼을 누르고 있는 접속자들의 목록
			bool m_injected = false;										// HoloLink가 Windows에 해당 버튼의 Down 이벤트를
																			// 정상적으로 전달한 뒤 아직 Up 이벤트를 성공적으로 전달하지 못한 상태
		};

		void ApplyMouseButton(const PendingInput& pending, POINT point, bool mapped) noexcept;
		void ScheduleResetLocked(IOCPNetwork::ConnectionId id, const Protocol::InputEvent& input);
		void ReleaseAll(IOCPNetwork::ConnectionId id) noexcept;
		static bool HasOwner(const ButtonState& state) noexcept;
		[[nodiscard]] bool ReleaseUnused(std::size_t index) noexcept;

	private:
		std::mutex m_mutex;
		std::array<PendingInput, Capacity> m_queue{};		// 일반 입력 대기열
		std::size_t m_head = 0;								// 가장 오래된 데이터(다음에 꺼낼 위치)
		std::size_t m_count = 0;							// m_head 위치 부터 현재 큐에 쌓여 있는 개수
		std::array<PendingInput, MaxClients> m_resets{};	// 큐 포화 시 긴급 해제 요청
		std::array<ButtonState, ButtonCount> m_buttons{};	// 현재 마우스 버튼 상태
	};
}
