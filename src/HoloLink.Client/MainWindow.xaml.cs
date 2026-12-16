using System.ComponentModel;
using System.Windows;
using System.Windows.Threading;
using HoloLink.Client.ViewModels;
using HoloLink.Managed;
using HoloLink.Presentation;

namespace HoloLink.Client;

public partial class MainWindow : Window
{
    private readonly ClientMainViewModel _viewModel;
    private NativeVideoHost? _videoHost;
    private TaskCompletionSource? _disconnectCompletion;
    private bool _isClosing;
    private bool _closeCompleted;

    public MainWindow()
    {
        InitializeComponent();

        _viewModel = new ClientMainViewModel(Connect, DisconnectAsync, Clipboard.SetText);
        DataContext = _viewModel;
        Loaded += OnLoaded;
    }

    private void OnLoaded(object sender, RoutedEventArgs e)
    {
        Loaded -= OnLoaded;

        if (DesignerProperties.GetIsInDesignMode(this))
        {
            return;
        }

        var host = new NativeVideoHost(VideoHostRole.Client);
        _videoHost = host;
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

    private void OnFitClick(object sender, RoutedEventArgs e)
    {
        try
        {
            _videoHost?.Fit();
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

        _viewModel.UpdateConnectionState(state, result);

        if (state == ClientConnectionState.Faulted)
        {
            int renderResult = _videoHost.GetRenderResult();
            if (renderResult < 0)
            {
                _videoHost.Visibility = Visibility.Hidden;
                _viewModel.ReportRenderError(renderResult);
            }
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

        if (_isClosing)
        {
            return;
        }

        _isClosing = true;
        _viewModel.SetClosing(true);

        try
        {
            // 동기 완료되더라도 첫 Closing 호출이 반환된 뒤 Close를 다시 호출한다.
            await System.Windows.Threading.Dispatcher.Yield(DispatcherPriority.Background);
            await DisconnectAsync();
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
