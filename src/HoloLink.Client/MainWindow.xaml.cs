using System.ComponentModel;
using System.Windows;
using System.Windows.Threading;
using HoloLink.Client.ViewModels;
using HoloLink.Managed;

namespace HoloLink.Client;

public partial class MainWindow : Window
{
    private readonly ClientMainViewModel _viewModel;
    private NativeClientSession? _client;
    private TaskCompletionSource? _disconnectCompletion;
    private bool _isClosing;
    private bool _closeCompleted;

    public MainWindow()
    {
        InitializeComponent();

        _viewModel = new ClientMainViewModel(Connect, DisconnectAsync);
        DataContext = _viewModel;
        Loaded += OnLoaded;
    }

    private void OnLoaded(object sender, RoutedEventArgs e)
    {
        Loaded -= OnLoaded;

        try
        {
            _client = new NativeClientSession();
            _client.ConnectionEvent += OnConnectionEvent;
            _viewModel.SetReady(true);
        }
        catch (Exception error)
        {
            _viewModel.ReportError(error);
        }
    }

    private void Connect(string serverAddress, ushort port)
    {
        if (_client is null)
        {
            throw new InvalidOperationException("클라이언트 세션이 준비되지 않았습니다.");
        }

        _client.Connect(serverAddress, port);
        _viewModel.UpdateConnectionState(ClientConnectionState.Connecting, 0);
    }

    private Task DisconnectAsync()
    {
        // 연결 해제와 창 닫기가 겹치면 같은 종료 작업을 기다린다.
        if (_disconnectCompletion is not null)
        {
            return _disconnectCompletion.Task;
        }

        if (_client is null ||
            _viewModel.ConnectionState is ClientConnectionState.Idle or ClientConnectionState.Faulted)
        {
            return Task.CompletedTask;
        }

        var completion = new TaskCompletionSource(
            TaskCreationOptions.RunContinuationsAsynchronously);

        _disconnectCompletion = completion;

        try
        {
            _client.Disconnect();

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

    private void OnConnectionEvent(object? sender, EventArgs e)
    {
        // ThreadPool에서 받은 알림을 UI 스레드로 전달한다.
        _ = Dispatcher.InvokeAsync(() =>
        {
            if (_client is null || !ReferenceEquals(sender, _client))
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
        });
    }

    private void RefreshConnectionState()
    {
        if (_client is null)
        {
            return;
        }

        var state = _client.ProcessConnectionEvent();
        int result = state == ClientConnectionState.Faulted ? _client.GetLastResult() : 0;

        _viewModel.UpdateConnectionState(state, result);

        if (state is ClientConnectionState.Idle or ClientConnectionState.Faulted)
        {
            _disconnectCompletion?.TrySetResult();
            _disconnectCompletion = null;
        }
    }

    private void ReleaseClient()
    {
        if (_client is null)
        {
            return;
        }

        // Dispose 성공 시 이벤트 구독도 해제된다. 실패 시 재시도할 수 있게 참조를 유지한다.
        _client.Dispose();
        _client = null;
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
            ReleaseClient();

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
