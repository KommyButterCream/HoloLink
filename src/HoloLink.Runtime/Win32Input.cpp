#include "Win32Input.h"
#include "StreamProtocol.h"

#include <Windows.h> // for LONG, DWORD, POINT, INPUT, GetSystemMetrics, SendInput

#include <cstdint> // for std::int64_t, std::uint16_t
#include <utility> // for std::in_range

namespace HoloLink::Win32Input
{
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

		bool TryBuildMove(POINT point, INPUT& input) noexcept
		{
			const int left = GetSystemMetrics(SM_XVIRTUALSCREEN);
			const int top = GetSystemMetrics(SM_YVIRTUALSCREEN);
			const int width = GetSystemMetrics(SM_CXVIRTUALSCREEN);
			const int height = GetSystemMetrics(SM_CYVIRTUALSCREEN);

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

			input = {};
			input.type = INPUT_MOUSE;
			input.mi.dx = NormalizeCoordinate(x, width);
			input.mi.dy = NormalizeCoordinate(y, height);
			input.mi.dwFlags = MOUSEEVENTF_MOVE | MOUSEEVENTF_ABSOLUTE | MOUSEEVENTF_VIRTUALDESK;

			return true;
		}

		bool TryBuildButton(Protocol::MouseButton button, Protocol::ButtonAction action, INPUT& input) noexcept
		{
			if (action != Protocol::ButtonAction::Down && action != Protocol::ButtonAction::Up)
			{
				return false;
			}

			const bool down = action == Protocol::ButtonAction::Down;
			input = {};
			input.type = INPUT_MOUSE;

			switch (button)
			{
			case Protocol::MouseButton::Left:
				input.mi.dwFlags = down ? MOUSEEVENTF_LEFTDOWN : MOUSEEVENTF_LEFTUP;
				break;
			case Protocol::MouseButton::Right:
				input.mi.dwFlags = down ? MOUSEEVENTF_RIGHTDOWN : MOUSEEVENTF_RIGHTUP;
				break;
			case Protocol::MouseButton::Middle:
				input.mi.dwFlags = down ? MOUSEEVENTF_MIDDLEDOWN : MOUSEEVENTF_MIDDLEUP;
				break;
			case Protocol::MouseButton::X1:
			case Protocol::MouseButton::X2:
				input.mi.dwFlags = down ? MOUSEEVENTF_XDOWN : MOUSEEVENTF_XUP;
				input.mi.mouseData = button == Protocol::MouseButton::X1 ? XBUTTON1 : XBUTTON2;
				break;
			default:
				return false;
			}

			return true;
		}
	}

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
		INPUT move{};

		return TryBuildMove(point, move) && SendInput(1, &move, sizeof(INPUT)) == 1;
	}

	bool SendMouseAt(POINT point, const Protocol::InputEvent& input) noexcept
	{
		INPUT events[2]{};

		if (!TryBuildMove(point, events[0]))
		{
			return false;
		}

		auto& action = events[1];

		if (input.m_type == Protocol::InputType::MouseButton)
		{
			if (!TryBuildButton(input.m_button, input.m_action, action))
			{
				return false;
			}
		}
		else if (input.m_type == Protocol::InputType::MouseWheel)
		{
			if (input.m_delta == 0 || (input.m_direction != Protocol::WheelDirection::Vertical &&
			                              input.m_direction != Protocol::WheelDirection::Horizontal))
			{
				return false;
			}

			action.type = INPUT_MOUSE;
			const bool vertical = input.m_direction == Protocol::WheelDirection::Vertical;
			action.mi.dwFlags = vertical ? MOUSEEVENTF_WHEEL : MOUSEEVENTF_HWHEEL;
			action.mi.mouseData = static_cast<DWORD>(static_cast<LONG>(input.m_delta));
		}
		else
		{
			return false;
		}

		// 이동만 성공한 경우도 버튼 또는 휠 처리 실패로 보고한다.
		return SendInput(2, events, sizeof(INPUT)) == 2;
	}

	bool ReleaseMouseButton(Protocol::MouseButton button) noexcept
	{
		INPUT up{};

		return TryBuildButton(button, Protocol::ButtonAction::Up, up) && SendInput(1, &up, sizeof(INPUT)) == 1;
	}

	bool SendKeyboard(const Protocol::InputEvent& input) noexcept
	{
		if (input.m_type != Protocol::InputType::Keyboard || !Protocol::IsValidInputEvent(input))
		{
			return false;
		}

		INPUT event{};
		event.type = INPUT_KEYBOARD;
		event.ki.wScan = input.m_scanCode;
		event.ki.dwFlags = KEYEVENTF_SCANCODE;

		if ((input.m_keyFlags & Protocol::KeyboardFlagExtended) != 0)
		{
			event.ki.dwFlags |= KEYEVENTF_EXTENDEDKEY;
		}

		if (input.m_action == Protocol::ButtonAction::Up)
		{
			event.ki.dwFlags |= KEYEVENTF_KEYUP;
		}

		return SendInput(1, &event, sizeof(INPUT)) == 1;
	}
}
