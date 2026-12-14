using System.Runtime.InteropServices;
using System.Windows.Interop;
using HoloLink.Managed;


namespace HoloLink.Presentation;

public sealed class NativeVideoHost : HwndHost
{
    private NativeServerSession? _server;

    private TaskCompletionSource? _stopCompletion;

    public ServerCaptureState CaptureState { get; private set; } = ServerCaptureState.Idle;

    public uint ClientCount { get; private set; }
    public event EventHandler? CaptureStateChanged;

    public void StartCapture(uint outputIndex = 0, uint targetFps = 60)
    {
        VerifyAccess();
        GetServer().StartCapture(outputIndex, targetFps);
        SetCaptureState(ServerCaptureState.Starting, 0);
    }

    public void StartSharing(string bindAddress, ushort port, uint outputIndex = 0, uint targetFps = 60)
    {
        VerifyAccess();

        GetServer().StartSharing(outputIndex, targetFps, bindAddress, port);

        SetCaptureState(ServerCaptureState.Starting, 0);
    }

    public Task StopCaptureAsync()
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

        _server.StopCapture();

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

            SetCaptureState(state, clientCount);
        });
    }

    private void SetCaptureState(ServerCaptureState state, uint clientCount)
    {
        if (CaptureState == state && ClientCount == clientCount)
        {
            return;
        }

        CaptureState = state;
        ClientCount = clientCount;

        CaptureStateChanged?.Invoke(this, EventArgs.Empty);
    }

    protected override HandleRef BuildWindowCore(HandleRef hwndParent)
    {
        // 컨트롤이 Native HWND에 연결될 때 WPF 에서 호출.
        // HWND 생성과 Runtime 객체 생성은 WPF UI 스레드에서 수행
        VerifyAccess();

        if (_server is not null)
        {
            throw new InvalidOperationException(
             "영상 창이 이미 생성되어 있습니다.");
        }

        try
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
        catch
        {
            // 생성 후 반환 준비 과정에서 실패한 경우에도 소유 객체를 정리한다.
            ReleaseServer();
            throw;
        }
    }

    protected override void DestroyWindowCore(HandleRef hwnd)
    {
        // HWND 를 직접 파괴하지 않고 소유자인 Runtime을 통해 정리
        VerifyAccess();
        ReleaseServer();
    }

    protected override void Dispose(bool disposing)
    {
        if (disposing)
        {
            VerifyAccess();

            ReleaseServer();
        }

        base.Dispose(disposing);
    }

    public void Fit()
    {
        GetServer().Fit();
    }

    public int GetLastResult()
    {
        return GetServer().GetLastResult();
    }

    private NativeServerSession GetServer()
    {
        VerifyAccess();

        return _server ?? throw new InvalidOperationException(
                "영상 창이 생성되지 않았거나 이미 해제되었습니다.");
    }

    private void ReleaseServer()
    {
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
