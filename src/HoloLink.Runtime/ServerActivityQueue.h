#pragma once

#include "HoloLinkRuntimeApi.h"

#include <algorithm> // for std::min
#include <array>     // for std::array
#include <cstddef>   // for std::size_t
#include <cstdint>   // for std::uint32_t
#include <mutex>     // for std::mutex, std::lock_guard
#include <span>      // for std::span
#include <utility>   // for std::exchange

namespace HoloLink
{
    // 공유 작업이 먼저 끝나더라도 UI가 종료 직전의 기록까지 가져갈 수 있게 세션이 소유한다.
    class ServerActivityQueue final
    {
    public:
        explicit ServerActivityQueue(HANDLE changed) noexcept : m_changed(changed) {}

        void Push(const HoloLinkServerActivity& item) noexcept
        {
            {
                std::lock_guard<std::mutex> lock(m_mutex);
                if (m_count == m_items.size())
                {
                    m_head = (m_head + 1) % m_items.size();
                    --m_count;
                    ++m_dropped;
                }

                m_items[(m_head + m_count) % m_items.size()] = item;
                ++m_count;
            }
            SetEvent(m_changed);
        }

        std::uint32_t Drain(std::span<HoloLinkServerActivity> output, std::uint32_t& dropped)
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            const auto count = std::min(output.size(), m_count);
            for (std::size_t i = 0; i < count; ++i)
            {
                output[i] = m_items[m_head];
                m_head = (m_head + 1) % m_items.size();
            }

            m_count -= count;
            dropped = std::exchange(m_dropped, 0U);
            if (m_count != 0)
            {
                // 작은 버퍼로 일부만 읽은 경우에도 남은 기록을 다시 알린다.
                SetEvent(m_changed);
            }
            return static_cast<std::uint32_t>(count);
        }

    private:
        const HANDLE m_changed;
        std::mutex m_mutex;
        std::array<HoloLinkServerActivity, 64> m_items{};
        std::size_t m_head = 0;
        std::size_t m_count = 0;
        std::uint32_t m_dropped = 0;
    };
}
