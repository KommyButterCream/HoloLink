#include "FrameAssembler.h"

#include <cstdint> // for std::uint64_t
#include <cstring> // for std::memcpy
#include <span>    // for std::span

namespace HoloLink
{
    bool FrameAssembler::Configure(std::uint64_t epoch) noexcept
    {
        // 새로운 스트림의 프레임을 수신할 수 있도록 조립 상태를 초기화한다.
        if (epoch == Protocol::InvalidEpoch)
        {
            return false;
        }

        Reset();

        m_epoch = epoch;

        return true;
    }

    void FrameAssembler::Reset() noexcept
    {
        // 스트림 설정과 조립 상태를 해제하고 버퍼는 재사용한다.
        m_epoch = Protocol::InvalidEpoch;
        m_lastCompletedFrameId = Protocol::InvalidFrameId;

        ResetPendingFrame();
    }

    FrameAssemblyResult FrameAssembler::Push(const Protocol::FrameChunkView& chunk, Protocol::EncodedFrameView& frame)
    {
        // 청크를 순서대로 조립하고 완성된 프레임의 참조를 반환한다.
        frame = {};

        if (m_epoch == Protocol::InvalidEpoch || chunk.epoch != m_epoch)
        {
            ResetPendingFrame();

            return FrameAssemblyResult::Invalid;
        }

        if (m_frameId == Protocol::InvalidFrameId && !BeginFrame(chunk))
        {
            return FrameAssemblyResult::Invalid;
        }

        if (!AppendChunk(chunk))
        {
            ResetPendingFrame();

            return FrameAssemblyResult::Invalid;
        }

        if (m_nextChunkIndex < m_chunkCount)
        {
            return FrameAssemblyResult::Pending;
        }

        frame.epoch = m_epoch;
        frame.frameId = m_frameId;
        frame.isIdr = m_isIdr;
        frame.data = std::span{ m_buffer }.first(m_frameBytes);

        // 최초 접속은 임의 순번부터 시작한다. 역순과 중복은 BeginFrame에서 거부한다.
        // 중복되거나 순차적이지 않은 FrameID가 수신된 경우 플래그 활성화
        frame.discontinuity = 
            m_lastCompletedFrameId != Protocol::InvalidFrameId &&
            m_frameId - m_lastCompletedFrameId != 1;

        m_lastCompletedFrameId = m_frameId;

        ResetPendingFrame();

        return FrameAssemblyResult::Complete;
    }

    bool FrameAssembler::BeginFrame(const Protocol::FrameChunkView& chunk)
    {
        // 새로운 프레임의 첫 청크를 검사하고 조립에 필요한 저장소를 확보한다.
        if (chunk.chunkIndex != 0 ||
            chunk.frameId <= m_lastCompletedFrameId ||
            chunk.frameBytes == 0 ||
            chunk.frameBytes > Protocol::MaxFrameBytes)
        {
            return false;
        }

        if (m_buffer.size() < chunk.frameBytes)
        {
            m_buffer.resize(chunk.frameBytes);
        }

        m_frameId = chunk.frameId;
        m_frameBytes = chunk.frameBytes;
        m_chunkCount = chunk.chunkCount;
        m_nextChunkIndex = 0;

        m_isIdr = chunk.isIdr;

        return true;
    }

    bool FrameAssembler::AppendChunk(const Protocol::FrameChunkView& chunk) noexcept
    {
        // 동일한 프레임의 다음 청크인지 검사하고 지정된 위치에 복사한다.
        if (chunk.frameId != m_frameId ||
            chunk.frameBytes != m_frameBytes ||
            chunk.chunkCount != m_chunkCount ||
            chunk.chunkIndex != m_nextChunkIndex ||
            chunk.isIdr != m_isIdr)
        {
            return false;
        }

        Protocol::FrameChunkLayout layout{};

        if (!Protocol::TryGetFrameChunkLayout(m_frameBytes, m_nextChunkIndex, layout))
        {
            return false;
        }

        if (layout.chunkCount != m_chunkCount || layout.dataBytes != chunk.data.size())
        {
            return false;
        }

        std::memcpy(m_buffer.data() + layout.dataOffset, chunk.data.data(), layout.dataBytes);

        ++m_nextChunkIndex;

        return true;
    }

    void FrameAssembler::ResetPendingFrame() noexcept
    {
        // 현재 조립 중인 프레임의 정보만 초기화한다.
        m_frameId = Protocol::InvalidFrameId;
        m_frameBytes = 0;
        m_chunkCount = 0;
        m_nextChunkIndex = 0;

        m_isIdr = false;
    }
}
