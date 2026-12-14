using System.Runtime.InteropServices;
using HoloLink.Managed.Interop;

namespace HoloLink.Managed;

public enum PreviewCaptureState : uint
{
    Idle,
    Starting,
    Running,
    Stopping,
    Faulted
}

// 생성한 UI 스레드에서 사용하고 부모 HWND가 파괴되기 전에 Dispose한다.
public sealed class NativePreviewSession : IDisposable
{
    private readonly int _ownerThreadId = Environment.CurrentManagedThreadId;

    private readonly AutoResetEvent _changed = new(false);
    private readonly RegisteredWaitHandle _registration;
    public event EventHandler? CaptureEvent;

    private nint _handle;
    private nint _window;

    public NativePreviewSession(nint parent, int width, int height)
    {
        RuntimeCompatibility.EnsureCompatible();

        // 대기 스레드는 UI에 알림만 전달하고 세션 API를 호출하지 않는다.
        try
        {
            _registration = ThreadPool.RegisterWaitForSingleObject(
                _changed, (_, _) => CaptureEvent?.Invoke(this, EventArgs.Empty),
                null, Timeout.Infinite, false);

            int result = NativeMethods.PreviewCreate(
                parent, _changed.SafeWaitHandle, width, height, out _handle, out _window);

            ThrowIfFailed(result, "미리보기 생성");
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

    public void Resize(int width, int height)
    {
        VerifyAccessAndLifetime();

        int result = NativeMethods.PreviewResize(
            _handle,
            width,
            height);

        ThrowIfFailed(result, "미리보기 크기 변경");
    }

    public void Fit()
    {
        VerifyAccessAndLifetime();

        int result = NativeMethods.PreviewFit(_handle);

        ThrowIfFailed(result, "화면 맞춤");
    }

    public int GetLastResult()
    {
        VerifyAccessAndLifetime();

        int queryResult = NativeMethods.PreviewGetLastResult(
            _handle,
            out int result);

        ThrowIfFailed(queryResult, "미리보기 상태 조회");

        return result;
    }

    public void Dispose()
    {
        if (_handle == 0)
        {
            return;
        }

        VerifyAccessAndLifetime();

        int result = NativeMethods.PreviewDestroy(_handle);

        ThrowIfFailed(result, "미리보기 해제");

        _registration.Unregister(null);
        _changed.Dispose();
        _handle = 0;
        _window = 0;
    }

    public void StartCapture(uint outputIndex, uint targetFps)
    {
        VerifyAccessAndLifetime();

        int result = NativeMethods.PreviewStartCapture(
            _handle,
            outputIndex,
            targetFps);

        ThrowIfFailed(result, "캡처 시작 요청");
    }

    public void StartSharing(uint outputIndex, uint targetFps, string bindAddress, ushort port)
    {
        VerifyAccessAndLifetime();

        ArgumentException.ThrowIfNullOrWhiteSpace(bindAddress);

        if (bindAddress.Contains('\0'))
        {
            throw new ArgumentException(
                "IP 주소에 잘못된 문자가 포함되어 있습니다.",
                nameof(bindAddress));
        }

        if (port == 0)
        {
            throw new ArgumentOutOfRangeException(nameof(port));
        }

        int result = NativeMethods.PreviewStartSharing(
            _handle,
            outputIndex,
            targetFps,
            bindAddress,
            port);

        ThrowIfFailed(result, "화면 공유 시작 요청");
    }

    public uint GetClientCount()
    {
        VerifyAccessAndLifetime();

        int result = NativeMethods.PreviewGetClientCount(_handle, out uint clientCount);

        ThrowIfFailed(result, "연결 수 조회");

        return clientCount;
    }

    public void StopCapture()
    {
        VerifyAccessAndLifetime();

        int result = NativeMethods.PreviewStopCapture(_handle);

        ThrowIfFailed(result, "캡처 정지 요청");
    }

    public PreviewCaptureState ProcessCaptureEvent()
    {
        VerifyAccessAndLifetime();

        int result = NativeMethods.PreviewProcessCaptureEvent(
            _handle,
            out PreviewCaptureState state);

        ThrowIfFailed(result, "캡처 처리");

        return state;
    }

    private void VerifyAccessAndLifetime()
    {
        if (Environment.CurrentManagedThreadId != _ownerThreadId)
        {
            throw new InvalidOperationException(
              "미리보기는 생성한 UI 스레드에서만 사용할 수 있습니다.");
        }

        if (_handle == 0)
        {
            throw new ObjectDisposedException(nameof(NativePreviewSession));
        }
    }

    private static void ThrowIfFailed(int result, string operation)
    {
        // HRESULT는 음수일 때 실패이며 원래 코드를 예외에 유지한다.
        if (result < 0)
        {
            throw new COMException(
                $"{operation}에 실패했습니다. HRESULT: 0x{result:X8}",
                result);
        }
    }
}