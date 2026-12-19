using System.ComponentModel;
using System.Windows;
using System.Windows.Interop;
using HoloLink.Managed;
using HoloLink.Presentation.Settings;
using HoloLink.Presentation;
using HoloLink.Presentation.Controls;
using HoloLink.Server.Models;
using HoloLink.Server.ViewModels;

namespace HoloLink.Server;

/// <summary>
/// 서버 영상 호스트의 수명과 ViewModel의 캡처 요청을 연결한다.
/// </summary>
public partial class MainWindow : Window
{
    private readonly SettingsSession<ServerSettings> _settings;
    private readonly ServerMainViewModel _viewModel;
    private NativeVideoHost? _videoHost;
    private bool _confirmingClose;
    private bool _isClosing;
    private bool _closeCompleted;
    private bool _refreshQueued;

    private bool _resetPending;

    public MainWindow(SettingsSession<ServerSettings> settings)
    {
        _settings = settings;
        InitializeComponent();
        _viewModel = new ServerMainViewModel(StartSharing, StopCaptureAsync, Clipboard.SetText);
        _viewModel.SettingsApplied += SaveSharing;
        _settings.Initialize(this, _viewModel.History);
        RestoreSettings();
        DataContext = _viewModel;
        Loaded += OnLoaded;
    }

    protected override void OnSourceInitialized(EventArgs e)
    {
        base.OnSourceInitialized(e);
        HwndSource.FromHwnd(new WindowInteropHelper(this).Handle)?.AddHook(OnWindowMessage);
    }

    protected override void OnClosed(EventArgs e)
    {
        _viewModel.SettingsApplied -= SaveSharing;
        base.OnClosed(e);
    }

    private nint OnWindowMessage(nint hwnd, int message, nint wParam, nint lParam, ref bool handled)
    {
        const int wmDisplayChange = 0x007E;
        if (message == wmDisplayChange && !_refreshQueued && !_isClosing)
        {
            // 창 메시지 처리 중 DXGI 열거를 피하고 연속 알림을 하나로 합친다.
            _refreshQueued = true;
            _ = Dispatcher.InvokeAsync(() =>
            {
                _refreshQueued = false;
                RefreshDisplays();
            });
        }

        return 0;
    }

    private void OnRefreshDisplays(object sender, RoutedEventArgs e) => RefreshDisplays();

    private void RefreshDisplays()
    {
        if (_videoHost is null || !_viewModel.CanEditSettings)
        {
            return;
        }

        try
        {
            _viewModel.UpdateDisplays(_videoHost.GetDisplays());
        }
        catch (Exception error)
        {
            _viewModel.UpdateDisplays([], error.Message);
        }
    }

    private void RestoreSettings()
    {
        // 공유 중에는 현재 송출 설정을 보존하고 정지가 끝난 뒤 기본값을 반영한다.
        _resetPending = _viewModel.CaptureState is not (ServerCaptureState.Idle or ServerCaptureState.Faulted);
        if (!_resetPending)
        {
            _viewModel.RestoreSettings(_settings.Value.Sharing);
        }
    }

    private void SaveSharing(StreamSettings settings)
    {
        if (_settings.Value.RememberSession)
        {
            var next = new SharingSettings(true, settings.BindAddress, settings.Port,
                settings.Display?.DeviceName, settings.TargetFps, settings.BitrateMbps);
            if (next != _settings.Value.Sharing)
            {
                _settings.Value.Sharing = next;
                _settings.Save();
            }
        }
    }

    private void OnShowSettings(object sender, System.Windows.Input.ExecutedRoutedEventArgs e)
    {
        if (!_isClosing)
        {
            _settings.Show(this, RestoreSettings);
        }
    }

    private void OnShowHistory(object sender, System.Windows.Input.ExecutedRoutedEventArgs e)
    {
        if (!_isClosing)
        {
            var dialog = new ActivityWindow(_viewModel.History) { Owner = this };
            dialog.ShowDialog();
        }
    }

    private void OnShowDetails(object sender, System.Windows.Input.ExecutedRoutedEventArgs e)
    {
        if (!_isClosing && _videoHost is not null)
        {
            var dialog = new DevicesWindow(_videoHost) { Owner = this };
            dialog.ShowDialog();
        }
    }

    private void OnLoaded(object sender, RoutedEventArgs e)
    {
        Loaded -= OnLoaded;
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
        host.ActivitiesReceived += _viewModel.RecordActivities;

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
            RefreshDisplays();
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

        var previous = _viewModel.CaptureState;
        int renderResult = _videoHost.CaptureState == ServerCaptureState.Faulted ? _videoHost.GetRenderResult() : 0;
        var error = _videoHost.CaptureState == ServerCaptureState.Faulted ? _videoHost.GetErrorInfo() : default;
        _viewModel.UpdateCaptureState(_videoHost.CaptureState, _videoHost.GetLastResult(),
            _videoHost.ClientCount, renderResult, error);

        if (renderResult < 0)
        {
            _videoHost.Visibility = Visibility.Hidden;
            _viewModel.ReportRenderError(renderResult);
        }

        // 송출 중에는 설정을 고정하고 중지 또는 오류 후 최신 목록을 가져온다.
        if (_resetPending && _viewModel.CanEditSettings)
        {
            RestoreSettings();
        }

        if (previous != _viewModel.CaptureState && _viewModel.CanEditSettings)
        {
            RefreshDisplays();
        }
    }

    private void StartSharing(StreamSettings settings)
    {
        if (_videoHost is null)
        {
            throw new InvalidOperationException("영상 호스트가 준비되지 않았습니다.");
        }

        _videoHost.StartSharing(new ServerShareSettings(
            settings.Display ?? throw new InvalidOperationException("공유할 디스플레이를 선택해 주세요."),
            settings.BindAddress,
            settings.Port,
            settings.TargetFps,
            settings.BitrateMbps));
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
        _videoHost.ActivitiesReceived -= _viewModel.RecordActivities;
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
        if (_isClosing || _confirmingClose)
        {
            return;
        }

        _confirmingClose = true;
        try
        {
            if (!_settings.CanClose(this, _viewModel.CaptureState is ServerCaptureState.Starting or ServerCaptureState.Running,
                $"화면 공유를 종료할까요? 연결된 기기 {_viewModel.ClientCount}대의 수신이 중단됩니다."))
            {
                return;
            }
        }
        finally
        {
            _confirmingClose = false;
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
            _settings.SavePlacement(this);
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
