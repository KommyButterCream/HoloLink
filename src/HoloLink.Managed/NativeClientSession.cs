using System.Runtime.InteropServices;
using HoloLink.Managed.Interop;

namespace HoloLink.Managed;

// HoloLinkConnectionState와 값과 순서를 동일하게 유지한다.
public enum ClientConnectionState : uint
{
    Idle,
    Connecting,
    Connected,
    Disconnecting,
    Faulted
}

// 네이티브 Protocol 열거형의 숫자와 일치시킨다.
public enum RemoteMouseButton : byte
{
	Left = 1,
	Right = 2,
	Middle = 3,
	X1 = 4,
	X2 = 5
}

public enum RemoteButtonAction : byte
{
	Down = 1,
	Up = 2
}

public enum RemoteWheelDirection : byte
{
	Vertical = 1,
	Horizontal = 2
}

// 네이티브 Protocol의 KeyboardFlag 값과 일치해야 한다.
[Flags]
public enum RemoteKeyboardFlags : byte
{
	None = 0,
	Extended = 0x01,
	Repeat = 0x02
}

public sealed class NativeClientSession : IDisposable
{
	private const int ReleaseAllQueued = 0x20040001;
	private readonly int _ownerThreadId = Environment.CurrentManagedThreadId; // 생성 스레드 관리
    private readonly AutoResetEvent _changed = new(false); // Windows Event 관리
    private readonly RegisteredWaitHandle _registration; // 이벤트 대기 등록 관리

    private nint _handle; // C++ ClientSession 핸들
    private nint _window; // ImageView HWND

    public event EventHandler? ConnectionEvent; // C# 이벤트

    public NativeClientSession(nint parent, int width, int height)
    {
        try
        {
            RuntimeCompatibility.EnsureCompatible();

            // 대기 콜백은 UI에 알림만 전달한다. 세션 API는 생성 스레드 전용이다.
            _registration = ThreadPool.RegisterWaitForSingleObject(
                _changed, (_, _) => ConnectionEvent?.Invoke(this, EventArgs.Empty),
                null, Timeout.Infinite, false);

            int result = NativeMethods.ClientCreate(
                parent, _changed.SafeWaitHandle, width, height, out _handle, out _window);

            ThrowIfFailed(result, "클라이언트 세션 생성");
        }
        catch
        {
            _registration?.Unregister(null);
            _changed.Dispose();
            throw;
        }
    }

    // 빌린 HWND 이며 호출자가 직접 DestroyWindow를 호출하면 안된다.
    public nint WindowHandle
    {
        get
        {
            VerifyAccessAndLifetime();

            return _window;
        }
    }

    public void Fit()
    {
        VerifyAccessAndLifetime();

        int result = NativeMethods.ClientFit(_handle);

        ThrowIfFailed(result, "화면 맞춤");
    }

	public bool QueueMouseMove(int x, int y)
	{
		VerifyAccessAndLifetime();

		int result = NativeMethods.ClientQueueMouseMove(_handle, x, y);

		ThrowIfFailed(result, "마우스 이동 등록");

		return result == 0;
	}

	public bool QueueMouseButton(int x, int y, RemoteMouseButton button, RemoteButtonAction action)
	{
		return QueueMouseButton(x, y, button, action, out _);
	}

	public bool QueueMouseButton(
		int x,
		int y,
		RemoteMouseButton button,
		RemoteButtonAction action,
		out bool releaseAllQueued)
	{
		VerifyAccessAndLifetime();

		int result = NativeMethods.ClientQueueMouseButton(_handle, x, y, (byte)button, (byte)action);

		ThrowIfFailed(result, "마우스 버튼 등록");
		releaseAllQueued = result == ReleaseAllQueued;

		return result == 0 || releaseAllQueued;
	}

	public bool QueueMouseWheel(int x, int y, RemoteWheelDirection direction, short delta)
	{
		VerifyAccessAndLifetime();

		int result = NativeMethods.ClientQueueMouseWheel(_handle, x, y, (byte)direction, delta);

		ThrowIfFailed(result, "마우스 휠 등록");

		return result == 0;
	}
	public bool QueueKeyboard(
		ushort scanCode,
		RemoteButtonAction action,
		RemoteKeyboardFlags keyFlags,
		out bool releaseAllQueued)
	{
		VerifyAccessAndLifetime();

		int result = NativeMethods.ClientQueueKeyboard(_handle, scanCode, (byte)action, (byte)keyFlags);

		ThrowIfFailed(result, "키보드 입력 등록");
		releaseAllQueued = result == ReleaseAllQueued;

		return result == 0 || releaseAllQueued;
	}

	public bool QueueReleaseAll()
	{
		VerifyAccessAndLifetime();

		int result = NativeMethods.ClientQueueReleaseAll(_handle);

		ThrowIfFailed(result, "입력 해제 등록");

		return result == 0;
	}

	public void Connect(string serverAddress, ushort port)
    {
        VerifyAccessAndLifetime();

        ArgumentException.ThrowIfNullOrWhiteSpace(serverAddress);

        if (serverAddress.Contains('\0'))
        {
            throw new ArgumentException("잘못된 서버 주소입니다.", nameof(serverAddress));
        }

        if (port == 0)
        {
            throw new ArgumentOutOfRangeException(nameof(port));
        }

        int result = NativeMethods.ClientConnect(_handle, serverAddress, port);

        ThrowIfFailed(result, "서버 연결 요청");
    }

    public void Disconnect()
    {
        VerifyAccessAndLifetime();

        ThrowIfFailed(NativeMethods.ClientDisconnect(_handle), "연결 종료 요청");
    }

    public ClientConnectionState ProcessConnectionEvent()
    {
        VerifyAccessAndLifetime();

        int result = NativeMethods.ClientProcessConnectionEvent(_handle, out var state);

        ThrowIfFailed(result, "연결 상태 조회");

        return state;
    }

    public ClientStatistics? GetStatistics()
    {
        VerifyAccessAndLifetime();

        const int S_FALSE = 1;
        int result = NativeMethods.ClientGetStatistics(_handle, out var data);
        ThrowIfFailed(result, "수신 통계 조회");

        // 연결 상태 알림과 통계 조회 사이에 연결이 종료될 수 있다.
        if (result == S_FALSE)
        {
            // 통계 정보가 없으면 null 반환
            return null;
        }

        return new ClientStatistics(
            data.Width,
            data.Height,
            data.TargetFps,
            (VideoCodec)data.Codec,
            data.HasRates != 0 ? data.PresentedFps : null,
            data.HasRates != 0 ? data.ReceivedMbps : null,
            data.HasRoundTripTime != 0 ? data.RoundTripTimeUs / 1000.0 : null);
    }

    public int GetLastResult()
    {
        VerifyAccessAndLifetime();

        int queryResult = NativeMethods.ClientGetLastResult(_handle, out int result);

        ThrowIfFailed(queryResult, "연결 오류 조회");

        return result;
    }

    public SessionError GetErrorInfo()
    {
        VerifyAccessAndLifetime();

        ThrowIfFailed(NativeMethods.ClientGetErrorInfo(_handle, out var info), "세션 오류 조회");

        return info.Copy();
    }

    public int GetRenderResult()
    {
        VerifyAccessAndLifetime();

        int queryResult = NativeMethods.ClientGetRenderResult(_handle, out int result);

        ThrowIfFailed(queryResult, "렌더 오류 조회");

        return result;
    }

    public void Dispose()
    {
        if (_handle == 0)
        {
            return;
        }

        VerifyAccessAndLifetime();

        // 네이티브 세션이 빌린 이벤트는 Destroy가 성공한 뒤 해제한다.
        ThrowIfFailed(NativeMethods.ClientDestroy(_handle), "클라이언트 세션 해제");

        _handle = 0;
        _window = 0;
        _registration.Unregister(null);
        ConnectionEvent = null;
        _changed.Dispose();
    }

    private void VerifyAccessAndLifetime()
    {
        if (_ownerThreadId != Environment.CurrentManagedThreadId)
        {
            throw new InvalidOperationException(
                "클라이언트 세션은 생성한 UI 스레드에서 호출해야 합니다.");
        }

        ObjectDisposedException.ThrowIf(_handle == 0, this);
    }

    private static void ThrowIfFailed(int result, string operation)
    {
        if (result < 0)
        {
            throw new COMException($"{operation} 실패 (0x{result:X8})", result);
        }
    }
}
