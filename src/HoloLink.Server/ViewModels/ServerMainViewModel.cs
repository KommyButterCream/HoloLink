using System.ComponentModel;
using System.Globalization;
using System.Net;
using System.Net.Sockets;
using System.Runtime.CompilerServices;
using HoloLink.Managed;
using HoloLink.Presentation.Mvvm;

namespace HoloLink.Server.ViewModels;

public sealed class ServerMainViewModel : INotifyPropertyChanged
{
    private const int DxgiErrorAccessLost = unchecked((int)0x887A0026);
    private const int InvalidFrameSize = unchecked((int)0x88982F51);

    private readonly Action<string, ushort> _startSharing;
    private readonly Func<Task> _stopCaptureAsync;

    private ServerCaptureState _captureState = ServerCaptureState.Idle;

    private bool _isReady;
    private bool _isClosing;

    private string _bindAddress = "127.0.0.1";
    private string _port = "9000";

    private uint _clientCount;

    private string _errorMessage = string.Empty;

    public ServerMainViewModel(Action<string, ushort> startSharing, Func<Task> stopCaptureAsync)
    {
        _startSharing = startSharing
            ?? throw new ArgumentNullException(nameof(startSharing));

        _stopCaptureAsync = stopCaptureAsync
            ?? throw new ArgumentNullException(nameof(stopCaptureAsync));

        ToggleCaptureCommand = new AsyncCommand(
            ToggleCaptureAsync,
            CanToggleCapture,
            ReportError);
    }

    public event PropertyChangedEventHandler? PropertyChanged;

    public AsyncCommand ToggleCaptureCommand { get; }

    public ServerCaptureState CaptureState => _captureState;

    public bool IsCapturing =>
        _captureState == ServerCaptureState.Running;

    public bool CanEditSettings =>
        _isReady &&
        !_isClosing &&
        _captureState is ServerCaptureState.Idle or ServerCaptureState.Faulted;

    public string BindAddress
    {
        get => _bindAddress;
        set
        {
            if (_bindAddress == value)
            {
                return;
            }

            _bindAddress = value;
            OnPropertyChanged();
        }
    }

    public string Port
    {
        get => _port;
        set
        {
            if (_port == value)
            {
                return;
            }

            _port = value;
            OnPropertyChanged();
        }
    }

    public uint ClientCount
    {
        get => _clientCount;
        private set
        {
            if (_clientCount == value)
            {
                return;
            }

            _clientCount = value;

            OnPropertyChanged();
            OnPropertyChanged(nameof(ClientCountText));
        }
    }

    public string ClientCountText => $"연결 {ClientCount}대";

    public string ActionText
    {
        get
        {
            if (_isClosing)
            {
                return "종료 중...";
            }

            return _captureState switch
            {
                ServerCaptureState.Starting => "시작 중...",
                ServerCaptureState.Running => "공유 중지",
                ServerCaptureState.Stopping => "중지 중...",
                ServerCaptureState.Faulted => "다시 시작",
                _ => "공유 시작"
            };
        }
    }

    public string StatusText
    {
        get
        {
            if (_isClosing)
            {
                return "종료 중";
            }

            if (!_isReady)
            {
                return string.IsNullOrEmpty(ErrorMessage)
                    ? "영상 준비 중"
                    : "영상 준비 실패";
            }

            return _captureState switch
            {
                ServerCaptureState.Idle => "대기 중",
                ServerCaptureState.Starting => "공유 시작 중",
                ServerCaptureState.Running => "공유 중",
                ServerCaptureState.Stopping => "공유 중지 중",
                ServerCaptureState.Faulted => "오류",
                _ => "알 수 없는 상태"
            };
        }
    }

    public string ErrorMessage
    {
        get => _errorMessage;
        private set
        {
            if (_errorMessage == value)
            {
                return;
            }

            _errorMessage = value;

            OnPropertyChanged();
            OnPropertyChanged(nameof(StatusText));
        }
    }

    public void SetReady(bool ready)
    {
        if (_isReady == ready)
        {
            return;
        }

        _isReady = ready;

        RefreshState();
    }

    public void SetClosing(bool closing)
    {
        if (_isClosing == closing)
        {
            return;
        }

        _isClosing = closing;

        RefreshState();
    }

    public void UpdateCaptureState(ServerCaptureState state, int result, uint clientCount)
    {
        // 네이티브 세션에서 전달한 상태와 연결 수를 반영한다.
        ClientCount = state is ServerCaptureState.Idle
            or ServerCaptureState.Faulted
            ? 0U
            : clientCount;

        if (_captureState == state)
        {
            return;
        }

        _captureState = state;

        if (state == ServerCaptureState.Faulted)
        {
            ErrorMessage = result switch
            {
                DxgiErrorAccessLost => "화면 캡처가 중단되었습니다. 디스플레이 설정과 잠금 상태를 확인한 후 ‘다시 시작’을 눌러 주세요.",
                InvalidFrameSize => "지원하지 않는 화면 크기입니다. 해상도를 변경한 후 다시 시작해 주세요.",
                < 0 => $"화면 공유가 중단되었습니다. HRESULT 0x{result:X8}",
                _ => "화면 공유가 중단되었습니다."
            };
        }

        RefreshState();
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

    private bool CanToggleCapture()
    {
        return _isReady &&
               !_isClosing &&
               _captureState is ServerCaptureState.Idle
                   or ServerCaptureState.Running
                   or ServerCaptureState.Faulted;
    }

    private async Task ToggleCaptureAsync()
    {
        ErrorMessage = string.Empty;

        if (_captureState == ServerCaptureState.Running)
        {
            await _stopCaptureAsync();

            return;
        }

        // 축약 주소가 의도치 않은 바인딩 주소로 변환되지 않도록 네 옥텟을 확인한다.
        string input = BindAddress.Trim();
        if (!IPAddress.TryParse(input, out IPAddress? address) ||
            address.AddressFamily != AddressFamily.InterNetwork ||
            address.ToString() != input)
        {
            ErrorMessage = "올바른 IPv4 주소를 입력해 주세요.";

            return;
        }

        if (!ushort.TryParse(
                Port.Trim(),
                NumberStyles.None,
                CultureInfo.InvariantCulture,
                out ushort port) ||
            port == 0)
        {
            ErrorMessage = "포트는 1부터 65535까지 입력해 주세요.";

            return;
        }

        _startSharing(address.ToString(), port);
    }

    private void RefreshState()
    {
        OnPropertyChanged(nameof(CaptureState));
        OnPropertyChanged(nameof(IsCapturing));
        OnPropertyChanged(nameof(CanEditSettings));
        OnPropertyChanged(nameof(ActionText));
        OnPropertyChanged(nameof(StatusText));

        ToggleCaptureCommand.NotifyCanExecuteChanged();
    }

    private void OnPropertyChanged([CallerMemberName] string? propertyName = null)
    {
        PropertyChanged?.Invoke(this, new PropertyChangedEventArgs(propertyName));
    }
}
