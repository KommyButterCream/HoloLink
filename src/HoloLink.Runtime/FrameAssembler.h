#pragma once

#include "StreamProtocol.h"

#include <cstddef>  // for std::byte
#include <cstdint>  // for std::uint32_t, std::uint64_t
#include <vector>   // for std::vector

namespace HoloLink
{
    enum class FrameAssemblyResult
    {
        Pending,
        Complete,
        Invalid
    };

    class FrameAssembler final
    {
    public:
        // =====================================================================
        // 생성 / 소멸
        // =====================================================================

        FrameAssembler() = default;
        ~FrameAssembler() = default;

        FrameAssembler(const FrameAssembler&) = delete;
        FrameAssembler& operator=(const FrameAssembler&) = delete;

        FrameAssembler(FrameAssembler&&) = delete;
        FrameAssembler& operator=(FrameAssembler&&) = delete;

        // =====================================================================
        // 스트림 설정 및 초기화
        // =====================================================================

        [[nodiscard]] bool Configure(std::uint64_t epoch) noexcept;

        void Reset() noexcept;

        // =====================================================================
        // 프레임 조립
        // =====================================================================

        // 완성 프레임은 다음 Push, Configure, Reset 호출 전까지만 유효하다.
        [[nodiscard]] FrameAssemblyResult Push(const Protocol::FrameChunkView& chunk, Protocol::EncodedFrameView& frame);

    private:
        // =====================================================================
        // 청크 처리
        // =====================================================================

        [[nodiscard]] bool BeginFrame(const Protocol::FrameChunkView& chunk);

        [[nodiscard]] bool AppendChunk(const Protocol::FrameChunkView& chunk) noexcept;

        void ResetPendingFrame() noexcept;

    private:
        // =====================================================================
        // 스트림 상태
        // =====================================================================

        std::uint64_t m_epoch = Protocol::InvalidEpoch;
        std::uint64_t m_lastCompletedFrameId = Protocol::InvalidFrameId;

        // =====================================================================
        // 조립 중인 프레임
        // =====================================================================

        std::uint64_t m_frameId = Protocol::InvalidFrameId;
        std::uint32_t m_frameBytes = 0;
        std::uint32_t m_chunkCount = 0;
        std::uint32_t m_nextChunkIndex = 0;

        bool m_isIdr = false;

        // 프레임이 완성된 후에도 할당된 저장소를 재사용한다.
        std::vector<std::byte> m_buffer;
    };
}