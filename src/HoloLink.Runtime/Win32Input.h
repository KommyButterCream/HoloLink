#pragma once

#include "HoloLinkRuntimeApi.h"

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
}
