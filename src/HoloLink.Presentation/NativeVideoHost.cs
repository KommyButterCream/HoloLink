using System.Runtime.InteropServices;
using System.Windows.Interop;
using HoloLink.Managed;
using System.Windows.Threading;

namespace HoloLink.Presentation;

public sealed class NativeVideoHost : HwndHost
{
    private NativePreviewSession? _preview;

    private readonly DispatcherTimer _captureTimer;

    public PreviewCaptureState CaptureState { get; private set; } = PreviewCaptureState.Idle;

    public event EventHandler? CaptureStateChanged;

    public NativeVideoHost()
    {
        _captureTimer = new DispatcherTimer(
            DispatcherPriority.Background,
            Dispatcher)
        {
            Interval = TimeSpan.FromMilliseconds(16)
        };

        _captureTimer.Tick += OnCaptureTick;
    }

    public void StartCapture(uint outputIndex = 0, uint targetFps = 60)
    {
        VerifyAccess();

        GetPreview().StartCapture(outputIndex, targetFps);

        _captureTimer.Start();
        SetCaptureState(PreviewCaptureState.Starting);
    }

    public async Task StopCaptureAsync()
    {
        VerifyAccess();

        if (_preview is null)
        {
            return;
        }

        _preview.StopCapture();

        while (_preview is not null)
        {
            PreviewCaptureState state = _preview.PumpCapture();
            if (state is PreviewCaptureState.Idle or PreviewCaptureState.Faulted)
            {
                // 이벤트에서 새 실행을 시작해도 새 타이머를 끄지 않는다.
                _captureTimer.Stop();
                SetCaptureState(state);
                return;
            }

            SetCaptureState(state);

            // UI 메시지 처리를 계속 허용하면서 종료 단계를 진행한다.
            await Task.Delay(16);
        }
    }

    private void OnCaptureTick(object? sender, EventArgs e)
    {
        if (_preview is null)
        {
            _captureTimer.Stop();
            return;
        }

        PreviewCaptureState state = _preview.PumpCapture();
        if (state is PreviewCaptureState.Idle or PreviewCaptureState.Faulted)
        {
            _captureTimer.Stop();
        }

        SetCaptureState(state);
    }

    private void SetCaptureState(PreviewCaptureState state)
    {
        if (CaptureState == state)
        {
            return;
        }

        CaptureState = state;
        CaptureStateChanged?.Invoke(this, EventArgs.Empty);
    }

    protected override HandleRef BuildWindowCore(HandleRef hwndParent)
    {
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
            _captureTimer.Stop();
            return;
        }

        // 정지 완료 전 해제는 실패하며 이 경우 타이머와 객체를 유지한다.
        _preview.Dispose();

        _captureTimer.Stop();
        _preview = null;
    }
}
