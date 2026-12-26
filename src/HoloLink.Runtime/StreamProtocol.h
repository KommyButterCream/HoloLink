#pragma once

#include "IOCPNetwork/IOCPNetwork/PacketTypes.h"

#include <cstddef> // for std::byte, std::size_t
#include <cstdint> // for std::int16_t, std::uint8_t, std::uint16_t, std::uint32_t, std::uint64_t
#include <span> // for std::span
#include <string_view> // for std::string_view

namespace HoloLink::Protocol
{
	// =====================================================================
	// 프로토콜 버전 / 패킷 식별자
	// =====================================================================

	// v6부터 버튼, 휠, 연결별 입력 해제를 지원한다.
	inline constexpr std::uint16_t Version = 6;
	inline constexpr IOCPNetwork::PacketId StreamInfoId = 1000;
	inline constexpr IOCPNetwork::PacketId StreamReadyId = 1001;
	inline constexpr IOCPNetwork::PacketId FrameChunkId = 1002;
	inline constexpr IOCPNetwork::PacketId RequestKeyFrameId = 1003;
	inline constexpr IOCPNetwork::PacketId InputEventId = 1004;

	enum class VideoCodec : std::uint16_t
	{
		H264 = 1
	};

	enum class InputType : std::uint8_t
	{
		MouseMove = 1,
		MouseButton = 2,
		MouseWheel = 3,
		ReleaseAll = 4,
		Keyboard = 5
	};

	enum class MouseButton : std::uint8_t
	{
		Left = 1,
		Right,
		Middle,
		X1,
		X2
	};

	enum class ButtonAction : std::uint8_t
	{
		Down = 1,
		Up
	};

	enum class WheelDirection : std::uint8_t
	{
		Vertical = 1,
		Horizontal
	};

	// 키보드 입력의 확장 키 여부와 자동 반복 여부를 비트 단위로 표현한다.
	inline constexpr std::uint8_t KeyboardFlagExtended = 0x01;
	inline constexpr std::uint8_t KeyboardFlagRepeat = 0x02;
	inline constexpr std::uint8_t KeyboardFlagMask = KeyboardFlagExtended | KeyboardFlagRepeat;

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

	// 모든 입력 패킷은 공유 세대와 입력 종류를 먼저 기록한다.
	inline constexpr std::size_t InputEventHeaderBytes = StreamEpochBytes + sizeof(std::uint8_t);
	inline constexpr std::size_t MouseMoveBytes = InputEventHeaderBytes + sizeof(std::uint16_t) * 2;
	inline constexpr std::size_t MouseButtonBytes = MouseMoveBytes + 2 * sizeof(std::uint8_t);
	inline constexpr std::size_t MouseWheelBytes = MouseMoveBytes + sizeof(std::uint8_t) + sizeof(std::int16_t);
	inline constexpr std::size_t ReleaseAllBytes = InputEventHeaderBytes;
	inline constexpr std::size_t KeyboardBytes =
		InputEventHeaderBytes + sizeof(std::uint16_t) + 2 * sizeof(std::uint8_t);

	inline constexpr std::size_t FrameChunkHeaderBytes = 32;
	inline constexpr std::size_t MaxWirePacketBytes = 32 * 1024;
	inline constexpr std::size_t MaxPayloadBytes = MaxWirePacketBytes - IOCPNetwork::PacketHeaderSize;
	inline constexpr std::size_t FrameChunkDataBytes = MaxPayloadBytes - FrameChunkHeaderBytes;

	static_assert(IOCPNetwork::IsServicePacketId(StreamInfoId));
	static_assert(IOCPNetwork::IsServicePacketId(StreamReadyId));
	static_assert(IOCPNetwork::IsServicePacketId(RequestKeyFrameId));
	static_assert(IOCPNetwork::IsServicePacketId(FrameChunkId));
	static_assert(IOCPNetwork::IsServicePacketId(InputEventId));
	static_assert(MaxWirePacketBytes <= IOCPNetwork::MaxPacketSize);
	static_assert(MaxWirePacketBytes > IOCPNetwork::PacketHeaderSize);
	static_assert(MaxPayloadBytes > FrameChunkHeaderBytes);
	static_assert(StreamInfoBytes <= MaxPayloadBytes);
	static_assert(MaxStreamReadyBytes <= MaxPayloadBytes);
	static_assert(MouseMoveBytes <= MaxPayloadBytes);
	static_assert(MouseButtonBytes <= MaxPayloadBytes);
	static_assert(MouseWheelBytes <= MaxPayloadBytes);
	static_assert(ReleaseAllBytes <= MaxPayloadBytes);
	static_assert(KeyboardBytes <= MaxPayloadBytes);

	// =====================================================================
	// 스트림 정보 / 송신 프레임
	// =====================================================================

	struct StreamInfo
	{
		VideoCodec m_codec = VideoCodec::H264;
		std::uint64_t m_epoch = InvalidEpoch; // 공유를 시작할 때마다 새로 발급하며 0은 무효다.
		std::uint32_t m_width = 0;
		std::uint32_t m_height = 0;
		std::uint32_t m_fps = 0;
	};

	struct EncodedFrameView
	{
		std::uint64_t m_epoch = InvalidEpoch;
		std::uint64_t m_frameId = InvalidFrameId;
		bool m_isIdr = false;

		// 인코더 출력 콜백이 끝나기 전에 송신 패킷에 복사한다.
		std::span<const std::byte> m_data;

		// 수신 측에서만 계산한다. 송신 헤더에 포함하지 않는다.
		bool m_discontinuity = false;
	};

	// =====================================================================
	// 원격 입력 이벤트
	// =====================================================================

	struct InputEvent
	{
		std::uint64_t m_epoch = InvalidEpoch;
		InputType m_type{};

		// 공유 영상의 왼쪽 위를 원점으로 하는 원본 픽셀 좌표다.
		std::uint16_t m_x = 0;
		std::uint16_t m_y = 0;

		MouseButton m_button{};
		ButtonAction m_action{};
		WheelDirection m_direction{};
		std::int16_t m_delta = 0;

		// 키보드의 물리 키와 확장 및 반복 상태다.
		std::uint16_t m_scanCode = 0;
		std::uint8_t m_keyFlags = 0;
	};

	// =====================================================================
	// 청크 배치 / 수신 데이터
	// =====================================================================

	struct FrameChunkLayout
	{
		std::uint32_t m_chunkCount = 0;
		std::size_t m_dataOffset = 0;
		std::size_t m_dataBytes = 0;
	};

	struct FrameChunkView
	{
		std::uint64_t m_epoch = InvalidEpoch;
		std::uint64_t m_frameId = InvalidFrameId;
		std::uint32_t m_frameBytes = 0;
		std::uint32_t m_chunkIndex = 0;
		std::uint32_t m_chunkCount = 0;
		bool m_isIdr = false;

		// 수신 패킷의 저장소가 유효한 동안에만 접근한다.
		std::span<const std::byte> m_data;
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
		std::span<std::byte> destination,
		std::uint64_t epoch,
		std::string_view deviceName) noexcept;

	// 반환된 이름은 수신 패킷의 메모리를 참조한다.
	[[nodiscard]] bool ReadStreamReady(
		std::span<const std::byte> source,
		std::uint64_t& epoch,
		std::string_view& deviceName) noexcept;

	[[nodiscard]] bool WriteStreamEpoch(std::span<std::byte> destination, std::uint64_t epoch) noexcept;

	[[nodiscard]] bool ReadStreamEpoch(std::span<const std::byte> source, std::uint64_t& epoch) noexcept;

	// =====================================================================
	// 원격 입력 이벤트 검증 및 직렬화
	// =====================================================================

	[[nodiscard]] bool IsValidInputEvent(const InputEvent& input) noexcept;

	[[nodiscard]] std::size_t GetInputEventSize(InputType type) noexcept;

	[[nodiscard]] bool WriteInputEvent(std::span<std::byte> destination, const InputEvent& input) noexcept;

	[[nodiscard]] bool ReadInputEvent(std::span<const std::byte> source, InputEvent& input) noexcept;

	// =====================================================================
	// 영상 프레임 분할 및 직렬화
	// =====================================================================

	[[nodiscard]] constexpr std::size_t ChunkCount(std::size_t bytes) noexcept
	{
		return bytes == 0 ? 0 : (bytes - 1) / FrameChunkDataBytes + 1;
	}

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
