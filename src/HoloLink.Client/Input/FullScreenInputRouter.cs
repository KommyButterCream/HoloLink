using HoloLink.Presentation;
using System;
using System.Collections.Generic;
using System.Text;

namespace HoloLink.Client.Input
{
	internal sealed class FullScreenInputRouter : IDisposable
	{
		private const int WmMouseMove = 0x0200;

		private readonly NativeVideoHost _host;
		private readonly Func<bool> _canForwardInput;

		private bool _disposed;

		public FullScreenInputRouter(NativeVideoHost host, Func<bool> canForwardInput)
		{
			_host = host;
			_canForwardInput = canForwardInput;
			_host.MessageHook += OnWindowMessage;
		}

		private nint OnWindowMessage(nint hwnd, int message, nint wParam, nint lParam, ref bool handled)
		{
			if (_disposed || message != WmMouseMove)
			{
				return 0;
			}

			if (!_canForwardInput())
			{
				return 0;
			}

			// WM_MOUSEMOVE의 하위 16비트와 상위 16비트는 부호 있는 좌표다.
			long position = lParam.ToInt64();

			int x = unchecked((short)(position & 0xFFFF));
			int y = unchecked((short)((position >> 16) & 0xFFFF));

			_host.QueueMouseMove(x, y);

			// 영상 창의 기존 메시지 처리는 유지한다.
			return 0;
		}

		public void Dispose()
		{
			if (_disposed)
			{
				return;
			}

			_host.MessageHook -= OnWindowMessage;
			_disposed = true;
		}
	}
}
