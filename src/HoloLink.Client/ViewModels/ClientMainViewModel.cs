using System.ComponentModel;
using System.Globalization;
using System.Net;
using System.Net.Sockets;
using System.Runtime.CompilerServices;
using HoloLink.Managed;
using HoloLink.Presentation.Mvvm;

namespace HoloLink.Client.ViewModels;

public sealed class ClientMainViewModel : INotifyPropertyChanged
{
    private readonly Action<string, ushort> _connect;
    private readonly Func<Task> _disconnectAsync;

    private string _serverAddress = "127.0.0.1";
    private string _port = "9000";
    private string _errorMessage = string.Empty;
    private bool _isReady;
    private bool _isClosing;

    public event PropertyChangedEventHandler? PropertyChanged;

    public ClientMainViewModel(Action<string, ushort> connect, Func<Task> disconnectAsync)
    {
        _connect = connect ?? throw new ArgumentNullException(nameof(connect));
        _disconnectAsync = disconnectAsync ?? throw new ArgumentNullException(nameof(disconnectAsync));

        ToggleConnectionCommand = new AsyncCommand(
            ToggleConnectionAsync, CanToggleConnection, ReportError);
    }

    public AsyncCommand ToggleConnectionCommand { get; }

    public string ServerAddress
    {
        get => _serverAddress;
        set => SetText(ref _serverAddress, value);
    }

    public string Port
    {
        get => _port;
        set => SetText(ref _port, value);
    }

    public string ErrorMessage
    {
        get => _errorMessage;
        private set => SetText(ref _errorMessage, value);
    }

    public ClientConnectionState ConnectionState { get; private set; } = ClientConnectionState.Idle;

    public string StatusText => ConnectionState switch
    {
        ClientConnectionState.Idle => "연결 대기",
        ClientConnectionState.Connecting => "연결 및 첫 영상 대기 중…",
        ClientConnectionState.Connected => "연결됨",
        ClientConnectionState.Disconnecting => "연결 종료 중…",
        ClientConnectionState.Faulted => "연결 오류",
        _ => "알 수 없음"
    };

    public string ConnectionButtonText => ConnectionState switch
    {
        ClientConnectionState.Connecting => "연결 취소",
        ClientConnectionState.Connected => "연결 해제",
        ClientConnectionState.Disconnecting => "종료 중…",
        ClientConnectionState.Faulted => "다시 연결",
        _ => "서버 연결"
    };

    public bool CanFit =>
        _isReady && !_isClosing && ConnectionState == ClientConnectionState.Connected;

    public bool CanEditEndpoint =>
        _isReady && !_isClosing &&
        ConnectionState is ClientConnectionState.Idle or ClientConnectionState.Faulted;

    public void SetReady(bool ready)
    {
        _isReady = ready;
        NotifyAvailabilityChanged();
    }

    public void SetClosing(bool closing)
    {
        _isClosing = closing;
        NotifyAvailabilityChanged();
    }

    public void UpdateConnectionState(ClientConnectionState state, int result)
    {
        const int connectionAborted = unchecked((int)0x800704D4);
        const int connectionReset = unchecked((int)0x80072746);

        // 서버가 공유를 중지한 이유는 연결 종료만으로 알 수 없다.
        ErrorMessage = state != ClientConnectionState.Faulted ? string.Empty : result switch
        {
            connectionAborted or connectionReset =>
                "서버와 연결이 끊어졌습니다. 공유가 시작되면 ‘다시 연결’을 눌러 주세요.",
            _ => $"연결 또는 영상 처리 오류 (0x{result:X8})"
        };

        if (ConnectionState == state)
        {
            return;
        }

        ConnectionState = state;
        OnPropertyChanged(nameof(ConnectionState));
        OnPropertyChanged(nameof(StatusText));
        OnPropertyChanged(nameof(ConnectionButtonText));
        NotifyAvailabilityChanged();
    }

    public void ReportRenderError(int result)
    {
        ErrorMessage = $"화면 출력 장치 오류로 프로그램을 다시 실행해야 합니다. (0x{result:X8})";
        SetReady(false);
    }

    public void ReportError(Exception error)
    {
        ErrorMessage = error.Message;
    }

    private bool CanToggleConnection()
    {
        return _isReady && !_isClosing &&
               ConnectionState != ClientConnectionState.Disconnecting;
    }

    private async Task ToggleConnectionAsync()
    {
        ErrorMessage = string.Empty;

        if (ConnectionState is ClientConnectionState.Connecting or ClientConnectionState.Connected)
        {
            await _disconnectAsync();
            return;
        }

        string address = ServerAddress.Trim();

        // IOCPClient가 받는 점 표기 IPv4 주소만 허용한다.
        if (!IPAddress.TryParse(address, out var ip) ||
            ip.AddressFamily != AddressFamily.InterNetwork ||
            ip.Equals(IPAddress.Any) ||
            ip.ToString() != address)
        {
            ErrorMessage = "올바른 서버 IPv4 주소를 입력해 주세요.";
            return;
        }

        if (!ushort.TryParse(Port.Trim(), NumberStyles.None, CultureInfo.InvariantCulture,
                out ushort port) || port == 0)
        {
            ErrorMessage = "포트는 1부터 65535까지 입력해 주세요.";
            return;
        }

        _connect(address, port);
    }

    private void NotifyAvailabilityChanged()
    {
        OnPropertyChanged(nameof(CanFit));
        OnPropertyChanged(nameof(CanEditEndpoint));
        ToggleConnectionCommand.NotifyCanExecuteChanged();
    }

    private void SetText(ref string field, string value, [CallerMemberName] string? name = null)
    {
        if (field != value)
        {
            field = value;
            OnPropertyChanged(name);
        }
    }

    private void OnPropertyChanged(string? name)
    {
        PropertyChanged?.Invoke(this, new PropertyChangedEventArgs(name));
    }
}
