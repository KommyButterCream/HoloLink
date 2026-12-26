using System.Runtime.InteropServices;
using System.Windows.Interop;
using HoloLink.Managed;

namespace HoloLink.Presentation;

public enum VideoHostRole
{
    Server,
    Client
}

public sealed class NativeVideoHost : HwndHost
{
    private readonly VideoHostRole _role;
    private NativeServerSession? _server;
    private NativeClientSession? _client;

    public NativeVideoHost() : this(VideoHostRole.Server)
    {
    }

    public NativeVideoHost(VideoHostRole role)
    {
        _role = role;
    }

    public event EventHandler? ConnectionChanged;

    //////////////////////////////////
    // ---------- Client ---------- //
    //////////////////////////////////

    public void Connect(string address, ushort port)
    {
        GetClient().Connect(address, port);
    }

    public void Disconnect()
    {
        GetClient().Disconnect();
    }

    public ClientConnectionState ProcessConnectionEvent()
    {
        return GetClient().ProcessConnectionEvent();
    }

    public ClientStatistics? GetClientStatistics()
    {
        return GetClient().GetStatistics();
    }

	public bool QueueMouseMove(int x, int y)
	{
		return GetClient().QueueMouseMove(x, y);
	}

	public bool QueueMouseButton(int x, int y, RemoteMouseButton button, RemoteButtonAction action)
	{
		return GetClient().QueueMouseButton(x, y, button, action);
	}

	public bool QueueMouseButton(
		int x,
		int y,
		RemoteMouseButton button,
		RemoteButtonAction action,
		out bool releaseAllQueued)
	{
		return GetClient().QueueMouseButton(x, y, button, action, out releaseAllQueued);
	}

	public bool QueueMouseWheel(int x, int y, RemoteWheelDirection direction, short delta)
	{
		return GetClient().QueueMouseWheel(x, y, direction, delta);
	}

	public bool QueueKeyboard(
		ushort scanCode,
		RemoteButtonAction action,
		RemoteKeyboardFlags keyFlags,
		out bool releaseAllQueued)
	{
		return GetClient().QueueKeyboard(scanCode, action, keyFlags, out releaseAllQueued);
	}

	public bool QueueReleaseAll()
	{
		return GetClient().QueueReleaseAll();
	}

	private NativeClientSession GetClient()
    {
        VerifyAccess();

        return _client ?? throw new InvalidOperationException("클라이언트 영상 창이 준비되지 않았습니다.");
    }

    private void OnConnectionEvent(object? sender, EventArgs e)
    {
        // 세션 해제 전에 예약된 알림이 새 세션에 전달되지 않도록 한다.
        _ = Dispatcher.InvokeAsync(() =>
        {
            if (_client is not null && ReferenceEquals(sender, _client))
            {
                ConnectionChanged?.Invoke(this, EventArgs.Empty);
            }
        });
    }

    //////////////////////////////////
    // ---------- Server ---------- //
    //////////////////////////////////

    private TaskCompletionSource? _stopCompletion;

    public ServerCaptureState CaptureState { get; private set; } = ServerCaptureState.Idle;

    public uint ClientCount { get; private set; }
    public event EventHandler? CaptureStateChanged;

    public event Action<IReadOnlyList<ServerActivity>, uint>? ActivitiesReceived;

    public IReadOnlyList<ConnectedDevice> GetConnectedDevices()
    {
        VerifyAccess();

        return GetServer().GetConnectedDevices();
    }

    public bool DisconnectDevice(DeviceConnectionId id)
    {
        VerifyAccess();

        return GetServer().DisconnectDevice(id);
    }

    public IReadOnlyList<ServerDisplay> GetDisplays()
    {
        VerifyAccess();

        return GetServer().GetDisplays();
    }

    public void StartSharing(ServerShareSettings settings)
    {
        VerifyAccess();

        GetServer().StartSharing(settings);

        SetCaptureState(ServerCaptureState.Starting, 0);
    }

    public Task StopSharingAsync()
    {
        VerifyAccess();

        if (_stopCompletion is not null)
        {
            return _stopCompletion.Task;
        }

        if (_server is null || CaptureState is ServerCaptureState.Idle or ServerCaptureState.Faulted)
        {
            return Task.CompletedTask;
        }

        _server.StopSharing();

        var completion = new TaskCompletionSource(TaskCreationOptions.RunContinuationsAsynchronously);
        _stopCompletion = completion;

        SetCaptureState(ServerCaptureState.Stopping, ClientCount);

        return completion.Task;
    }

    private void OnCaptureEvent(object? sender, EventArgs e)
    {
        // WPF UI 스레드의 Dispatcher 에게 람다식을 큐에 등록하여 처리를 맡긴다.
        // ProcessCaptureEvent 는 UI 스레드에서 처리되도록 제한 되어 있다.
        _ = Dispatcher.InvokeAsync(() =>
        {
            // 이미 해제되거나 교체된 세션의 알림은 무시한다.
            if (_server is null || !ReferenceEquals(sender, _server))
            {
                return;
            }

            var state = _server.ProcessCaptureEvent();
            uint clientCount = state is ServerCaptureState.Idle or ServerCaptureState.Faulted
                               ? 0U : _server.GetClientCount();

            if (state is ServerCaptureState.Idle or ServerCaptureState.Faulted)
            {
                _stopCompletion?.TrySetResult();
                _stopCompletion = null;
            }

            // 연결 수가 이전과 같아도 접속과 종료 기록은 남아 있을 수 있다.
            var receive = ActivitiesReceived;

            if (receive is not null)
            {
                try
                {
                    var entries = _server.DrainActivities(out uint dropped);

                    if (entries.Length != 0 || dropped != 0)
                    {
                        receive(entries, dropped);
                    }
                }
                catch (COMException error)
                {
                    System.Diagnostics.Trace.TraceWarning("활동 기록 조회 실패 (0x{0:X8})", error.HResult);
                }
            }

            SetCaptureState(state, clientCount);
        });
    }

    private void SetCaptureState(ServerCaptureState state, uint clientCount)
    {
        if (CaptureState == state && ClientCount == clientCount && state != ServerCaptureState.Faulted)
        {
            return;
        }

        CaptureState = state;
        ClientCount = clientCount;

        CaptureStateChanged?.Invoke(this, EventArgs.Empty);
    }

    /////////////////////////////////////////////
    // ---------- Common & Override ---------- //
    /////////////////////////////////////////////

    protected override HandleRef BuildWindowCore(HandleRef hwndParent)
    {
        // 컨트롤이 Native HWND에 연결될 때 WPF 에서 호출.
        // HWND 생성과 Runtime 객체 생성은 WPF UI 스레드에서 수행
        VerifyAccess();

        if (_server is not null || _client is not null)
        {
            throw new InvalidOperationException(
             "영상 창이 이미 생성되어 있습니다.");
        }

        try
        {
            if (_role == VideoHostRole.Client)
            {
                _client = new NativeClientSession(hwndParent.Handle, 1, 1);
                _client.ConnectionEvent += OnConnectionEvent;

                // 구독 전에 도착한 알림은 창의 Loaded에서 현재 상태를 조회해 보완한다.
                return new HandleRef(this, _client.WindowHandle);
            }
            else if (_role == VideoHostRole.Server)
            {
                // 최초 레이아웃 전에는 임시 크기로 생성, 실제 배치는 WPF에 맡긴다.
                _server = new NativeServerSession(
                hwndParent.Handle,
                1,
                1);

                // ServerSession 에서 변경 사항에 대한 알림을 수신하여 처리하는 이벤트 핸들러 등록
                _server.CaptureEvent += OnCaptureEvent;

                // UI 스레드에서 등록 직후의 현재 상태를 한 번 직접 확인
                OnCaptureEvent(_server, EventArgs.Empty);

                return new HandleRef(this, _server.WindowHandle);
            }
            else
            {
                throw new InvalidOperationException("Role 이 선택되지 않았습니다.");
            }
        }
        catch
        {
            // 생성 후 반환 준비 과정에서 실패한 경우에도 소유 객체를 정리한다.
            ReleaseSession();
            throw;
        }
    }

    protected override void DestroyWindowCore(HandleRef hwnd)
    {
        // HWND 를 직접 파괴하지 않고 소유자인 Runtime을 통해 정리
        VerifyAccess();
        ReleaseSession();
    }

    protected override void Dispose(bool disposing)
    {
        if (disposing)
        {
            VerifyAccess();

            ReleaseSession();
        }

        base.Dispose(disposing);
    }

    //////////////////////////////////
    // ---------- Common ---------- //
    //////////////////////////////////
    public void FitClientVideo() => GetClient().Fit();

    public SessionError GetErrorInfo() =>
        _role == VideoHostRole.Client ? GetClient().GetErrorInfo() : GetServer().GetErrorInfo();

    public int GetRenderResult()
    {
        return _role == VideoHostRole.Client
            ? GetClient().GetRenderResult()
            : GetServer().GetRenderResult();
    }

    public int GetLastResult()
    {
        return _role == VideoHostRole.Client
            ? GetClient().GetLastResult()
            : GetServer().GetLastResult();
    }

    private NativeServerSession GetServer()
    {
        VerifyAccess();

        return _server ?? throw new InvalidOperationException(
                "영상 창이 생성되지 않았거나 이미 해제되었습니다.");
    }

    private void ReleaseSession()
    {
        if (_client is not null)
        {
            // 해제 실패 시 알림 구독과 세션 참조를 유지한다.
            _client.Dispose();
            _client.ConnectionEvent -= OnConnectionEvent;
            _client = null;
        }

        if (_server is null)
        {
            return;
        }

        // 정지 완료 전 해제는 실패하며 이 경우 상태 알림 구독을 유지한다.
        _server.Dispose();

        _server.CaptureEvent -= OnCaptureEvent;
        _server = null;
    }
}
