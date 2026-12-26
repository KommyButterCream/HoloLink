#include "StreamProtocol.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>

#include <algorithm> // for std::min
#include <bit> // for std::bit_cast, std::endian
#include <concepts> // for std::unsigned_integral
#include <cstddef> // for std::byte, std::size_t
#include <cstdint> // for std::int16_t, std::uint8_t, std::uint16_t, std::uint32_t, std::uint64_t
#include <cstring> // for std::memcpy
#include <span> // for std::span
#include <string_view> // for std::string_view

namespace HoloLink::Protocol
{
	namespace
	{
		// 전송 정수는 리틀엔디언이며 구조체 패딩은 기록하지 않는다.
		static_assert(std::endian::native == std::endian::little);

		template <std::unsigned_integral T>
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

		template <std::unsigned_integral T>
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
		return width > 0 && width <= MaxWidth && width % 2U == 0 && height > 0 && height <= MaxHeight &&
			   height % 2U == 0;
	}

	bool IsValidStreamInfo(const StreamInfo& info) noexcept
	{
		return info.m_codec == VideoCodec::H264 && info.m_epoch != InvalidEpoch &&
			   IsValidFrameSize(info.m_width, info.m_height) && info.m_fps > 0 && info.m_fps <= MaxFps;
	}

	bool WriteStreamInfo(std::span<std::byte> destination, const StreamInfo& info) noexcept
	{
		// 디코더 초기화에 필요한 스트림 설정을 기록한다.
		return destination.size() == StreamInfoBytes && IsValidStreamInfo(info) &&
			   WriteUnsigned(destination, Version) &&
			   WriteUnsigned(destination, static_cast<std::uint16_t>(info.m_codec)) &&
			   WriteUnsigned(destination, info.m_epoch) && WriteUnsigned(destination, info.m_width) &&
			   WriteUnsigned(destination, info.m_height) && WriteUnsigned(destination, info.m_fps) &&
			   destination.empty();
	}

	bool ReadStreamInfo(std::span<const std::byte> source, StreamInfo& info) noexcept
	{
		// 모든 필드를 확인한 뒤에만 호출자의 출력값을 교체한다.
		std::uint16_t version = 0;
		std::uint16_t codec = 0;
		StreamInfo result{};

		if (source.size() != StreamInfoBytes || !ReadUnsigned(source, version) || version != Version ||
			!ReadUnsigned(source, codec) || !ReadUnsigned(source, result.m_epoch) ||
			!ReadUnsigned(source, result.m_width) || !ReadUnsigned(source, result.m_height) ||
			!ReadUnsigned(source, result.m_fps) || !source.empty())
		{
			return false;
		}

		result.m_codec = static_cast<VideoCodec>(codec);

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
			CP_UTF8,
			MB_ERR_INVALID_CHARS,
			name.data(),
			static_cast<int>(name.size()),
			text,
			static_cast<int>(MaxDeviceNameBytes));

		// 한 줄 표시를 깨뜨리는 제어 문자와 방향 전환 문자를 거부한다.
		for (int i = 0; i < length; ++i)
		{
			const auto ch = text[i];
			if (ch < 0x20 || (ch >= 0x7F && ch <= 0x9F) || (ch >= 0x2028 && ch <= 0x202E) ||
				(ch >= 0x2066 && ch <= 0x2069))
			{
				return false;
			}
		}

		return length > 0;
	}

	bool WriteStreamReady(std::span<std::byte> destination, std::uint64_t epoch, std::string_view deviceName) noexcept
	{
		// 길이는 종단 문자를 제외한 UTF-8 바이트 수다.
		if (epoch == InvalidEpoch || !IsValidDeviceName(deviceName) ||
			destination.size() != StreamReadyHeaderBytes + deviceName.size() || !WriteUnsigned(destination, epoch) ||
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

	bool ReadStreamReady(std::span<const std::byte> source, std::uint64_t& epoch, std::string_view& deviceName) noexcept
	{
		// 전체 패킷이 유효할 때만 호출자의 출력값을 변경한다.
		std::uint64_t result = InvalidEpoch;
		std::uint16_t length = 0;

		if (!ReadUnsigned(source, result) || result == InvalidEpoch || !ReadUnsigned(source, length) ||
			source.size() != length)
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
		return destination.size() == StreamEpochBytes && epoch != InvalidEpoch && WriteUnsigned(destination, epoch) &&
			   destination.empty();
	}

	bool ReadStreamEpoch(std::span<const std::byte> source, std::uint64_t& epoch) noexcept
	{
		// 현재 스트림과의 일치 여부는 서버가 확인한다.
		std::uint64_t result = InvalidEpoch;

		if (source.size() != StreamEpochBytes || !ReadUnsigned(source, result) || result == InvalidEpoch ||
			!source.empty())
		{
			return false;
		}

		epoch = result;

		return true;
	}

	bool IsValidInputEvent(const InputEvent& input) noexcept
	{
		if (input.m_epoch == InvalidEpoch)
		{
			return false;
		}

		if (input.m_type == InputType::ReleaseAll)
		{
			return true;
		}

		if (input.m_type == InputType::Keyboard)
		{
			const bool validAction = input.m_action == ButtonAction::Down || input.m_action == ButtonAction::Up;
			const bool validFlags = (input.m_keyFlags & ~KeyboardFlagMask) == 0;
			const bool repeat = (input.m_keyFlags & KeyboardFlagRepeat) != 0;

			return input.m_scanCode > 0 && input.m_scanCode <= 0x7F && validAction && validFlags &&
			       (!repeat || input.m_action == ButtonAction::Down);
		}

		if (input.m_x >= MaxWidth || input.m_y >= MaxHeight)
		{
			return false;
		}

		switch (input.m_type)
		{
		case InputType::MouseMove:
			return true;
		case InputType::MouseButton:
			return input.m_button >= MouseButton::Left && input.m_button <= MouseButton::X2 &&
			       (input.m_action == ButtonAction::Down || input.m_action == ButtonAction::Up);
		case InputType::MouseWheel:
			return input.m_delta != 0 &&
			       (input.m_direction == WheelDirection::Vertical || input.m_direction == WheelDirection::Horizontal);
		default:
			return false;
		}
	}

	std::size_t GetInputEventSize(InputType type) noexcept
	{
		switch (type)
		{
		case InputType::MouseMove:
			return MouseMoveBytes;
		case InputType::MouseButton:
			return MouseButtonBytes;
		case InputType::MouseWheel:
			return MouseWheelBytes;
		case InputType::ReleaseAll:
			return ReleaseAllBytes;
		case InputType::Keyboard:
			return KeyboardBytes;
		default:
			return 0;
		}
	}

	bool WriteInputEvent(std::span<std::byte> destination, const InputEvent& input) noexcept
	{
		if (!IsValidInputEvent(input) || destination.size() != GetInputEventSize(input.m_type))
		{
			return false;
		}

		if (!WriteUnsigned(destination, input.m_epoch) ||
		    !WriteUnsigned(destination, static_cast<std::uint8_t>(input.m_type)))
		{
			return false;
		}

		if (input.m_type == InputType::ReleaseAll)
		{
			return destination.empty();
		}

		if (input.m_type == InputType::Keyboard)
		{
			return WriteUnsigned(destination, input.m_scanCode) &&
			       WriteUnsigned(destination, static_cast<std::uint8_t>(input.m_action)) &&
			       WriteUnsigned(destination, input.m_keyFlags) && destination.empty();
		}

		if (!WriteUnsigned(destination, input.m_x) || !WriteUnsigned(destination, input.m_y))
		{
			return false;
		}

		switch (input.m_type)
		{
		case InputType::MouseMove:
			return destination.empty();
		case InputType::MouseButton:
			return WriteUnsigned(destination, static_cast<std::uint8_t>(input.m_button)) &&
			       WriteUnsigned(destination, static_cast<std::uint8_t>(input.m_action)) && destination.empty();
		case InputType::MouseWheel:
			return WriteUnsigned(destination, static_cast<std::uint8_t>(input.m_direction)) &&
			       WriteUnsigned(destination, std::bit_cast<std::uint16_t>(input.m_delta)) && destination.empty();
		default:
			return false;
		}
	}

	bool ReadInputEvent(std::span<const std::byte> source, InputEvent& input) noexcept
	{
		const auto payloadBytes = source.size();
		InputEvent result{};
		std::uint8_t type{};

		if (!ReadUnsigned(source, result.m_epoch) || !ReadUnsigned(source, type))
		{
			return false;
		}

		result.m_type = static_cast<InputType>(type);

		if (payloadBytes != GetInputEventSize(result.m_type))
		{
			return false;
		}

		if (result.m_type != InputType::ReleaseAll && result.m_type != InputType::Keyboard &&
		    (!ReadUnsigned(source, result.m_x) || !ReadUnsigned(source, result.m_y)))
		{
			return false;
		}

		if (result.m_type == InputType::MouseButton)
		{
			std::uint8_t button{};
			std::uint8_t action{};

			if (!ReadUnsigned(source, button) || !ReadUnsigned(source, action))
			{
				return false;
			}

			result.m_button = static_cast<MouseButton>(button);
			result.m_action = static_cast<ButtonAction>(action);
		}
		else if (result.m_type == InputType::MouseWheel)
		{
			std::uint8_t direction{};
			std::uint16_t delta{};

			if (!ReadUnsigned(source, direction) || !ReadUnsigned(source, delta))
			{
				return false;
			}

			result.m_direction = static_cast<WheelDirection>(direction);
			result.m_delta = std::bit_cast<std::int16_t>(delta);
		}
		else if (result.m_type == InputType::Keyboard)
		{
			std::uint8_t action{};

			if (!ReadUnsigned(source, result.m_scanCode) || !ReadUnsigned(source, action) ||
			    !ReadUnsigned(source, result.m_keyFlags))
			{
				return false;
			}

			result.m_action = static_cast<ButtonAction>(action);
		}

		if (!source.empty() || !IsValidInputEvent(result))
		{
			return false;
		}

		input = result;

		return true;
	}

	bool TryGetFrameChunkLayout(std::size_t frameBytes, std::uint32_t chunkIndex, FrameChunkLayout& layout) noexcept
	{
		// 송신과 수신에서 동일한 분할 규칙으로 위치와 길이를 계산한다.
		if (frameBytes == 0 || frameBytes > MaxFrameBytes)
		{
			return false;
		}

		const std::size_t count = ChunkCount(frameBytes);

		if (chunkIndex >= count)
		{
			return false;
		}

		const std::size_t offset = static_cast<std::size_t>(chunkIndex) * FrameChunkDataBytes;
		layout.m_chunkCount = static_cast<std::uint32_t>(count);
		layout.m_dataOffset = offset;
		layout.m_dataBytes = std::min(FrameChunkDataBytes, frameBytes - offset);

		return true;
	}

	bool WriteFrameChunk(
		std::span<std::byte> destination,
		const EncodedFrameView& frame,
		std::uint32_t chunkIndex) noexcept
	{
		// 송신 패킷에 헤더와 해당 청크의 압축 데이터를 직접 기록한다.
		FrameChunkLayout layout{};

		if (frame.m_epoch == InvalidEpoch || frame.m_frameId == InvalidFrameId ||
			!TryGetFrameChunkLayout(frame.m_data.size(), chunkIndex, layout) ||
			destination.size() != FrameChunkHeaderBytes + layout.m_dataBytes)
		{
			return false;
		}

		const auto frameBytes = static_cast<std::uint32_t>(frame.m_data.size());
		const std::uint32_t flags = frame.m_isIdr ? FrameIdrFlag : 0U;

		if (!WriteUnsigned(destination, frame.m_epoch) || !WriteUnsigned(destination, frame.m_frameId) ||
			!WriteUnsigned(destination, frameBytes) || !WriteUnsigned(destination, chunkIndex) ||
			!WriteUnsigned(destination, layout.m_chunkCount) || !WriteUnsigned(destination, flags) ||
			destination.size() != layout.m_dataBytes)
		{
			return false;
		}

		const auto data = frame.m_data.subspan(layout.m_dataOffset, layout.m_dataBytes);
		std::memcpy(destination.data(), data.data(), data.size());

		return true;
	}

	bool ReadFrameChunk(std::span<const std::byte> source, FrameChunkView& chunk) noexcept
	{
		// 헤더의 청크 수와 실제 본문 길이가 분할 규칙과 일치해야 한다.
		FrameChunkView result{};
		std::uint32_t flags = 0;

		if (source.size() <= FrameChunkHeaderBytes || source.size() > MaxPayloadBytes ||
			!ReadUnsigned(source, result.m_epoch) || !ReadUnsigned(source, result.m_frameId) ||
			!ReadUnsigned(source, result.m_frameBytes) || !ReadUnsigned(source, result.m_chunkIndex) ||
			!ReadUnsigned(source, result.m_chunkCount) || !ReadUnsigned(source, flags))
		{
			return false;
		}

		FrameChunkLayout layout{};

		if (result.m_epoch == InvalidEpoch || result.m_frameId == InvalidFrameId || (flags & ~FrameIdrFlag) != 0 ||
			!TryGetFrameChunkLayout(result.m_frameBytes, result.m_chunkIndex, layout) ||
			result.m_chunkCount != layout.m_chunkCount || source.size() != layout.m_dataBytes)
		{
			return false;
		}

		result.m_isIdr = (flags & FrameIdrFlag) != 0;
		result.m_data = source;
		chunk = result;

		return true;
	}
}
