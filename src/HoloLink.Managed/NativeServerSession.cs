using System.Runtime.InteropServices;
using System.Text;
using HoloLink.Managed.Interop;

namespace HoloLink.Managed;

public enum ServerCaptureState : uint
{
    Idle,
    Starting,
    Running,
    Stopping,
    Faulted
}

// 생성한 UI 스레드에서 사용하고 부모 HWND가 파괴되기 전에 Dispose한다.
public sealed class NativeServerSession : IDisposable
{
    private readonly int _ownerThreadId = Environment.CurrentManagedThreadId; // 생성 스레드 관리

    private readonly AutoResetEvent _changed = new(false); // Windows Event 관리
    private readonly RegisteredWaitHandle _registration; // 이벤트 대기 등록 관리
    public event EventHandler? CaptureEvent; // C# 상위 계층에 상태 변경 통보

    private nint _handle; // C++ ServerSession 핸들
    private nint _window; // ImageView HWND

    public NativeServerSession(nint parent, int width, int height)
    {
        try
        {
            RuntimeCompatibility.EnsureCompatible();

            // 대기 스레드는 UI에 알림만 전달하고 세션 API를 호출하지 않는다.
            _registration = ThreadPool.RegisterWaitForSingleObject(
                _changed, (_, _) => CaptureEvent?.Invoke(this, EventArgs.Empty),
                null, Timeout.Infinite, false);

            int result = NativeMethods.ServerCreate(
                parent, _changed.SafeWaitHandle, width, height, out _handle, out _window);

            ThrowIfFailed(result, "서버 세션 생성");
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

    public int GetLastResult()
    {
        VerifyAccessAndLifetime();

        int queryResult = NativeMethods.ServerGetLastResult(_handle, out int result);

        ThrowIfFailed(queryResult, "공유 오류 조회");

        return result;
    }

    public SessionError GetErrorInfo()
    {
        VerifyAccessAndLifetime();
        ThrowIfFailed(NativeMethods.ServerGetErrorInfo(_handle, out var info), "세션 오류 조회");
        return info.Copy();
    }

    public int GetRenderResult()
    {
        VerifyAccessAndLifetime();

        int queryResult = NativeMethods.ServerGetRenderResult(_handle, out int result);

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
        ThrowIfFailed(NativeMethods.ServerDestroy(_handle), "서버 세션 해제");

        _handle = 0;
        _window = 0;
        _registration.Unregister(null);
        CaptureEvent = null;
        _changed.Dispose();
    }

    public unsafe IReadOnlyList<ServerDisplay> GetDisplays()
    {
        VerifyAccessAndLifetime();

        // 0x8007007A는 Win32의 ERROR_INSUFFICIENT_BUFFER를 HRESULT로 변환한 값
        const int insufficientBuffer = unchecked((int)0x8007007A);
        int result = NativeMethods.ServerGetDisplays(_handle, null, 0, out uint count);
        ThrowIfFailed(result, "디스플레이 수 조회");

        // 모니터의 연결 상태가 변경될 수 있기 때문에 최대 3회 반복
        for (int attempt = 0; attempt < 3; ++attempt)
        {
            if (count == 0)
            {
                return Array.Empty<ServerDisplay>();
            }

            var buffer = new NativeDisplayInfo[checked((int)count)];
            fixed (NativeDisplayInfo* displays = buffer)
            {
                result = NativeMethods.ServerGetDisplays(_handle, displays, (uint)buffer.Length, out count);
            }

            // 두 호출 사이에 모니터가 추가되면 새로 받은 개수로 다시 할당한다.
            if (result == insufficientBuffer)
            {
                continue;
            }

            ThrowIfFailed(result, "디스플레이 목록 조회");
            var items = new ServerDisplay[checked((int)count)];
            for (int i = 0; i < items.Length; ++i)
            {
                items[i] = new ServerDisplay(buffer[i]);
            }

            return items;
        }

        throw new InvalidOperationException("디스플레이 구성이 변경되었습니다. 다시 조회해 주세요.");
    }

    public unsafe void StartSharing(ServerShareSettings settings)
    {
        VerifyAccessAndLifetime();
        ArgumentNullException.ThrowIfNull(settings);
        ArgumentNullException.ThrowIfNull(settings.Display);
        ArgumentException.ThrowIfNullOrWhiteSpace(settings.BindAddress);

        if (settings.BindAddress.Contains('\0'))
        {
            throw new ArgumentException(
                "IP 주소에 잘못된 문자가 포함되어 있습니다.",
                nameof(settings));
        }

        if (settings.Port == 0 || 
            settings.TargetFps is < 1 or > 240 ||
            settings.BitrateMbps is < 4 or > 100)
        {
            throw new ArgumentOutOfRangeException(nameof(settings), "포트, FPS 또는 비트레이트 범위를 확인해 주세요.");
        }

        // Runtime이 호출 중 주소를 복사하므로 반환 후에는 배열을 고정할 필요가 없다.
        byte[] address = Encoding.UTF8.GetBytes(settings.BindAddress + '\0');
        fixed (byte* bindAddress = address)
        {
            var config = new NativeServerConfig
            {
                Display = settings.Display.Snapshot,
                TargetFps = settings.TargetFps,
                BitrateBps = checked(settings.BitrateMbps * 1_000_000U),
                BindAddress = bindAddress,
                Port = settings.Port
            };

            int result = NativeMethods.ServerStartSharing(_handle, &config);
            ThrowIfFailed(result, "화면 공유 시작 요청");
        }
    }

    public unsafe IReadOnlyList<ConnectedDevice> GetConnectedDevices()
    {
        VerifyAccessAndLifetime();

        // 0x8007007A는 Win32의 ERROR_INSUFFICIENT_BUFFER를 HRESULT로 변환한 값
        // 현재 서버의 최대 연결 수까지는 한 번의 호출로 조회한다.
        const int insufficientBuffer = unchecked((int)0x8007007A);
        NativeConnectedDevice* buffer = stackalloc NativeConnectedDevice[8];
        int result = NativeMethods.ServerGetConnectedDevices(_handle, buffer, 8, out uint count);
        if (result != insufficientBuffer)
        {
            ThrowIfFailed(result, "연결된 기기 조회");

            return ConvertDevices(new ReadOnlySpan<NativeConnectedDevice>(buffer, checked((int)count)));
        }

        // 현재 접속 수 ≤ 8 -> stackalloc 사용
        // 현재 접속 수 > 8 -> 필요한 크기의 Managed 배열 생성 후 재조회

        // 향후 서버 연결 한도가 늘어나면 필요한 크기로 다시 조회한다.
        for (int attempt = 0; attempt < 3; ++attempt)
        {
            var expanded = new NativeConnectedDevice[checked((int)count)];
            fixed (NativeConnectedDevice* devices = expanded)
            {
                result = NativeMethods.ServerGetConnectedDevices(_handle, devices, (uint)expanded.Length, out count);
            }

            if (result != insufficientBuffer)
            {
                ThrowIfFailed(result, "연결된 기기 조회");

                return ConvertDevices(expanded.AsSpan(0, checked((int)count)));
            }
        }

        throw new InvalidOperationException("연결 목록이 변경되었습니다. 다시 조회해 주세요.");
    }

    private static IReadOnlyList<ConnectedDevice> ConvertDevices(ReadOnlySpan<NativeConnectedDevice> devices)
    {
        if (devices.IsEmpty)
        {
            return Array.Empty<ConnectedDevice>();
        }

        var items = new ConnectedDevice[devices.Length];
        for (int i = 0; i < items.Length; ++i)
        {
            items[i] = devices[i].ToManaged();
        }

        return items;
    }

    public unsafe ServerActivity[] DrainActivities(out uint dropped)
    {
        VerifyAccessAndLifetime();

        const int capacity = 64;
        NativeServerActivity* buffer = stackalloc NativeServerActivity[capacity];
        int result = NativeMethods.ServerDrainActivities(_handle, buffer, capacity, out uint count, out dropped);
       
        ThrowIfFailed(result, "활동 기록 조회");
      
        if (count == 0)
        {
            return [];
        }

        var entries = new ServerActivity[count];
        for (int i = 0; i < entries.Length; ++i)
        {
            entries[i] = buffer[i].ToManaged();
        }
     
        return entries;
    }

    public bool DisconnectDevice(DeviceConnectionId id)
    {
        VerifyAccessAndLifetime();
      
        int result = NativeMethods.ServerDisconnectDevice(_handle, id.Epoch, id.Index, id.Generation);
        ThrowIfFailed(result, "기기 연결 해제");
      
        return result == 0;
    }

    public uint GetClientCount()
    {
        VerifyAccessAndLifetime();

        int result = NativeMethods.ServerGetClientCount(_handle, out uint clientCount);

        ThrowIfFailed(result, "연결 수 조회");

        return clientCount;
    }

    public void StopSharing()
    {
        VerifyAccessAndLifetime();

        int result = NativeMethods.ServerStopSharing(_handle);

        ThrowIfFailed(result, "화면 공유 중지 요청");
    }

    public ServerCaptureState ProcessCaptureEvent()
    {
        VerifyAccessAndLifetime();

        int result = NativeMethods.ServerProcessCaptureEvent(
            _handle,
            out ServerCaptureState state);

        ThrowIfFailed(result, "캡처 처리");

        return state;
    }

    private void VerifyAccessAndLifetime()
    {
        if (_ownerThreadId != Environment.CurrentManagedThreadId)
        {
            throw new InvalidOperationException(
                "서버 세션은 생성한 UI 스레드에서 호출해야 합니다.");
        }

        ObjectDisposedException.ThrowIf(_handle == 0, this);
    }

    private static void ThrowIfFailed(int result, string operation)
    {
        // HRESULT는 음수일 때 실패이며 원래 코드를 예외에 유지한다.
        if (result < 0)
        {
            throw new COMException($"{operation} 실패 (0x{result:X8})", result);
        }
    }
}
