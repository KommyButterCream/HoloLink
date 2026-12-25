using System.ComponentModel;
using System.Windows;
using System.Windows.Input;
using System.Windows.Interop;
using System.Windows.Threading;
using HoloLink.Client.ViewModels;
using HoloLink.Client.Models;
using HoloLink.Managed;
using HoloLink.Presentation.Settings;
using HoloLink.Presentation;
using HoloLink.Presentation.Controls;
using HoloLink.Presentation.Interop;
using HoloLink.Client.Input;

namespace HoloLink.Client;

public partial class MainWindow : Window
{
    private readonly SettingsSession<ClientSettings> _settings;
    private readonly ClientMainViewModel _viewModel;
    private readonly FullScreenWindow _fullScreen;
    private readonly DispatcherTimer _statisticsTimer = new(DispatcherPriority.Background)
    {
        Interval = TimeSpan.FromSeconds(1)
    };
    private NativeVideoHost? _videoHost;

	private FullScreenInputRouter? _inputRouter;
	private TaskCompletionSource? _disconnectCompletion;
    private bool _confirmingClose;
    private bool _isClosing;
    private bool _closeCompleted;

    private bool _resetPending;

    public MainWindow(SettingsSession<ClientSettings> settings)
    {
        _settings = settings;
        InitializeComponent();
        _fullScreen = new FullScreenWindow(this);

        _viewModel = new ClientMainViewModel(Connect, DisconnectAsync, Clipboard.SetText);
        _statisticsTimer.Tick += OnStatisticsTick;
        _viewModel.PropertyChanged += OnViewModelPropertyChanged;
        _settings.Initialize(this, _viewModel.History);
        RestoreSettings();
        DataContext = _viewModel;
        Loaded += OnLoaded;
        Activated += (_, _) => ExitPopup.IsOpen = _fullScreen.IsActive;
		Deactivated += (_, _) =>
		{
			_inputRouter?.CancelInput();
			ExitPopup.IsOpen = false;
		};
    }

    private void RestoreSettings()
    {
		_inputRouter?.CancelInput();
		_resetPending = _viewModel.HasActiveConnection;

        if (!_resetPending)
        {
            _viewModel.ServerAddress = _settings.Value.Connection.ServerAddress;
            _viewModel.Port = _settings.Value.Connection.Port.ToString(System.Globalization.CultureInfo.InvariantCulture);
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
            var dialog = new ConnectionWindow(_viewModel) { Owner = this };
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

        ComponentDispatcher.ThreadFilterMessage += OnThreadMessage;

        var host = new NativeVideoHost(VideoHostRole.Client);

		_videoHost = host;
		_inputRouter = new FullScreenInputRouter(host, CanForwardInput);

        host.Loaded += OnVideoHostLoaded;
        host.ConnectionChanged += OnConnectionChanged;

        try
        {
            VideoContainer.Child = host;
        }
        catch (Exception error)
        {
            _viewModel.ReportError(error);
        }
    }

    private void OnVideoHostLoaded(object sender, RoutedEventArgs e)
    {
        if (_videoHost is null || !ReferenceEquals(sender, _videoHost))
        {
            return;
        }

        try
        {
            if (_videoHost.Handle == 0)
            {
                throw new InvalidOperationException("영상 창이 생성되지 않았습니다.");
            }

            _viewModel.SetReady(true);
            RefreshConnectionState();
        }
        catch (Exception error)
        {
            _viewModel.SetReady(false);
            _viewModel.ReportError(error);
        }
    }

    protected override void OnClosed(EventArgs e)
    {
        _statisticsTimer.Stop();
        _statisticsTimer.Tick -= OnStatisticsTick;
        _viewModel.PropertyChanged -= OnViewModelPropertyChanged;
        ComponentDispatcher.ThreadFilterMessage -= OnThreadMessage;
        base.OnClosed(e);
    }

    private void OnViewModelPropertyChanged(object? sender, PropertyChangedEventArgs e)
    {
        if (e.PropertyName != nameof(ClientMainViewModel.CanViewVideo))
        {
            return;
        }

        if (!_viewModel.CanViewVideo)
        {
            _statisticsTimer.Stop();
        }
        else if (!_statisticsTimer.IsEnabled)
        {
            // 스트림 정보는 즉시 표시하고 이후에는 UI 스레드에서 초당 한 번만 조회한다.
            _statisticsTimer.Start();
            RefreshStatistics();
        }
    }

    private void OnStatisticsTick(object? sender, EventArgs e) => RefreshStatistics();

    private void RefreshStatistics()
    {
        if (!_viewModel.CanViewVideo || _videoHost is null)
        {
            return;
        }

        try
        {
            _viewModel.UpdateStatistics(_videoHost.GetClientStatistics());
        }
        catch (System.Runtime.InteropServices.COMException error)
        {
            // 통계 조회 실패는 영상 연결과 분리하고 다음 주기에 다시 시도한다.
            _viewModel.UpdateStatistics(null);
            System.Diagnostics.Trace.TraceWarning("수신 통계 조회 실패 (0x{0:X8})", error.HResult);
        }
    }

    private void OnThreadMessage(ref MSG message, ref bool handled)
    {
        // 영상 HWND에 포커스가 있어도 WPF로 전달되기 전 같은 UI 스레드에서 처리한다.
		if (handled)
		{
			return;
		}

		// 자식 HWND 대상 휠은 MessageHook이 처리한다. 여기서는 부모 창 대상으로 한정한다.
		if (message.message is 0x020A or 0x020E)
		{
			if (message.hwnd == new WindowInteropHelper(this).Handle &&
				_inputRouter?.TryForwardWheel(message.message, message.wParam, message.lParam) == true)
			{
				handled = true;
			}

			return;
		}

		const int keyDown = 0x0100;
		if (!IsActive || _isClosing || message.message != keyDown || Keyboard.Modifiers != ModifierKeys.None)
        {
            return;
        }

        var key = KeyInterop.KeyFromVirtualKey((int)message.wParam);
        if ((key == Key.F11 && _viewModel.CanViewVideo) || (key == Key.Escape && _fullScreen.IsActive))
        {
            handled = true;
            // 키를 누르고 있을 때 발생하는 자동 반복은 무시한다.
            if ((message.lParam & (1 << 30)) == 0)
            {
                SetFullScreen(!_fullScreen.IsActive);
            }
        }
    }

    private void OnFullScreenClick(object sender, RoutedEventArgs e)
    {
        SetFullScreen(!_fullScreen.IsActive);
    }

    private void SetFullScreen(bool enabled)
    {
        if (enabled == _fullScreen.IsActive || (enabled && !_viewModel.CanViewVideo))
        {
            return;
        }

        try
        {
            if (enabled)
            {
                _fullScreen.Enter();
                ExitPopup.IsOpen = IsActive;
            }
            else
            {
				_inputRouter?.CancelInput();
				ExitPopup.IsOpen = false;
				_fullScreen.Exit();
            }
        }
        catch (Exception error)
        {
            _viewModel.ReportError(error);
        }
    }

	private bool CanForwardInput()
	{
		return _disconnectCompletion is null &&
			!_isClosing &&
			!_confirmingClose &&
			!_resetPending &&
			IsActive &&
			_fullScreen.IsActive &&
			_viewModel.ConnectionState == ClientConnectionState.Connected &&
			ExitPopup.Child?.IsMouseOver != true;
	}

	private void OnFitClick(object sender, RoutedEventArgs e)
    {
        try
        {
            _videoHost?.FitClientVideo();
        }
        catch (Exception error)
        {
            _viewModel.ReportError(error);
        }
    }

    private void Connect(string serverAddress, ushort port)
    {
        if (_videoHost is null)
        {
            throw new InvalidOperationException("클라이언트 세션이 준비되지 않았습니다.");
        }

        _videoHost.Connect(serverAddress, port);
        _viewModel.UpdateConnectionState(ClientConnectionState.Connecting, 0);
    }

    private Task DisconnectAsync()
    {
        // 연결 해제와 창 닫기가 겹치면 같은 종료 작업을 기다린다.
        if (_disconnectCompletion is not null)
        {
            return _disconnectCompletion.Task;
        }

        if (_videoHost is null ||
            _viewModel.ConnectionState is ClientConnectionState.Idle or ClientConnectionState.Faulted)
        {
            return Task.CompletedTask;
        }

        var completion = new TaskCompletionSource(TaskCreationOptions.RunContinuationsAsynchronously);

        _disconnectCompletion = completion;

        try
        {
			_inputRouter?.CancelInput();
			_videoHost.Disconnect();

            // 이미 종료된 경우 새 이벤트가 오지 않으므로 현재 상태도 확인한다.
            RefreshConnectionState();
        }
        catch
        {
            _disconnectCompletion = null;
            throw;
        }

        return completion.Task;
    }

    private void OnConnectionChanged(object? sender, EventArgs e)
    {
        // 호스트가 이미 UI 스레드로 전환했다.
        if (_videoHost is null || !ReferenceEquals(sender, _videoHost))
        {
            return;
        }

        try
        {
            RefreshConnectionState();
        }
        catch (Exception error)
        {
            SetFullScreen(false);
            _viewModel.ReportError(error);
            _disconnectCompletion?.TrySetException(error);
            _disconnectCompletion = null;
        }
    }

    private void RefreshConnectionState()
    {
        if (_videoHost is null)
        {
            return;
        }

        var state = _videoHost.ProcessConnectionEvent();
        int result = state == ClientConnectionState.Faulted ? _videoHost.GetLastResult() : 0;

        int renderResult = state == ClientConnectionState.Faulted ? _videoHost.GetRenderResult() : 0;
        var previous = _viewModel.ConnectionState;
        var error = state == ClientConnectionState.Faulted ? _videoHost.GetErrorInfo() : default;
		if (state != ClientConnectionState.Connected)
		{
			_inputRouter?.CancelInput();
		}

		_viewModel.UpdateConnectionState(state, result, renderResult, error);

        if (previous != state && state == ClientConnectionState.Connected && !_isClosing)
        {
            // 첫 화면이 복사된 연결만 기억한다. 반복 알림으로 전체화면에 다시 진입하지 않는다.
            var options = _settings.Value.Connection;
            if (!_resetPending && options.RememberEndpoint && ushort.TryParse(_viewModel.Port, out ushort port) &&
                (options.ServerAddress != _viewModel.ServerAddress || options.Port != port))
            {
                options.ServerAddress = _viewModel.ServerAddress;
                options.Port = port;
                _settings.Save();
            }

            if (options.AutoFullScreen)
            {
                SetFullScreen(true);
            }
        }
        if (_resetPending && !_viewModel.HasActiveConnection)
        {
            RestoreSettings();
        }
        if (!_viewModel.CanViewVideo)
        {
            SetFullScreen(false);
        }

        if (renderResult < 0)
        {
            _videoHost.Visibility = Visibility.Hidden;
            _viewModel.ReportRenderError(renderResult);
        }

        if (state is ClientConnectionState.Idle or ClientConnectionState.Faulted)
        {
            _disconnectCompletion?.TrySetResult();
            _disconnectCompletion = null;
        }
    }

    private void ReleaseVideoHost()
    {
        if (_videoHost is null)
        {
            return;
        }

		// 네이티브 영상 창을 해제하기 전에 입력 메시지 구독을 종료한다.
		_inputRouter?.Dispose();
		_inputRouter = null;

		// Dispose 성공 시 이벤트 구독도 해제된다. 실패 시 재시도할 수 있게 참조를 유지한다.
		_videoHost.Dispose();
        _videoHost.Loaded -= OnVideoHostLoaded;
        _videoHost.ConnectionChanged -= OnConnectionChanged;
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

		_inputRouter?.CancelInput();
		_confirmingClose = true;
        try
        {
            if (!_settings.CanClose(this, _viewModel.HasActiveConnection, "원격 화면 연결을 종료할까요?"))
            {
                return;
            }
        }
        finally
        {
            _confirmingClose = false;
        }

        _isClosing = true;
        SetFullScreen(false);
        _viewModel.SetClosing(true);

        try
        {
            // 동기 완료되더라도 첫 Closing 호출이 반환된 뒤 Close를 다시 호출한다.
            await System.Windows.Threading.Dispatcher.Yield(DispatcherPriority.Background);
            await DisconnectAsync();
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
