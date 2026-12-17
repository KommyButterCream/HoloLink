#include "StreamProtocol.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>

#include <algorithm> // for std::min
#include <bit>       // for std::endian
#include <concepts>  // for std::unsigned_integral
#include <cstddef>   // for std::byte, std::size_t
#include <cstdint>   // for std::uint16_t, std::uint32_t, std::uint64_t
#include <cstring>   // for std::memcpy
#include <span>      // for std::span

#include <string_view> // for std::string_view

namespace HoloLink::Protocol
{
    namespace
    {
        // 전송 정수는 리틀엔디언이며 구조체 패딩은 기록하지 않는다.
        static_assert(std::endian::native == std::endian::little);

        template<std::unsigned_integral T>
        [[nodiscard]] bool WriteUnsigned(std::span<std::byte>& destination, T value) noexcept
        {
            if (destination.size() < sizeof(T))
            {
                return false;
            }

            std::memcpy(destination.data(), &value, sizeof(T));
            destination = destination.subspan(sizeof(T));

            return true;
        }

        template<std::unsigned_integral T>
        [[nodiscard]] bool ReadUnsigned(std::span<const std::byte>& source, T& value) noexcept
        {
            if (source.size() < sizeof(T))
            {
                return false;
            }

            std::memcpy(&value, source.data(), sizeof(T));
            source = source.subspan(sizeof(T));

            return true;
        }
    }

    bool IsValidFrameSize(std::uint32_t width, std::uint32_t height) noexcept
    {
        // NV12 변환을 위해 가로와 세로 모두 짝수여야 한다.
        return width > 0 && width <= MaxWidth && width % 2U == 0 &&
            height > 0 && height <= MaxHeight && height % 2U == 0;
    }

    bool IsValidStreamInfo(const StreamInfo& info) noexcept
    {
        return info.codec == VideoCodec::H264 && info.epoch != InvalidEpoch &&
            IsValidFrameSize(info.width, info.height) && info.fps > 0 && info.fps <= MaxFps;
    }

    bool WriteStreamInfo(std::span<std::byte> destination, const StreamInfo& info) noexcept
    {
        // 디코더 초기화에 필요한 스트림 설정을 기록한다.
        return destination.size() == StreamInfoBytes &&
            IsValidStreamInfo(info) &&
            WriteUnsigned(destination, Version) &&
            WriteUnsigned(destination, static_cast<std::uint16_t>(info.codec)) &&
            WriteUnsigned(destination, info.epoch) &&
            WriteUnsigned(destination, info.width) &&
            WriteUnsigned(destination, info.height) &&
            WriteUnsigned(destination, info.fps) &&
            destination.empty();
    }

    bool ReadStreamInfo(std::span<const std::byte> source, StreamInfo& info) noexcept
    {
        // 모든 필드를 확인한 뒤에만 호출자의 출력값을 교체한다.
        std::uint16_t version = 0;
        std::uint16_t codec = 0;
        StreamInfo result{};

        if (source.size() != StreamInfoBytes ||
            !ReadUnsigned(source, version) || version != Version ||
            !ReadUnsigned(source, codec) ||
            !ReadUnsigned(source, result.epoch) ||
            !ReadUnsigned(source, result.width) ||
            !ReadUnsigned(source, result.height) ||
            !ReadUnsigned(source, result.fps) ||
            !source.empty())
        {
            return false;
        }

        result.codec = static_cast<VideoCodec>(codec);

        if (!IsValidStreamInfo(result))
        {
            return false;
        }

        info = result;

        return true;
    }

    bool IsValidDeviceName(std::string_view name) noexcept
    {
        // 이름 조회 실패는 길이 0으로 표시한다.
        if (name.empty())
        {
            return true;
        }

        if (name.size() > MaxDeviceNameBytes)
        {
            return false;
        }

        wchar_t text[MaxDeviceNameBytes]{};
        const int length = ::MultiByteToWideChar(
            CP_UTF8, MB_ERR_INVALID_CHARS, name.data(), static_cast<int>(name.size()),
            text, static_cast<int>(MaxDeviceNameBytes));

        // 한 줄 표시를 깨뜨리는 제어 문자와 방향 전환 문자를 거부한다.
        for (int i = 0; i < length; ++i)
        {
            const auto ch = text[i];
            if (ch < 0x20 || (ch >= 0x7F && ch <= 0x9F) ||
                (ch >= 0x2028 && ch <= 0x202E) || (ch >= 0x2066 && ch <= 0x2069))
            {
                return false;
            }
        }

        return length > 0;
    }

    bool WriteStreamReady(
        std::span<std::byte> destination,
        std::uint64_t epoch, 
        std::string_view deviceName) noexcept
    {
        // 길이는 종단 문자를 제외한 UTF-8 바이트 수다.
        if (epoch == InvalidEpoch || !IsValidDeviceName(deviceName) ||
            destination.size() != StreamReadyHeaderBytes + deviceName.size() ||
            !WriteUnsigned(destination, epoch) ||
            !WriteUnsigned(destination, static_cast<std::uint16_t>(deviceName.size())))
        {
            return false;
        }

        if (!deviceName.empty())
        {
            std::memcpy(destination.data(), deviceName.data(), deviceName.size());
        }

        return true;
    }

    bool ReadStreamReady(
        std::span<const std::byte> source,
        std::uint64_t& epoch,
        std::string_view& deviceName) noexcept
    {
        // 전체 패킷이 유효할 때만 호출자의 출력값을 변경한다.
        std::uint64_t result = InvalidEpoch;
        std::uint16_t length = 0;

        if (!ReadUnsigned(source, result) || result == InvalidEpoch ||
            !ReadUnsigned(source, length) || source.size() != length)
        {
            return false;
        }

        const std::string_view name(reinterpret_cast<const char*>(source.data()), length);
        if (!IsValidDeviceName(name))
        {
            return false;
        }

        epoch = result;
        deviceName = name;

        return true;
    }

    bool WriteStreamEpoch(std::span<std::byte> destination, std::uint64_t epoch) noexcept
    {
        // 제어 패킷이 대상으로 하는 스트림 세대를 기록한다.
        return destination.size() == StreamEpochBytes &&
            epoch != InvalidEpoch &&
            WriteUnsigned(destination, epoch) &&
            destination.empty();
    }

    bool ReadStreamEpoch(std::span<const std::byte> source, std::uint64_t& epoch) noexcept
    {
        // 현재 스트림과의 일치 여부는 서버가 확인한다.
        std::uint64_t result = InvalidEpoch;

        if (source.size() != StreamEpochBytes ||
            !ReadUnsigned(source, result) ||
            result == InvalidEpoch ||
            !source.empty())
        {
            return false;
        }

        epoch = result;

        return true;
    }

    bool TryGetFrameChunkLayout(
        std::size_t frameBytes,
        std::uint32_t chunkIndex,
        FrameChunkLayout& layout) noexcept
    {
        // 송신과 수신에서 동일한 분할 규칙으로 위치와 길이를 계산한다.
        if (frameBytes == 0 || frameBytes > MaxFrameBytes)
        {
            return false;
        }

        const std::size_t count = (frameBytes - 1) / FrameChunkDataBytes + 1;

        if (chunkIndex >= count)
        {
            return false;
        }

        const std::size_t offset = static_cast<std::size_t>(chunkIndex) * FrameChunkDataBytes;
        layout.chunkCount = static_cast<std::uint32_t>(count);
        layout.dataOffset = offset;
        layout.dataBytes = std::min(FrameChunkDataBytes, frameBytes - offset);

        return true;
    }

    bool WriteFrameChunk(
        std::span<std::byte> destination,
        const EncodedFrameView& frame,
        std::uint32_t chunkIndex) noexcept
    {
        // 송신 패킷에 헤더와 해당 청크의 압축 데이터를 직접 기록한다.
        FrameChunkLayout layout{};

        if (frame.epoch == InvalidEpoch || frame.frameId == InvalidFrameId ||
            !TryGetFrameChunkLayout(frame.data.size(), chunkIndex, layout) ||
            destination.size() != FrameChunkHeaderBytes + layout.dataBytes)
        {
            return false;
        }

        const auto frameBytes = static_cast<std::uint32_t>(frame.data.size());
        const std::uint32_t flags = frame.isIdr ? FrameIdrFlag : 0U;

        if (!WriteUnsigned(destination, frame.epoch) ||
            !WriteUnsigned(destination, frame.frameId) ||
            !WriteUnsigned(destination, frameBytes) ||
            !WriteUnsigned(destination, chunkIndex) ||
            !WriteUnsigned(destination, layout.chunkCount) ||
            !WriteUnsigned(destination, flags) ||
            destination.size() != layout.dataBytes)
        {
            return false;
        }

        const auto data = frame.data.subspan(layout.dataOffset, layout.dataBytes);
        std::memcpy(destination.data(), data.data(), data.size());

        return true;
    }

    bool ReadFrameChunk(std::span<const std::byte> source, FrameChunkView& chunk) noexcept
    {
        // 헤더의 청크 수와 실제 본문 길이가 분할 규칙과 일치해야 한다.
        FrameChunkView result{};
        std::uint32_t flags = 0;

        if (source.size() <= FrameChunkHeaderBytes || source.size() > MaxPayloadBytes ||
            !ReadUnsigned(source, result.epoch) ||
            !ReadUnsigned(source, result.frameId) ||
            !ReadUnsigned(source, result.frameBytes) ||
            !ReadUnsigned(source, result.chunkIndex) ||
            !ReadUnsigned(source, result.chunkCount) ||
            !ReadUnsigned(source, flags))
        {
            return false;
        }

        FrameChunkLayout layout{};

        if (result.epoch == InvalidEpoch || result.frameId == InvalidFrameId ||
            (flags & ~FrameIdrFlag) != 0 ||
            !TryGetFrameChunkLayout(result.frameBytes, result.chunkIndex, layout) ||
            result.chunkCount != layout.chunkCount ||
            source.size() != layout.dataBytes)
        {
            return false;
        }

        result.isIdr = (flags & FrameIdrFlag) != 0;
        result.data = source;
        chunk = result;

        return true;
    }
}
