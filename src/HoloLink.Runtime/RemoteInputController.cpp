#include "RemoteInputController.h"

#include <mutex> // for std::lock_guard, std::mutex

namespace HoloLink
{
	bool RemoteInputController::Enqueue(IOCPNetwork::ConnectionId id, const Protocol::InputEvent& input)
	{
		std::lock_guard<std::mutex> lock(m_mutex);

		if (m_count != 0)
		{
			const auto lastIndex = (m_head + m_count - 1) % Capacity;
			auto& last = m_queue[lastIndex];

			// 다른 연결의 입력 순서를 유지하면서 연속된 마우스 이동만 병합한다.
			if (last.m_id == id && last.m_event.m_epoch == input.m_epoch &&
				last.m_event.m_type == Protocol::InputType::MouseMove && input.m_type == Protocol::InputType::MouseMove)
			{
				last.m_event = input;

				return true;
			}
		}

		if (m_count == Capacity)
		{
			return false;
		}

		const auto tail = (m_head + m_count) % Capacity;
		m_queue[tail] = PendingInput{ id, input };
		++m_count;

		return true;
	}

	bool RemoteInputController::TryDequeue(PendingInput& input)
	{
		std::lock_guard<std::mutex> lock(m_mutex);

		if (m_count == 0)
		{
			return false;
		}

		input = m_queue[m_head];

		m_head = (m_head + 1) % Capacity;
		--m_count;

		return true;
	}
}
