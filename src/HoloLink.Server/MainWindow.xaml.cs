using System.ComponentModel;
using System.Windows;
using HoloLink.Presentation;
using HoloLink.Server.ViewModels;

namespace HoloLink.Server;

/// <summary>
/// 서버 영상 호스트의 수명과 ViewModel의 캡처 요청을 연결한다.
/// </summary>
public partial class MainWindow : Window
{
    private readonly ServerMainViewModel _viewModel;
    private NativeVideoHost? _videoHost;
    private Task? _stopTask;
    private bool _isClosing;
    private bool _closeCompleted;

    public MainWindow()
    {
        InitializeComponent();
        _viewModel = new ServerMainViewModel(StartCapture, StopCaptureAsync);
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

            SynchronizeCaptureState();
            _viewModel.SetReady(true);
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

        _viewModel.UpdateCaptureState(_videoHost.CaptureState, _videoHost.GetLastResult());
    }

    private void StartCapture()
    {
        if (_videoHost is null)
        {
            throw new InvalidOperationException("영상 호스트가 준비되지 않았습니다.");
        }

        if (_stopTask is { IsCompleted: false })
        {
            throw new InvalidOperationException("이전 캡처의 정리가 진행 중입니다.");
        }

        // 현재는 기본 출력의 60FPS 캡처로 고정한다.
        _videoHost.StartCapture(outputIndex: 0, targetFps: 60);
    }

    private Task StopCaptureAsync()
    {
        // 버튼과 창 종료가 같은 정지 작업을 함께 기다리도록 한다.
        if (_stopTask is { IsCompleted: false })
        {
            return _stopTask;
        }

        _stopTask = _videoHost?.StopCaptureAsync() ?? Task.CompletedTask;
        return _stopTask;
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
