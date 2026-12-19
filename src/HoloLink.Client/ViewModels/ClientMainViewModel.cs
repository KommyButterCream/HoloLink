using System.ComponentModel;
using System.Diagnostics;
using System.Globalization;
using System.Net;
using System.Net.Sockets;
using System.Runtime.CompilerServices;
using System.Runtime.InteropServices;
using HoloLink.Managed;
using HoloLink.Presentation.Activities;
using HoloLink.Presentation.Mvvm;

namespace HoloLink.Client.ViewModels;

public sealed class ClientMainViewModel : INotifyPropertyChanged
{
    private readonly Action<string, ushort> _connect;
    private readonly Func<Task> _disconnectAsync;
    private readonly Action<string> _copyText;

    private string _serverAddress = "127.0.0.1";
    private string _port = "9000";
    private string _errorMessage = string.Empty;
    private ClientStatistics? _statistics;
    private bool _isReady;
    private bool _isClosing;

    public ActivityHistory History { get; } = new();

    public event PropertyChangedEventHandler? PropertyChanged;

    public ClientMainViewModel(Action<string, ushort> connect, Func<Task> disconnectAsync, Action<string> copyText)
    {
        _connect = connect ?? throw new ArgumentNullException(nameof(connect));
        _disconnectAsync = disconnectAsync ?? throw new ArgumentNullException(nameof(disconnectAsync));
        _copyText = copyText ?? throw new ArgumentNullException(nameof(copyText));

        CopyAddressCommand = new RelayCommand(CopyAddress, () => !_isClosing && ServerEndpoint is not null);
        ToggleConnectionCommand = new AsyncCommand(
            ToggleConnectionAsync, CanToggleConnection, ReportError);
    }

    public AsyncCommand ToggleConnectionCommand { get; }
    public RelayCommand CopyAddressCommand { get; }

    public string? ServerEndpoint => TryGetEndpoint(out var address, out var port, out _)
        ? $"{address}:{port}" : null;

    public string VideoTitle => ConnectionState is ClientConnectionState.Idle or ClientConnectionState.Faulted
        ? "원격 화면" : ServerAddress;

    public bool HasActiveConnection => ConnectionState is ClientConnectionState.Connecting
        or ClientConnectionState.Connected or ClientConnectionState.Disconnecting;

    private bool _recordStreamStart;
    private readonly Stopwatch _connectedTime = new();

    public string DurationText => !_connectedTime.IsRunning ? "—" :
        $"{(long)_connectedTime.Elapsed.TotalHours:00}:{_connectedTime.Elapsed.Minutes:00}:{_connectedTime.Elapsed.Seconds:00}";
    public string TargetFpsText => _statistics is { } stats ? $"{stats.TargetFps} fps" : "—";
    public string ResolutionText => _statistics is { } data ? $"{data.Width} × {data.Height}" : "—";
    public string VideoFormat => _statistics?.Codec == VideoCodec.H264 ? "H.264" : "—";
    public string PresentedFpsText => _statistics?.PresentedFps?.ToString("F1", CultureInfo.InvariantCulture) ?? "—";
    public string ReceivedMbpsText => _statistics?.ReceivedMbps?.ToString("F1", CultureInfo.InvariantCulture) ?? "—";
    public string RoundTripTimeText => _statistics?.RoundTripTimeMs?.ToString("F2", CultureInfo.InvariantCulture) ?? "—";

    public void UpdateStatistics(ClientStatistics? statistics)
    {
        // 종료가 시작된 뒤 들어온 값은 다음 연결 화면에 남기지 않는다.
        var next = CanViewVideo ? statistics : null;
        var previous = _statistics;
        _statistics = next;
        if (_recordStreamStart && next.HasValue)
        {
            _recordStreamStart = false;
            History.Add(ActivitySeverity.Success, "원격 화면 수신을 시작했습니다.",
                $"{ResolutionText} · {TargetFpsText} · {VideoFormat}");
        }
        OnPropertyChanged(nameof(DurationText));
        if (previous?.TargetFps != next?.TargetFps)
        {
            OnPropertyChanged(nameof(TargetFpsText));
        }

        if (previous?.Width != next?.Width || previous?.Height != next?.Height)
        {
            OnPropertyChanged(nameof(ResolutionText));
        }
        if (previous?.Codec != next?.Codec)
        {
            OnPropertyChanged(nameof(VideoFormat));
        }
        if (previous?.PresentedFps != next?.PresentedFps)
        {
            OnPropertyChanged(nameof(PresentedFpsText));
        }
        if (previous?.ReceivedMbps != next?.ReceivedMbps)
        {
            OnPropertyChanged(nameof(ReceivedMbpsText));
        }
        if (previous?.RoundTripTimeMs != next?.RoundTripTimeMs)
        {
            OnPropertyChanged(nameof(RoundTripTimeText));
        }
    }

    public string CopyFeedback { get; private set; } = string.Empty;

    public string ServerAddress
    {
        get => _serverAddress;
        set => SetEndpointField(ref _serverAddress, value);
    }

    public string Port
    {
        get => _port;
        set => SetEndpointField(ref _port, value);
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
        ClientConnectionState.Connecting => "연결 중",
        ClientConnectionState.Connected => "연결됨",
        ClientConnectionState.Disconnecting => "종료 중",
        ClientConnectionState.Faulted => "연결 오류",
        _ => "알 수 없음"
    };

    public string ConnectionButtonText => ConnectionState switch
    {
        ClientConnectionState.Connecting => "연결 취소",
        ClientConnectionState.Connected => "연결 해제",
        ClientConnectionState.Disconnecting => "종료 중…",
        ClientConnectionState.Faulted => "다시 연결",
        _ => "연결"
    };

    public bool CanViewVideo =>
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

    public void UpdateConnectionState(ClientConnectionState state, int result, int renderResult = 0, SessionError error = default)
    {
        const int connectionAborted = unchecked((int)0x800704D4);
        const int networkNameDeleted = unchecked((int)0x80070040);
        const int connectionReset = unchecked((int)0x80072746);

        if (ConnectionState == state)
        {
            return;
        }

        // 종료 이벤트가 연이어 들어와도 연결당 한 번만 기록한다.
        ErrorMessage = string.Empty;
        var previous = ConnectionState;
        ConnectionState = state;
        _recordStreamStart = state == ClientConnectionState.Connected;
        switch (state)
        {
            case ClientConnectionState.Connecting:
                History.Add(ActivitySeverity.Information, "서버에 연결을 시도했습니다.", ServerEndpoint);
                break;
            case ClientConnectionState.Connected:
                _connectedTime.Restart();
                break;
            case ClientConnectionState.Idle:
                if (previous != ClientConnectionState.Faulted)
                {
                    History.Add(ActivitySeverity.Information,
                        _connectedTime.IsRunning ? "서버 연결을 해제했습니다." : "연결 시도를 취소했습니다.",
                        _connectedTime.IsRunning ? $"{ServerEndpoint} · 연결 시간 {DurationText}" : ServerEndpoint);
                }
                _connectedTime.Reset();
                break;
            case ClientConnectionState.Faulted:
                var message = result switch
                {
                    _ when renderResult < 0 => "원격 화면 출력 중 오류가 발생했습니다.",
                    _ when error.Source == SessionErrorSource.DecoderInit => "디코더를 초기화하지 못했습니다. GPU와 드라이버를 확인해 주세요.",
                    _ when error.Source == SessionErrorSource.Decoder => "영상 디코딩이 중단되었습니다. 다시 연결해 주세요.",
                    _ when error.Source == SessionErrorSource.SharedFrame => result == unchecked((int)0x800705B4)
                        ? "원격 화면 처리 시간이 초과되었습니다. 다시 연결해 주세요."
                        : "원격 화면의 프레임을 처리하지 못했습니다. 다시 연결해 주세요.",
                    _ when error.Source == SessionErrorSource.Heartbeat => "서버 응답 시간이 초과되었습니다. 다시 연결해 주세요.",
                    _ when error.Source == SessionErrorSource.StreamInfo => "서버의 송출 정보를 제시간에 받지 못했습니다.",
                    _ when error.Source == SessionErrorSource.KeyFrame => "영상을 복구할 키 프레임을 제시간에 받지 못했습니다.",
                    unchecked((int)0x800705B4) when error.Source == SessionErrorSource.Network => "네트워크 응답 시간이 초과되었습니다.",
                    unchecked((int)0x8007274D) => "서버에서 연결을 거부했습니다.",
                    unchecked((int)0x800705B4) => "연결 또는 영상 처리 시간이 초과되었습니다. 다시 연결해 주세요.",
                    unchecked((int)0x8007274C) => "서버 응답 시간이 초과되었습니다.",
                    connectionAborted or connectionReset or networkNameDeleted => "서버와의 연결이 끊어졌습니다. 다시 연결해 주세요.",
                    _ when previous == ClientConnectionState.Connecting => "서버에 연결하지 못했습니다.",
                    _ => "연결 또는 영상 처리 중 오류가 발생했습니다."
                };
                // 원격에서 종료한 구체적인 이유는 통신 오류만으로 판단하지 않는다.
                ErrorMessage = message;
                History.Add(renderResult >= 0 && result is connectionAborted or connectionReset or networkNameDeleted
                    ? ActivitySeverity.Warning : ActivitySeverity.Error, message,
                    $"{ServerEndpoint} · {error.Describe(result, renderResult)}");
                _connectedTime.Reset();
                break;
        }

        OnPropertyChanged(nameof(DurationText));
        OnPropertyChanged(nameof(ConnectionState));
        OnPropertyChanged(nameof(HasActiveConnection));
        OnPropertyChanged(nameof(VideoTitle));
        SetCopyFeedback(string.Empty);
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
        History.Add(ActivitySeverity.Error, error.Message);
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

        if (!TryGetEndpoint(out var address, out var port, out var error))
        {
            ErrorMessage = error;
            return;
        }

        ServerAddress = address;
        Port = port.ToString(CultureInfo.InvariantCulture);
        _connect(address, port);
    }

    private bool TryGetEndpoint(out string address, out ushort port, out string error)
    {
        address = ServerAddress.Trim();
        port = 0;
        error = string.Empty;

        // IOCPClient가 받는 점 표기 IPv4 주소만 허용한다.
        if (!IPAddress.TryParse(address, out var ip) ||
            ip.AddressFamily != AddressFamily.InterNetwork ||
            ip.Equals(IPAddress.Any) ||
            ip.ToString() != address)
        {
            error = "올바른 서버 IPv4 주소를 입력해 주세요.";
            return false;
        }

        if (!ushort.TryParse(Port.Trim(), NumberStyles.None, CultureInfo.InvariantCulture,
                out port) || port == 0)
        {
            error = "포트는 1부터 65535까지 입력해 주세요.";
            return false;
        }

        return true;
    }

    private void CopyAddress()
    {
        if (ServerEndpoint is not { } endpoint)
        {
            return;
        }

        try
        {
            _copyText(endpoint);
            SetCopyFeedback("서버 주소를 복사했습니다.");
        }
        catch (ExternalException)
        {
            // 클립보드 오류가 연결 오류 메시지를 덮어쓰지 않도록 분리한다.
            SetCopyFeedback("주소를 복사하지 못했습니다. 다시 시도해 주세요.");
        }
    }

    private void SetCopyFeedback(string message)
    {
        CopyFeedback = message;
        OnPropertyChanged(nameof(CopyFeedback));
    }

    private void SetEndpointField(ref string field, string value, [CallerMemberName] string? name = null)
    {
        if (field == value)
        {
            return;
        }

        SetText(ref field, value, name);
        SetCopyFeedback(string.Empty);
        if (CanEditEndpoint)
        {
            ErrorMessage = string.Empty;
        }
        OnPropertyChanged(nameof(ServerEndpoint));
        OnPropertyChanged(nameof(VideoTitle));
        CopyAddressCommand.NotifyCanExecuteChanged();
    }

    private void NotifyAvailabilityChanged()
    {
        if (!CanViewVideo)
        {
            UpdateStatistics(null);
        }

        OnPropertyChanged(nameof(CanViewVideo));
        OnPropertyChanged(nameof(CanEditEndpoint));
        CopyAddressCommand.NotifyCanExecuteChanged();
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
