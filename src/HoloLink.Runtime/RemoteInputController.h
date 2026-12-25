#pragma once

#include "StreamProtocol.h"

#include "IOCPNetwork/IOCPNetwork/ConnectionId.h"

#include <array> // for std::array
#include <cstddef> // for std::size_t
#include <mutex> // for std::mutex

namespace HoloLink
{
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

		[[nodiscard]] bool Enqueue(IOCPNetwork::ConnectionId id, const Protocol::InputEvent& input);
		[[nodiscard]] bool TryDequeue(PendingInput& input);

	private:
		std::mutex m_mutex;
		std::array<PendingInput, Capacity> m_queue{};
		std::size_t m_head = 0;  // 가장 오래된 데이터(다음에 꺼낼 위치)
		std::size_t m_count = 0; // m_head 위치 부터 현재 큐에 쌓여 있는 개수
	};
}
