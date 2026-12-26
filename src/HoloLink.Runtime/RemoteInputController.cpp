#include "RemoteInputController.h"

#include "StreamingServer.h"
#include "Win32Input.h"

#include <Windows.h> // for POINT

#include <cstddef> // for std::size_t
#include <mutex> // for std::lock_guard, std::mutex

namespace HoloLink
{
	bool RemoteInputController::Enqueue(IOCPNetwork::ConnectionId id, const Protocol::InputEvent& input)
	{
		if (!id.IsValid() || id.index >= MaxClients || !Protocol::IsValidInputEvent(input))
		{
			return false;
		}

		std::lock_guard<std::mutex> lock(m_mutex);

		if (m_count != 0)
		{
			const auto lastIndex = (m_head + m_count - 1) % Capacity;
			auto& last = m_queue[lastIndex];

			// 다른 연결의 입력 순서를 유지하면서 연속된 마우스 이동만 병합한다.
			if (last.m_id == id && last.m_event.m_epoch == input.m_epoch &&
				last.m_event.m_type == Protocol::InputType::MouseMove &&
				input.m_type == Protocol::InputType::MouseMove)
			{
				last.m_event = input;

				return true;
			}
		}

		if (m_count == Capacity)
		{
			// 큐가 꽉 찬 경우 큐 정리를 요청한다.
			// 해당 요청 ID 의 모든 입력 내역을 모두 Clear 시켜버린다.

			const bool canRelease =
			    input.m_type == Protocol::InputType::MouseButton || input.m_type == Protocol::InputType::Keyboard;

			const bool up = canRelease && input.m_action == Protocol::ButtonAction::Up;

			if (!up && input.m_type != Protocol::InputType::ReleaseAll)
			{
				return false;
			}

			ScheduleResetLocked(id, input);

			return true;
		}

		const auto tail = (m_head + m_count) % Capacity;
		m_queue[tail] = PendingInput{ id, input };
		++m_count;

		return true;
	}

	bool RemoteInputController::TryDequeue(PendingInput& input)
	{
		std::lock_guard<std::mutex> lock(m_mutex);

		// Reset 처리부터 우선 처리.
		for (auto& reset : m_resets)
		{
			if (reset.m_id.IsValid())
			{
				input = reset;
				reset = {};

				return true;
			}
		}

		if (m_count == 0)
		{
			return false;
		}

		input = m_queue[m_head];

		m_head = (m_head + 1) % Capacity;
		--m_count;

		return true;
	}

	void RemoteInputController::Apply(const PendingInput& pending, const HoloLinkDisplayInfo& display) noexcept
	{
		// 입력 이벤트 하나를 현재 서버 상태에 반영
		// 여러 클라이언트의 마우스 버튼 요청을 통합해서 처리

		const auto id = pending.m_id;
		const auto& input = pending.m_event;

		if (!id.IsValid() || id.index >= MaxClients || !Protocol::IsValidInputEvent(input))
		{
			return;
		}

		if (input.m_type == Protocol::InputType::ReleaseAll)
		{
			ReleaseAll(id);

			return;
		}

		if (input.m_type == Protocol::InputType::Keyboard)
		{
			ApplyKeyboard(pending);

			return;
		}

		POINT point{};
		const bool mapped = Win32Input::TryMapDesktopPoint(display, input.m_x, input.m_y, point);

		if (input.m_type == Protocol::InputType::MouseMove)
		{
			if (mapped)
			{
				static_cast<void>(Win32Input::MoveMouse(point));
			}

			return;
		}

		if (input.m_type == Protocol::InputType::MouseWheel)
		{
			if (mapped)
			{
				static_cast<void>(Win32Input::SendMouseAt(point, input));
			}

			return;
		}

		if (input.m_type == Protocol::InputType::MouseButton)
		{
			ApplyMouseButton(pending, point, mapped);
		}
	}

	void RemoteInputController::ReleaseDisconnected(StreamingServer& server)
	{
		// 현재 버튼 또는 키를 누르고 있는 사용자 중에서 연결이 종료된 사용자가 있는지 확인한다.
		for (auto& state : m_states)
		{
			if (!state.m_injected)
			{
				continue;
			}

			for (auto& owner : state.m_owners)
			{
				if (owner.IsValid() && !server.IsClientStreaming(owner))
				{
					// 비워준다.
					owner = {};
				}
			}
		}

		static_cast<void>(RetryReleases());
	}

	bool RemoteInputController::RetryReleases() noexcept
	{
		bool released = true;

		for (std::size_t index = 0; index < InputCount; ++index)
		{
			if (!ReleaseUnused(index))
			{
				released = false;
			}
		}

		return released;
	}

	bool RemoteInputController::Shutdown() noexcept
	{
		for (auto& state : m_states)
		{
			state.m_owners = {};
		}

		return RetryReleases();
	}

	void RemoteInputController::ApplyMouseButton(const PendingInput& pending, POINT point, bool mapped) noexcept
	{
		const auto id = pending.m_id;
		const auto& input = pending.m_event;
		const auto index = static_cast<std::size_t>(input.m_button) - 1;
		auto& state = m_states[index];
		auto& owner = state.m_owners[id.index];

		if (input.m_action == Protocol::ButtonAction::Down)
		{
			if (!mapped || owner == id)
			{
				return;
			}

			// 이전 Up이 실패했다면 새 소유자를 등록하기 전에 먼저 정리한다.
			if (!ReleaseUnused(index))
			{
				return;
			}

			if (!state.m_injected)
			{
				// 최초 Down인지 확인 후 처리
				if (!Win32Input::SendMouseAt(point, input))
				{
					return;
				}

				state.m_injected = true;
			}

			// 해당 클라이언트의 버튼 누름 기록
			owner = id;
		}
		else if (input.m_action == Protocol::ButtonAction::Up)
		{
			if (owner != id)
			{
				return;
			}

			// 해당 클라이언트의 버튼 누름 기록 제거
			owner = {};

			if (HasOwner(state))
			{
				// 다른 클라이언트가 이미 누르고 있는지 확인
				return;
			}

			// 다른 클라이언트가 누르고 있지 않다면 마지막에 Up 처리
			// 마지막 Up에서 좌표 변환이나 일괄 입력이 실패하면 현재 위치에서 해제한다.
			if (mapped && Win32Input::SendMouseAt(point, input))
			{
				state.m_injected = false;
			}
			else
			{
				static_cast<void>(ReleaseUnused(index));
			}
		}
	}

	void RemoteInputController::ApplyKeyboard(const PendingInput& pending) noexcept
	{
		const auto id = pending.m_id;
		const auto& input = pending.m_event;
		const auto index = GetKeyIndex(input);

		auto& state = m_states[index];
		auto& owner = state.m_owners[id.index];

		const bool repeat = (input.m_keyFlags & Protocol::KeyboardFlagRepeat) != 0;

		if (input.m_action == Protocol::ButtonAction::Down)
		{
			if (repeat)
			{
				// 해당 키를 소유한 클라이언트의 반복 입력만 허용한다.
				if (owner == id && state.m_injected)
				{
					static_cast<void>(Win32Input::SendKeyboard(input));
				}

				return;
			}

			if (owner == id)
			{
				return;
			}

			// 이전 Up 전달이 실패했다면 새 소유자를 등록하기 전에 정리한다.
			if (!ReleaseUnused(index))
			{
				return;
			}

			if (!state.m_injected)
			{
				if (!Win32Input::SendKeyboard(input))
				{
					return;
				}

				state.m_injected = true;

				// 마지막 소유자가 사라질 때 사용할 Up 이벤트를 보관한다.
				state.m_keyUp = input;
				state.m_keyUp.m_action = Protocol::ButtonAction::Up;
				state.m_keyUp.m_keyFlags &= Protocol::KeyboardFlagExtended;
			}

			owner = id;
		}
		else if (input.m_action == Protocol::ButtonAction::Up)
		{
			if (owner != id)
			{
				return;
			}

			owner = {};

			// 마지막 소유자가 해제된 경우에만 Windows에 Up을 전달한다.
			static_cast<void>(ReleaseUnused(index));
		}
	}

	std::size_t RemoteInputController::GetKeyIndex(const Protocol::InputEvent& input) noexcept
	{
		const bool extended = (input.m_keyFlags & Protocol::KeyboardFlagExtended) != 0;
		const std::size_t offset = extended ? ScanCodeCount : 0;

		return ButtonCount + offset + input.m_scanCode;
	}

	void RemoteInputController::ScheduleResetLocked(IOCPNetwork::ConnectionId id, const Protocol::InputEvent& input)
	{
		// 해당 연결의 대기 입력만 제거하고 나머지는 기존 순서를 유지한다.
		std::size_t kept = 0;

		// id 입력은 모두 제거하고 큐의 앞으로 정렬한다.
		for (std::size_t offset = 0; offset < m_count; ++offset)
		{
			const auto& item = m_queue[(m_head + offset) % Capacity];

			if (item.m_id != id)
			{
				m_queue[(m_head + kept) % Capacity] = item;
				++kept;
			}
		}

		m_count = kept;

		// Reset 에 상태를 저장해서 Dequeue 에서 처리하도록 한다.
		auto& reset = m_resets[id.index];

		if (!reset.m_id.IsValid() || reset.m_id.generation <= id.generation)
		{
			reset = PendingInput{ id, { input.m_epoch, Protocol::InputType::ReleaseAll } };
		}
	}

	void RemoteInputController::ReleaseAll(IOCPNetwork::ConnectionId id) noexcept
	{
		for (std::size_t index = 0; index < InputCount; ++index)
		{
			auto& owner = m_states[index].m_owners[id.index];

			if (owner == id)
			{
				owner = {};
				static_cast<void>(ReleaseUnused(index));
			}
		}
	}

	bool RemoteInputController::HasOwner(const InputState& state) noexcept
	{
		for (const auto& owner : state.m_owners)
		{
			if (owner.IsValid())
			{
				return true;
			}
		}

		return false;
	}

	bool RemoteInputController::ReleaseUnused(std::size_t index) noexcept
	{
		auto& state = m_states[index];

		if (!state.m_injected || HasOwner(state))
		{
			return true;
		}

		if (index < ButtonCount)
		{
			const auto button = static_cast<Protocol::MouseButton>(index + 1);

			if (!Win32Input::ReleaseMouseButton(button))
			{
				return false;
			}
		}
		else
		{
			if (!Win32Input::SendKeyboard(state.m_keyUp))
			{
				return false;
			}
		}

		state.m_injected = false;
		state.m_keyUp = {};

		return true;
	}
}
