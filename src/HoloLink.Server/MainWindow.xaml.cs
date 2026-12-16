using System.ComponentModel;
using System.Windows;
using HoloLink.Managed;
using HoloLink.Presentation;
using HoloLink.Server.Models;
using HoloLink.Server.ViewModels;

namespace HoloLink.Server;

/// <summary>
/// 서버 영상 호스트의 수명과 ViewModel의 캡처 요청을 연결한다.
/// </summary>
public partial class MainWindow : Window
{
    private readonly ServerMainViewModel _viewModel;
    private NativeVideoHost? _videoHost;
    private bool _isClosing;
    private bool _closeCompleted;

    public MainWindow()
    {
        InitializeComponent();
        _viewModel = new ServerMainViewModel(StartSharing, StopCaptureAsync, Clipboard.SetText);
        DataContext = _viewModel;
        Loaded += OnLoaded;
    }

    private void OnLoaded(object sender, RoutedEventArgs e)
    {
        if (DesignerProperties.GetIsInDesignMode(this))
        {
            return;
        }

        if (_videoHost is not null)
        {
            return;
        }

        var host = new NativeVideoHost();
        _videoHost = host;
        host.Loaded += OnVideoHostLoaded;
        host.CaptureStateChanged += OnCaptureStateChanged;

        try
        {
            // 실제 HWND 생성은 호스트가 WPF 화면에 연결될 때 수행된다.
            // 이 시점에 NativeVideoHost::BuildWindowCore 가 호출된다.
            VideoContainer.Child = host;
        }
        catch (Exception error)
        {
            // 실패한 호스트도 보관하여 창 종료 경로에서 정리한다.
            _viewModel.SetReady(false);
            _viewModel.ReportError(error);
        }
    }

    private void OnVideoHostLoaded(object sender, RoutedEventArgs e)
    {
        if (!ReferenceEquals(sender, _videoHost))
        {
            return;
        }

        try
        {
            if (_videoHost is null || _videoHost.Handle == 0)
            {
                throw new InvalidOperationException("네이티브 영상 창이 생성되지 않았습니다.");
            }

            _viewModel.SetReady(true);
            SynchronizeCaptureState();
        }
        catch (Exception error)
        {
            _viewModel.SetReady(false);
            _viewModel.ReportError(error);
        }
    }

    private void OnCaptureStateChanged(object? sender, EventArgs e)
    {
        if (!ReferenceEquals(sender, _videoHost))
        {
            return;
        }

        try
        {
            SynchronizeCaptureState();
        }
        catch (Exception error)
        {
            _viewModel.SetReady(false);
            _viewModel.ReportError(error);
        }
    }

    private void SynchronizeCaptureState()
    {
        if (_videoHost is null)
        {
            return;
        }

        _viewModel.UpdateCaptureState(_videoHost.CaptureState, _videoHost.GetLastResult(), _videoHost.ClientCount);

        if (_videoHost.CaptureState == ServerCaptureState.Faulted)
        {
            int renderResult = _videoHost.GetRenderResult();
            if (renderResult < 0)
            {
                _videoHost.Visibility = Visibility.Hidden;
                _viewModel.ReportRenderError(renderResult);
            }
        }
    }

    private void StartSharing(StreamSettings settings)
    {
        if (_videoHost is null)
        {
            throw new InvalidOperationException("영상 호스트가 준비되지 않았습니다.");
        }

        var display = _videoHost.GetDisplays().FirstOrDefault(item => item.OutputIndex == 0)
            ?? throw new InvalidOperationException("기본 캡처 출력을 찾을 수 없습니다.");

        _videoHost.StartSharing(new ServerShareSettings(
            display,
            settings.BindAddress,
            settings.Port,
            settings.TargetFps,
            checked((uint)_viewModel.TargetBitrateMbps)));
    }

    private Task StopCaptureAsync()
    {
        return _videoHost?.StopCaptureAsync() ?? Task.CompletedTask;
    }

    private void ReleaseVideoHost()
    {
        if (_videoHost is null)
        {
            return;
        }

        // 실패하면 필드와 이벤트 연결을 유지해 다시 정리할 수 있게 한다.
        _videoHost.Dispose();
        _videoHost.Loaded -= OnVideoHostLoaded;
        _videoHost.CaptureStateChanged -= OnCaptureStateChanged;
        VideoContainer.Child = null;
        _videoHost = null;
        _viewModel.SetReady(false);
    }

    protected override async void OnClosing(CancelEventArgs e)
    {
        base.OnClosing(e);
        if (e.Cancel || _closeCompleted)
        {
            return;
        }

        e.Cancel = true;
        if (_isClosing)
        {
            return;
        }

        _isClosing = true;
        _viewModel.SetClosing(true);

        try
        {
            // 현재 Closing 처리가 반환된 뒤 비동기 정지를 진행한다.
            await System.Windows.Threading.Dispatcher.Yield(
                System.Windows.Threading.DispatcherPriority.Background);

            await StopCaptureAsync();
            ReleaseVideoHost();
            _closeCompleted = true;
            Close();
        }
        catch (Exception error)
        {
            _viewModel.ReportError(error);
        }
        finally
        {
            _isClosing = false;
            if (!_closeCompleted)
            {
                _viewModel.SetClosing(false);
            }
        }
    }
}
