using System.ComponentModel;
using System.Globalization;
using System.Net;
using System.Net.Sockets;
using System.Runtime.CompilerServices;
using HoloLink.Managed;
using HoloLink.Presentation.Activities;
using HoloLink.Server.Models;
using HoloLink.Presentation.Mvvm;

namespace HoloLink.Server.ViewModels;

public sealed class ServerMainViewModel : INotifyPropertyChanged
{
    private const int DxgiErrorAccessLost = unchecked((int)0x887A0026);
    private const int InvalidFrameSize = unchecked((int)0x88982F51);

    private readonly Action<StreamSettings> _startSharing;
    private readonly Func<Task> _stopSharingAsync;

    private ServerCaptureState _captureState = ServerCaptureState.Idle;

    private bool _isReady;
    private bool _isClosing;

    private readonly Action<string> _copyText;
    private StreamSettings _applied = StreamSettings.Default;
    private string _bindAddress = StreamSettings.Default.BindAddress;
    private string _port = StreamSettings.Default.Port.ToString(CultureInfo.InvariantCulture);
    private uint _selectedFps = StreamSettings.Default.TargetFps;
    private uint _targetBitrateMbps = StreamSettings.Default.BitrateMbps;
    private DisplayOption? _selectedDisplay;
    private bool _initialSelection = true;
    private string? _preferredDisplay;
    private string _settingsFeedback = string.Empty;

    private uint _clientCount;

    private string _errorMessage = string.Empty;

    public ServerMainViewModel(
        Action<StreamSettings> startSharing,
        Func<Task> stopSharingAsync,
        Action<string> copyText)
    {
        _startSharing = startSharing
            ?? throw new ArgumentNullException(nameof(startSharing));

        _stopSharingAsync = stopSharingAsync
            ?? throw new ArgumentNullException(nameof(stopSharingAsync));

        _copyText = copyText ?? throw new ArgumentNullException(nameof(copyText));
        ApplySettingsCommand = new RelayCommand(() => TryApplySettings(), () => CanEditSettings && HasChanges);
        CopyAddressCommand = new RelayCommand(CopyAddress, () => !_isClosing && !BindsAllInterfaces);

        ToggleCaptureCommand = new AsyncCommand(
            ToggleCaptureAsync,
            CanToggleCapture,
            ReportError);
    }

    public ActivityHistory History { get; } = new();

    public event Action<StreamSettings>? SettingsApplied;
    public event PropertyChangedEventHandler? PropertyChanged;

    public AsyncCommand ToggleCaptureCommand { get; }

    public RelayCommand ApplySettingsCommand { get; }
    public RelayCommand CopyAddressCommand { get; }

    public IReadOnlyList<uint> FrameRates { get; } = [30, 60, 120];
    public IReadOnlyList<DisplayOption> Displays { get; private set; } = [];
    public string DisplayCaption => SelectedDisplay?.Caption ?? "디스플레이 선택 필요";

    public DisplayOption? SelectedDisplay
    {
        get => _selectedDisplay;
        set
        {
            if (_selectedDisplay == value)
            {
                return;
            }

            _selectedDisplay = value;
            OnPropertyChanged();
            OnPropertyChanged(nameof(DisplayCaption));
            OnDraftChanged();
        }
    }


    public void RestoreSettings(SharingSettings settings)
    {
        _preferredDisplay = settings.DisplayName;
        _initialSelection = true;
        _applied = new StreamSettings(settings.BindAddress, settings.Port, settings.TargetFps, settings.BitrateMbps, null);
        BindAddress = settings.BindAddress;
        Port = settings.Port.ToString(CultureInfo.InvariantCulture);
        SelectedFps = settings.TargetFps;
        TargetBitrateMbps = settings.BitrateMbps;
        OnPropertyChanged(nameof(ServerEndpoint));
        OnPropertyChanged(nameof(BindsAllInterfaces));
        if (Displays.Count != 0)
        {
            UpdateDisplays(Displays.Select(item => item.Display).ToArray());
        }
    }

    public void UpdateDisplays(IReadOnlyList<ServerDisplay> displays, string? queryError = null)
    {
        var options = displays.Select(display => new DisplayOption(display)).ToArray();
        var previous = SelectedDisplay?.Display;
        var selected = previous is null ? null : options.FirstOrDefault(item => item.Display.IsSameOutput(previous));

        // 최초 로드 이후에는 선택한 출력이 사라져도 다른 화면으로 전환하지 않는다.
        if (_initialSelection)
        {
            selected = options.Where(item => item.Display.RotationDegrees == 0)
                .OrderByDescending(item => item.Display.DeviceName == _preferredDisplay)
                .ThenByDescending(item => item.Display.IsPrimary)
                .FirstOrDefault();

            _initialSelection = selected is null;
            _applied = _applied with { Display = selected?.Display };
        }
        else if (_applied.Display is { } applied)
        {
            _applied = _applied with { Display = displays.FirstOrDefault(applied.IsSameOutput) };
        }

        // ItemsSource 교체 시 ComboBox가 기존 선택을 해제한 뒤 새 항목을 선택한다.
        Displays = options;
        OnPropertyChanged(nameof(Displays));
        SelectedDisplay = selected;
        OnDraftChanged();

        if (queryError is not null)
        {
            SettingsFeedback = queryError;
        }
        else if (options.Length == 0)
        {
            SettingsFeedback = "공유 가능한 디스플레이를 찾지 못했습니다.";
        }
        else if (selected is null)
        {
            SettingsFeedback = "공유할 디스플레이를 선택해 주세요.";
        }
    }

    public uint SelectedFps
    {
        get => _selectedFps;
        set
        {
            if (_selectedFps != value)
            {
                _selectedFps = value;
                OnPropertyChanged();
                OnDraftChanged();
            }
        }
    }

    public bool BindsAllInterfaces => _applied.BindAddress == IPAddress.Any.ToString();

    public string ServerEndpoint => $"{_applied.BindAddress}:{_applied.Port}";

    public string TargetFpsText => IsCapturing ? _applied.TargetFps.ToString(CultureInfo.InvariantCulture) : "—";

    public uint TargetBitrateMbps
    {
        get => _targetBitrateMbps;
        set
        {
            if (_targetBitrateMbps == value)
            {
                return;
            }

            _targetBitrateMbps = value;
            OnPropertyChanged();
            OnDraftChanged();
        }
    }

    public string TargetBitrateText => IsCapturing ? _applied.BitrateMbps.ToString(CultureInfo.InvariantCulture) : "—";

    public string SettingsFeedback
    {
        get => _settingsFeedback;
        private set
        {
            _settingsFeedback = value;
            OnPropertyChanged();
        }
    }

    private bool HasChanges =>
        BindAddress != _applied.BindAddress ||
        Port != _applied.Port.ToString(CultureInfo.InvariantCulture) ||
        SelectedFps != _applied.TargetFps ||
        TargetBitrateMbps != _applied.BitrateMbps ||
        SelectedDisplay?.Display != _applied.Display;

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
            OnDraftChanged();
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
            OnDraftChanged();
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
        }
    }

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

    public void RecordActivities(IReadOnlyList<ServerActivity> entries, uint dropped)
    {
        if (dropped != 0)
        {
            History.Add(ActivitySeverity.Warning, $"기기 활동 기록 {dropped}건이 누락되었습니다.");
        }

        foreach (var item in entries)
        {
            var (severity, message) = item.Kind switch
            {
                ServerActivityKind.Connected => (ActivitySeverity.Success, "기기 연결 완료"),
                ServerActivityKind.Disconnected => (ActivitySeverity.Information, "기기 연결 종료"),
                ServerActivityKind.Removed => (ActivitySeverity.Information, "기기 연결을 해제했습니다."),
                ServerActivityKind.ReadyTimeout => (ActivitySeverity.Warning, "연결 준비 시간이 초과되었습니다."),
                ServerActivityKind.HeartbeatTimeout => (ActivitySeverity.Warning, "기기 응답 시간이 초과되었습니다."),
                ServerActivityKind.Backlog => (ActivitySeverity.Warning, "송신 지연으로 연결을 종료했습니다."),
                ServerActivityKind.ProtocolError => (ActivitySeverity.Warning, "통신 규약 오류로 연결을 종료했습니다."),
                ServerActivityKind.PreparationEnded => (ActivitySeverity.Information, "준비 중에 연결이 종료되었습니다."),
                ServerActivityKind.SendFailed => (ActivitySeverity.Warning, "데이터 전송에 실패했습니다."),
                _ => (ActivitySeverity.Warning, "네트워크 연결이 중단되었습니다.")
            };
            History.Add(severity, message, $"{item.DeviceName}  {item.Endpoint}".TrimEnd(), item.Timestamp);
        }
    }

    public void UpdateCaptureState(ServerCaptureState state, int result, uint clientCount,
        int renderResult = 0, SessionError error = default)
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

        var previous = _captureState;
        _captureState = state;

        if (state == ServerCaptureState.Running && _applied.Display is { } display)
        {
            History.Add(ActivitySeverity.Success, "화면 공유를 시작했습니다.",
                $"{new DisplayOption(display).Caption} · {_applied.TargetFps} fps · {_applied.BitrateMbps} Mbps");
        }
        else if (state == ServerCaptureState.Idle && previous is ServerCaptureState.Stopping or ServerCaptureState.Running)
        {
            History.Add(ActivitySeverity.Information, "화면 공유를 중지했습니다.");
        }

        if (state == ServerCaptureState.Faulted)
        {
            var message = result switch
            {
                _ when renderResult < 0 => "화면 출력 장치에 오류가 발생했습니다.",
                _ when error.Source == SessionErrorSource.EncoderInit => "인코더를 초기화하지 못했습니다. GPU와 드라이버를 확인해 주세요.",
                _ when error.Source == SessionErrorSource.Encoder => "영상 인코딩이 중단되었습니다. 다시 시작해 주세요.",
                _ when error.Source == SessionErrorSource.SharedFrame => result == unchecked((int)0x800705B4)
                    ? "미리보기 영상 처리 시간이 초과되었습니다. 다시 시작해 주세요."
                    : "미리보기 프레임을 처리하지 못했습니다. 다시 시작해 주세요.",
                unchecked((int)0x800705B4) => "화면 공유 처리 시간이 초과되었습니다. 다시 시작해 주세요.",
                unchecked((int)0x887A0007) => "그래픽 장치가 초기화되어 화면 공유가 중단되었습니다. 다시 시작해 주세요.",
                unchecked((int)0x887A0005) => "캡처 장치 연결이 끊어졌습니다. 그래픽 장치를 확인해 주세요.",
                DxgiErrorAccessLost => "화면 캡처가 중단되었습니다.",
                InvalidFrameSize => "지원하지 않는 화면 크기입니다.",
                unchecked((int)0x80072740) => $"{_applied.Port} 포트가 이미 사용 중입니다.",
                _ when previous == ServerCaptureState.Starting => "화면 공유를 시작하지 못했습니다.",
                _ => "화면 공유가 중단되었습니다."
            };
            History.Add(ActivitySeverity.Error, message, error.Describe(result, renderResult));
            ErrorMessage = result switch
            {
                DxgiErrorAccessLost => $"{message} 디스플레이 설정과 잠금 상태를 확인한 후 ‘다시 시작’을 눌러 주세요.",
                InvalidFrameSize => $"{message} 해상도를 변경한 후 다시 시작해 주세요.",
                _ => message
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
        History.Add(ActivitySeverity.Error, error.Message);
    }

    private bool CanToggleCapture()
    {
        return _isReady && !_isClosing &&
               (IsCapturing || (CanEditSettings && SelectedDisplay?.Display.RotationDegrees == 0));
    }

    private async Task ToggleCaptureAsync()
    {
        ErrorMessage = string.Empty;

        if (_captureState == ServerCaptureState.Running)
        {
            await _stopSharingAsync();

            return;
        }

        // 설정 적용 버튼을 누르지 않고 시작해도 동일한 검사를 거친다.
        if (!TryApplySettings())
        {
            return;
        }

        SettingsFeedback = string.Empty;
        _startSharing(_applied);
    }

    private void OnDraftChanged()
    {
        SettingsFeedback = SelectedDisplay switch
        {
            null when Displays.Count == 0 => "디스플레이 목록을 새로 고쳐 주세요.",
            null => "공유할 디스플레이를 선택해 주세요.",
            { Display.RotationDegrees: > 0 } => "회전된 화면은 공유할 수 없습니다.",
            _ => string.Empty
        };
        ApplySettingsCommand.NotifyCanExecuteChanged();
        ToggleCaptureCommand.NotifyCanExecuteChanged();
    }

    private void CopyAddress()
    {
        try
        {
            _copyText(ServerEndpoint);
            SettingsFeedback = "서버 주소를 복사했습니다.";
        }
        catch (System.Runtime.InteropServices.ExternalException)
        {
            SettingsFeedback = "클립보드를 사용할 수 없습니다. 다시 시도해 주세요.";
        }
    }

    private bool TryApplySettings()
    {
        // 축약 주소가 의도치 않은 바인딩 주소로 변환되지 않도록 네 옥텟을 확인한다.
        string input = BindAddress.Trim();
        if (!IPAddress.TryParse(input, out IPAddress? address) ||
            address.AddressFamily != AddressFamily.InterNetwork ||
            address.ToString() != input)
        {
            SettingsFeedback = "올바른 IPv4 주소를 입력해 주세요.";

            return false;
        }

        if (!ushort.TryParse(
                Port.Trim(),
                NumberStyles.None,
                CultureInfo.InvariantCulture,
                out ushort port) ||
            port == 0)
        {
            SettingsFeedback = "포트는 1부터 65535까지 입력해 주세요.";

            return false;
        }

        if (!FrameRates.Contains(SelectedFps))
        {
            SettingsFeedback = "프레임률을 선택해 주세요.";
            return false;
        }

        if (SelectedDisplay is not { } selected || !Displays.Contains(selected) ||
            selected.Display.RotationDegrees != 0)
        {
            SettingsFeedback = "회전되지 않은 디스플레이를 선택해 주세요.";
            return false;
        }

        if (TargetBitrateMbps is < 4 or > 100)
        {
            SettingsFeedback = "비트레이트는 4~100 Mbps로 설정해 주세요.";
            return false;
        }

        _applied = new StreamSettings(input, port, SelectedFps, TargetBitrateMbps, selected.Display);
        BindAddress = input;
        Port = port.ToString(CultureInfo.InvariantCulture);
        OnPropertyChanged(nameof(ServerEndpoint));
        OnPropertyChanged(nameof(BindsAllInterfaces));
        ApplySettingsCommand.NotifyCanExecuteChanged();
        CopyAddressCommand.NotifyCanExecuteChanged();
        SettingsFeedback = "설정을 적용했습니다.";
        SettingsApplied?.Invoke(_applied);
        return true;
    }

    private void RefreshState()
    {
        OnPropertyChanged(nameof(CaptureState));
        OnPropertyChanged(nameof(IsCapturing));
        OnPropertyChanged(nameof(CanEditSettings));
        OnPropertyChanged(nameof(ActionText));
        OnPropertyChanged(nameof(StatusText));

        OnPropertyChanged(nameof(TargetFpsText));
        OnPropertyChanged(nameof(TargetBitrateText));
        ApplySettingsCommand.NotifyCanExecuteChanged();
        CopyAddressCommand.NotifyCanExecuteChanged();
        ToggleCaptureCommand.NotifyCanExecuteChanged();
    }

    private void OnPropertyChanged([CallerMemberName] string? propertyName = null)
    {
        PropertyChanged?.Invoke(this, new PropertyChangedEventArgs(propertyName));
    }
}
