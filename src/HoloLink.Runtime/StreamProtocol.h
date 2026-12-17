#pragma once

#include "IOCPNetwork/IOCPNetwork/PacketTypes.h"

#include <cstddef> // for std::byte, std::size_t
#include <cstdint> // for std::uint16_t, std::uint32_t, std::uint64_t
#include <span>    // for std::span

#include <string_view> // for std::string_view

namespace HoloLink::Protocol
{
    // =====================================================================
    // 프로토콜 버전 / 패킷 식별자
    // =====================================================================

    // v4부터 StreamReady에 UTF-8 기기 이름을 포함한다.
    inline constexpr std::uint16_t Version = 4;
    inline constexpr IOCPNetwork::PacketId StreamInfoId = 1000;
    inline constexpr IOCPNetwork::PacketId StreamReadyId = 1001;
    inline constexpr IOCPNetwork::PacketId FrameChunkId = 1002;
    inline constexpr IOCPNetwork::PacketId RequestKeyFrameId = 1003;

    enum class VideoCodec : std::uint16_t
    {
        H264 = 1
    };

    inline constexpr std::uint64_t InvalidEpoch = 0;
    inline constexpr std::uint64_t InvalidFrameId = 0;

    inline constexpr std::uint32_t FrameIdrFlag = 1U;

    // =====================================================================
    // 영상 및 패킷 크기 제한
    // =====================================================================

    inline constexpr std::uint32_t MaxWidth = 8192;
    inline constexpr std::uint32_t MaxHeight = 8192;
    inline constexpr std::uint32_t MaxFps = 240;
    inline constexpr std::size_t MaxFrameBytes = 16 * 1024 * 1024;

    // 본문 크기에는 IOCPNetwork의 공통 헤더를 포함하지 않는다.
    inline constexpr std::size_t StreamInfoBytes = 24;
    inline constexpr std::size_t StreamEpochBytes = 8;
    inline constexpr std::size_t MaxDeviceNameBytes = 64;
    inline constexpr std::size_t StreamReadyHeaderBytes = StreamEpochBytes + sizeof(std::uint16_t);
    inline constexpr std::size_t MaxStreamReadyBytes = StreamReadyHeaderBytes + MaxDeviceNameBytes;
    inline constexpr std::size_t FrameChunkHeaderBytes = 32;
    inline constexpr std::size_t MaxWirePacketBytes = 32 * 1024;
    inline constexpr std::size_t MaxPayloadBytes = MaxWirePacketBytes - IOCPNetwork::PacketHeaderSize;
    inline constexpr std::size_t FrameChunkDataBytes = MaxPayloadBytes - FrameChunkHeaderBytes;

    static_assert(IOCPNetwork::IsServicePacketId(StreamInfoId));
    static_assert(IOCPNetwork::IsServicePacketId(StreamReadyId));
    static_assert(IOCPNetwork::IsServicePacketId(RequestKeyFrameId));
    static_assert(IOCPNetwork::IsServicePacketId(FrameChunkId));
    static_assert(MaxWirePacketBytes <= IOCPNetwork::MaxPacketSize);
    static_assert(MaxWirePacketBytes > IOCPNetwork::PacketHeaderSize);
    static_assert(MaxPayloadBytes > FrameChunkHeaderBytes);
    static_assert(StreamInfoBytes <= MaxPayloadBytes);
    static_assert(MaxStreamReadyBytes <= MaxPayloadBytes);

    // =====================================================================
    // 스트림 정보 / 송신 프레임
    // =====================================================================

    struct StreamInfo
    {
        VideoCodec codec = VideoCodec::H264;
        std::uint64_t epoch = InvalidEpoch; // 공유를 시작할 때마다 새로 발급하며 0은 무효다.
        std::uint32_t width = 0;
        std::uint32_t height = 0;
        std::uint32_t fps = 0;
    };

    struct EncodedFrameView
    {
        std::uint64_t epoch = InvalidEpoch;
        std::uint64_t frameId = InvalidFrameId;
        bool isIdr = false;

        // 인코더 출력 콜백이 끝나기 전에 송신 패킷에 복사한다.
        std::span<const std::byte> data;

        // 수신 측에서만 계산한다. 송신 헤더에 포함하지 않는다.
        bool discontinuity = false;
    };

    // =====================================================================
    // 청크 배치 / 수신 데이터
    // =====================================================================

    struct FrameChunkLayout
    {
        std::uint32_t chunkCount = 0;
        std::size_t dataOffset = 0;
        std::size_t dataBytes = 0;
    };

    struct FrameChunkView
    {
        std::uint64_t epoch = InvalidEpoch;
        std::uint64_t frameId = InvalidFrameId;
        std::uint32_t frameBytes = 0;
        std::uint32_t chunkIndex = 0;
        std::uint32_t chunkCount = 0;
        bool isIdr = false;

        // 수신 패킷의 저장소가 유효한 동안에만 접근한다.
        std::span<const std::byte> data;
    };

    // =====================================================================
    // 스트림 설정 / 준비 완료
    // =====================================================================

    [[nodiscard]] bool IsValidFrameSize(std::uint32_t width, std::uint32_t height) noexcept;
    [[nodiscard]] bool IsValidStreamInfo(const StreamInfo& info) noexcept;

    [[nodiscard]] bool WriteStreamInfo(std::span<std::byte> destination, const StreamInfo& info) noexcept;

    [[nodiscard]] bool ReadStreamInfo(std::span<const std::byte> source, StreamInfo& info) noexcept;

    [[nodiscard]] bool IsValidDeviceName(std::string_view name) noexcept;

    [[nodiscard]] bool WriteStreamReady(
        std::span<std::byte> destination, std::uint64_t epoch, std::string_view deviceName) noexcept;

    // 반환된 이름은 수신 패킷의 메모리를 참조한다.
    [[nodiscard]] bool ReadStreamReady(
        std::span<const std::byte> source, std::uint64_t& epoch, std::string_view& deviceName) noexcept;

    [[nodiscard]] bool WriteStreamEpoch(std::span<std::byte> destination, std::uint64_t epoch) noexcept;

    [[nodiscard]] bool ReadStreamEpoch(std::span<const std::byte> source, std::uint64_t& epoch) noexcept;

    // =====================================================================
    // 영상 프레임 분할 및 직렬화
    // =====================================================================

    [[nodiscard]] bool TryGetFrameChunkLayout(
        std::size_t frameBytes,
        std::uint32_t chunkIndex,
        FrameChunkLayout& layout) noexcept;

    [[nodiscard]] bool WriteFrameChunk(
        std::span<std::byte> destination,
        const EncodedFrameView& frame,
        std::uint32_t chunkIndex) noexcept;

    [[nodiscard]] bool ReadFrameChunk(std::span<const std::byte> source, FrameChunkView& chunk) noexcept;
}
