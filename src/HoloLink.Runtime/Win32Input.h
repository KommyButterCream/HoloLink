#pragma once

#include "HoloLinkRuntimeApi.h"
#include "StreamProtocol.h"

#include <Windows.h> // for POINT

#include <cstdint> // for std::uint16_t

namespace HoloLink::Win32Input
{
	// 공유 영상의 원본 픽셀 좌표를 서버의 데스크톱 좌표로 변환한다.
	// 변환에 실패하면 출력 좌표를 변경하지 않는다.
	[[nodiscard]] bool TryMapDesktopPoint(
		const HoloLinkDisplayInfo& display,
		std::uint16_t x,
		std::uint16_t y,
		POINT& point) noexcept;

	// 서버 데스크톱 좌표를 가상 화면의 절대 좌표로 변환하여 마우스를 이동한다.
	[[nodiscard]] bool MoveMouse(POINT point) noexcept;

	// 버튼과 휠은 해당 좌표로 이동한 직후 같은 호출에서 처리한다.
	[[nodiscard]] bool SendMouseAt(POINT point, const Protocol::InputEvent& input) noexcept;

	// 연결 정리 시 마지막으로 보유한 버튼만 현재 위치에서 해제한다.
	[[nodiscard]] bool ReleaseMouseButton(Protocol::MouseButton button) noexcept;

	// 스캔 코드와 확장 키 정보를 사용하여 키보드 입력을 수행한다.
	[[nodiscard]] bool SendKeyboard(const Protocol::InputEvent& input) noexcept;
}
