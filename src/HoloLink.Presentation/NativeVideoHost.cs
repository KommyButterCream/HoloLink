using System.Runtime.InteropServices;
using System.Windows.Interop;
using HoloLink.Managed;


namespace HoloLink.Presentation;

public sealed class NativeVideoHost : HwndHost
{
    private NativePreviewSession? _preview;

    private TaskCompletionSource? _stopCompletion;

    public PreviewCaptureState CaptureState { get; private set; } = PreviewCaptureState.Idle;

    public uint ClientCount { get; private set; }
    public event EventHandler? CaptureStateChanged;

    public void StartCapture(uint outputIndex = 0, uint targetFps = 60)
    {
        VerifyAccess();
        GetPreview().StartCapture(outputIndex, targetFps);
        SetCaptureState(PreviewCaptureState.Starting, 0);
    }

    public void StartSharing(string bindAddress, ushort port, uint outputIndex = 0, uint targetFps = 60)
    {
        VerifyAccess();

        GetPreview().StartSharing(outputIndex, targetFps, bindAddress, port);

        SetCaptureState(PreviewCaptureState.Starting, 0);
    }

    public Task StopCaptureAsync()
    {
        VerifyAccess();

        if (_stopCompletion is not null)
        {
            return _stopCompletion.Task;
        }

        if (_preview is null || CaptureState is PreviewCaptureState.Idle or PreviewCaptureState.Faulted)
        {
            return Task.CompletedTask;
        }

        _preview.StopCapture();

        var completion = new TaskCompletionSource(TaskCreationOptions.RunContinuationsAsynchronously);
        _stopCompletion = completion;

        SetCaptureState(PreviewCaptureState.Stopping, ClientCount);

        return completion.Task;
    }

    private void OnCaptureEvent(object? sender, EventArgs e)
    {
        // WPF UI 스레드의 Dispatcher 에게 람다식을 큐에 등록하여 처리를 맡긴다.
        // ProcessCaptureEvent 는 UI 스레드에서 처리되도록 제한 되어 있다.
        _ = Dispatcher.InvokeAsync(() =>
        {
            // 이미 해제되거나 교체된 세션의 알림은 무시한다.
            if (_preview is null || !ReferenceEquals(sender, _preview))
            {
                return;
            }

            var state = _preview.ProcessCaptureEvent();
            uint clientCount = state is PreviewCaptureState.Idle or PreviewCaptureState.Faulted
                               ? 0U : _preview.GetClientCount();

            if (state is PreviewCaptureState.Idle or PreviewCaptureState.Faulted)
            {
                _stopCompletion?.TrySetResult();
                _stopCompletion = null;
            }

            SetCaptureState(state, clientCount);
        });
    }

    private void SetCaptureState(PreviewCaptureState state, uint clientCount)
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

        if (_preview is not null)
        {
            throw new InvalidOperationException(
             "영상 창이 이미 생성되어 있습니다.");
        }

        try
        {
            // 최초 레이아웃 전에는 임시 크기로 생성, 실제 배치는 WPF에 맡긴다.
            _preview = new NativePreviewSession(
                hwndParent.Handle,
                1,
                1);

            // PreviewSession 에서 변경 사항에 대한 알림을 수신하여 처리하는 이벤트 핸들러 등록
            _preview.CaptureEvent += OnCaptureEvent;

            // UI 스레드에서 등록 직후의 현재 상태를 한 번 직접 확인
            OnCaptureEvent(_preview, EventArgs.Empty);

            return new HandleRef(this, _preview.WindowHandle);
        }
        catch
        {
            // 생성 후 반환 준비 과정에서 실패한 경우에도 소유 객체를 정리한다.
            ReleasePreview();
            throw;
        }
    }

    protected override void DestroyWindowCore(HandleRef hwnd)
    {
        // HWND 를 직접 파괴하지 않고 소유자인 Runtime을 통해 정리
        VerifyAccess();
        ReleasePreview();
    }

    protected override void Dispose(bool disposing)
    {
        if (disposing)
        {
            VerifyAccess();

            ReleasePreview();
        }

        base.Dispose(disposing);
    }

    public void Fit()
    {
        GetPreview().Fit();
    }

    public int GetLastResult()
    {
        return GetPreview().GetLastResult();
    }

    private NativePreviewSession GetPreview()
    {
        VerifyAccess();

        return _preview ?? throw new InvalidOperationException(
                "영상 창이 생성되지 않았거나 이미 해제되었습니다.");
    }

    private void ReleasePreview()
    {
        if (_preview is null)
        {
            return;
        }

        // 정지 완료 전 해제는 실패하며 이 경우 상태 알림 구독을 유지한다.
        _preview.Dispose();

        _preview.CaptureEvent -= OnCaptureEvent;
        _preview = null;
    }
}
