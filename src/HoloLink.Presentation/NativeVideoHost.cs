using System.Runtime.InteropServices;
using System.Windows.Interop;
using HoloLink.Managed;

namespace HoloLink.Presentation;

public sealed class NativeVideoHost : HwndHost
{
    private NativePreviewSession? _preview;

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
            return;
        }

        _preview.Dispose();
        _preview = null;
    }
}