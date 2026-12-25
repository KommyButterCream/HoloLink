#include "Win32Input.h"

#include <Windows.h> // for LONG, POINT, INPUT, GetSystemMetrics, SendInput

#include <cstdint> // for std::int64_t, std::uint16_t
#include <utility> // for std::in_range

namespace
{
	// 가상 화면 내부의 픽셀 중앙에 해당하는 절대 좌표를 계산한다.
	LONG NormalizeCoordinate(std::int64_t position, int extent) noexcept
	{
		// 각 픽셀의 중앙에 해당하는 값을 사용
		// + 0.5 같은 부동소수점 연산 없이 계산하도록 수식 수정
		constexpr std::int64_t absoluteRange = 65536;

		return static_cast<LONG>(((position * 2 + 1) * absoluteRange) / (extent * 2LL));
	}
}

namespace HoloLink::Win32Input
{
	bool TryMapDesktopPoint(const HoloLinkDisplayInfo& display, std::uint16_t x, std::uint16_t y, POINT& point) noexcept
	{
		// 영상 좌표를 실제 Windows 데스크톱 좌표로 변환
		if (display.rotationDegrees != 0 || x >= display.width || y >= display.height)
		{
			return false;
		}

		const auto desktopX = static_cast<std::int64_t>(display.left) + x;
		const auto desktopY = static_cast<std::int64_t>(display.top) + y;

		if (!std::in_range<LONG>(desktopX) || !std::in_range<LONG>(desktopY))
		{
			return false;
		}

		point = { static_cast<LONG>(desktopX), static_cast<LONG>(desktopY) };

		return true;
	}

	bool MoveMouse(POINT point) noexcept
	{
		const int left = GetSystemMetrics(SM_XVIRTUALSCREEN);	 // 가상 화면의 시작 X 좌표
		const int top = GetSystemMetrics(SM_YVIRTUALSCREEN);	 // 가상 화면의 시작 Y 좌표
		const int width = GetSystemMetrics(SM_CXVIRTUALSCREEN);  // 가상 화면 전체 너비
		const int height = GetSystemMetrics(SM_CYVIRTUALSCREEN); // 가상 화면 전체 높이

		if (width <= 0 || height <= 0)
		{
			return false;
		}

		const auto x = static_cast<std::int64_t>(point.x) - left;
		const auto y = static_cast<std::int64_t>(point.y) - top;

		if (x < 0 || y < 0 || x >= width || y >= height)
		{
			return false;
		}

		INPUT input{};
		input.type = INPUT_MOUSE;
		input.mi.dx = NormalizeCoordinate(x, width);  // 정규화된 X
		input.mi.dy = NormalizeCoordinate(y, height); // 정규화된 Y
		input.mi.dwFlags = MOUSEEVENTF_MOVE | MOUSEEVENTF_ABSOLUTE | MOUSEEVENTF_VIRTUALDESK;

		return SendInput(1, &input, sizeof(INPUT)) == 1;
	}
}
