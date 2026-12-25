using System;
using System.Collections.Generic;
using System.Runtime.InteropServices;
using HoloLink.Managed;
using HoloLink.Presentation;

namespace HoloLink.Client.Input
{
	internal sealed class FullScreenInputRouter : IDisposable
	{
		private const int WmCancelMode = 0x001F;
		private const int WmCaptureChanged = 0x0215;

		private const int WmMouseMove = 0x0200;

		private const int WmLeftDown = 0x0201;
		private const int WmLeftUp = 0x0202;
		private const int WmLeftDoubleClick = 0x0203;

		private const int WmRightDown = 0x0204;
		private const int WmRightUp = 0x0205;
		private const int WmRightDoubleClick = 0x0206;

		private const int WmMiddleDown = 0x0207;
		private const int WmMiddleUp = 0x0208;
		private const int WmMiddleDoubleClick = 0x0209;

		private const int WmWheel = 0x020A;

		private const int WmXDown = 0x020B;
		private const int WmXUp = 0x020C;
		private const int WmXDoubleClick = 0x020D;

		private const int WmHorizontalWheel = 0x020E;

		[StructLayout(LayoutKind.Sequential)]
		private struct NativePoint
		{
			public int X;
			public int Y;
		}

		[DllImport("user32.dll", ExactSpelling = true)]
		private static extern nint SetCapture(nint hwnd);

		[DllImport("user32.dll", ExactSpelling = true)]
		private static extern nint GetCapture();

		[DllImport("user32.dll", ExactSpelling = true)]
		[return: MarshalAs(UnmanagedType.Bool)]
		private static extern bool ReleaseCapture();

		[DllImport("user32.dll", ExactSpelling = true)]
		[return: MarshalAs(UnmanagedType.Bool)]
		private static extern bool ScreenToClient(nint hwnd, ref NativePoint point);

		[DllImport("user32.dll", ExactSpelling = true)]
		private static extern nint WindowFromPoint(NativePoint point);

		private readonly NativeVideoHost _host; // 네이티브 영상 창 및 입력 전달
		private readonly Func<bool> _canForwardInput; // 현재 입력 전달 가능 여부

		private readonly HashSet<RemoteMouseButton> _pressed = new(); // 서버에 Down 등록을 요청한 버튼 목록

		private nint _captureWindow; // 현재 Router가 캡처한 영상 HWND
		private bool _disposed;

		public FullScreenInputRouter(NativeVideoHost host, Func<bool> canForwardInput)
		{
			_host = host;
			_canForwardInput = canForwardInput;
			_host.MessageHook += OnWindowMessage;
		}

		private nint OnWindowMessage(nint hwnd, int message, nint wParam, nint lParam, ref bool handled)
		{
			if (_disposed)
			{
				return 0;
			}

			// 비활성화 이후에도 캡처 소실과 취소는 정리해야 한다.
			if (message is WmCaptureChanged or WmCancelMode)
			{
				CancelInput();

				return 0;
			}

			if (handled || message < WmMouseMove || message > WmHorizontalWheel)
			{
				return 0;
			}

			if (message is WmWheel or WmHorizontalWheel)
			{
				handled = TryForwardWheel(message, wParam, lParam);

				return 0;
			}

			if (!_canForwardInput())
			{
				CancelInput();

				return 0;
			}

			NativePoint point = ReadPoint(lParam);

			if (message == WmMouseMove)
			{
				_host.QueueMouseMove(point.X, point.Y);

				return 0;
			}

			if (!TryGetButton(message, wParam, out var button))
			{
				return 0;
			}

			bool up = message is WmLeftUp or WmRightUp or WmMiddleUp or WmXUp;
			handled = ForwardButton(hwnd, point, button, up);

			// 처리한 X 버튼 메시지는 TRUE를 반환한다.
			return handled && message is (WmXDown or WmXUp or WmXDoubleClick) ? 1 : 0;
		}

		private static NativePoint ReadPoint(nint lParam)
		{
			long value = lParam.ToInt64();

			return new NativePoint
			{
				X = unchecked((short)value),
				Y = unchecked((short)(value >> 16))
			};
		}

		private static bool TryGetButton(int message, nint wParam, out RemoteMouseButton button)
		{
			// CS_DBLCLKS 창에서는 두 번째 Down 대신 더블클릭 메시지가 도착한다.
			button = message switch
			{
				WmLeftDown or WmLeftUp or WmLeftDoubleClick => RemoteMouseButton.Left,
				WmRightDown or WmRightUp or WmRightDoubleClick => RemoteMouseButton.Right,
				WmMiddleDown or WmMiddleUp or WmMiddleDoubleClick => RemoteMouseButton.Middle,
				WmXDown or WmXUp or WmXDoubleClick => ((wParam.ToInt64() >> 16) & 0xFFFF) switch
				{
					1 => RemoteMouseButton.X1,
					2 => RemoteMouseButton.X2,
					_ => 0
				},
				_ => 0
			};

			return button != 0;
		}

		private bool ForwardButton(nint hwnd, NativePoint point, RemoteMouseButton button, bool up)
		{
			if (up)
			{
				if (!_pressed.Contains(button))
				{
					return false;
				}

				if (!_host.QueueMouseButton(point.X, point.Y, button, RemoteButtonAction.Up, out bool releaseAllQueued))
				{
					CancelInput();

					return true;
				}

				if (releaseAllQueued)
				{
					// 네이티브 큐에 이미 전체 해제가 등록됐으므로 로컬 상태만 정리한다.
					_pressed.Clear();
				}
				else
				{
					_pressed.Remove(button);
				}

				if (_pressed.Count == 0)
				{
					EndCapture();
				}

				return true;
			}

			if (_pressed.Contains(button))
			{
				return true;
			}

			if (!_host.QueueMouseButton(point.X, point.Y, button, RemoteButtonAction.Down))
			{
				return false;
			}

			_pressed.Add(button);

			if (_pressed.Count == 1)
			{
				_captureWindow = hwnd;
				SetCapture(hwnd);

				if (GetCapture() != hwnd)
				{
					CancelInput();
				}
			}

			return true;
		}

		public bool TryForwardWheel(int message, nint wParam, nint lParam)
		{
			if (_disposed || message is not (WmWheel or WmHorizontalWheel) || !_canForwardInput())
			{
				return false;
			}

			nint hwnd = _host.Handle;
			NativePoint point = ReadPoint(lParam);
			short delta = unchecked((short)(wParam.ToInt64() >> 16));

			if (hwnd == 0 || delta == 0 || WindowFromPoint(point) != hwnd || !ScreenToClient(hwnd, ref point))
			{
				return false;
			}

			var direction = message == WmWheel ? RemoteWheelDirection.Vertical : RemoteWheelDirection.Horizontal;
			_host.QueueMouseWheel(point.X, point.Y, direction, delta);

			// 이미 영상 창에서 처리한 휠은 부모 창으로 중복 전달하지 않는다.
			return true;
		}

		public void CancelInput()
		{
			if (_disposed || _pressed.Count == 0)
			{
				return;
			}

			// ReleaseCapture가 WM_CAPTURECHANGED를 동기적으로 보낼 수 있다.
			_pressed.Clear();

			try
			{
				if (_host.Handle != 0)
				{
					_host.QueueReleaseAll();
				}
			}
			finally
			{
				EndCapture();
			}
		}

		private void EndCapture()
		{
			nint hwnd = _captureWindow;
			_captureWindow = 0;

			// 다른 창이 가져간 캡처는 해제하지 않는다.
			if (hwnd != 0 && GetCapture() == hwnd)
			{
				ReleaseCapture();
			}
		}

		public void Dispose()
		{
			if (_disposed)
			{
				return;
			}

			CancelInput();
			_host.MessageHook -= OnWindowMessage;
			_disposed = true;
		}
	}
}
