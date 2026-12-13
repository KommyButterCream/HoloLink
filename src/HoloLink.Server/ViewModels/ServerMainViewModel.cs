using System.ComponentModel;
using System.Runtime.CompilerServices;
using HoloLink.Managed;
using HoloLink.Presentation.Mvvm;

namespace HoloLink.Server.ViewModels;

public sealed class ServerMainViewModel : INotifyPropertyChanged
{
    private readonly Action _startCapture;
    private readonly Func<Task> _stopCaptureAsync;
    private PreviewCaptureState _captureState = PreviewCaptureState.Idle;
    private bool _isReady;
    private bool _isClosing;
    private string _errorMessage = string.Empty;

    public ServerMainViewModel(Action startCapture, Func<Task> stopCaptureAsync)
    {
        _startCapture = startCapture ?? throw new ArgumentNullException(nameof(startCapture));
        _stopCaptureAsync = stopCaptureAsync ?? throw new ArgumentNullException(nameof(stopCaptureAsync));

        ToggleCaptureCommand = new AsyncCommand(
            ToggleCaptureAsync,
            CanToggleCapture,
            ReportError);
    }

    public event PropertyChangedEventHandler? PropertyChanged;

    public AsyncCommand ToggleCaptureCommand { get; }
    public PreviewCaptureState CaptureState => _captureState;
    public bool IsCapturing => _captureState == PreviewCaptureState.Running;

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
                PreviewCaptureState.Starting => "시작 중...",
                PreviewCaptureState.Running => "캡처 중지",
                PreviewCaptureState.Stopping => "중지 중...",
                PreviewCaptureState.Faulted => "캡처 오류",
                _ => "캡처 시작"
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
                PreviewCaptureState.Idle => "대기 중",
                PreviewCaptureState.Starting => "캡처 시작 중",
                PreviewCaptureState.Running => "캡처 중",
                PreviewCaptureState.Stopping => "캡처 중지 중",
                PreviewCaptureState.Faulted => "오류",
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

    public void UpdateCaptureState(PreviewCaptureState state, int result)
    {
        // 요청 직후의 추정값 대신 영상 호스트가 전달한 실제 상태를 사용한다.
        _captureState = state;
        if (state == PreviewCaptureState.Faulted)
        {
            ErrorMessage = result < 0
                ? $"캡처가 중단되었습니다. HRESULT: 0x{result:X8}"
                : "캡처가 중단되었습니다.";
        }

        RefreshState();
    }

    public void ReportError(Exception error)
    {
        ErrorMessage = error.Message;
    }

    private bool CanToggleCapture()
    {
        return _isReady &&
               !_isClosing &&
               _captureState is PreviewCaptureState.Idle or PreviewCaptureState.Running;
    }

    private async Task ToggleCaptureAsync()
    {
        ErrorMessage = string.Empty;
        if (_captureState == PreviewCaptureState.Running)
        {
            await _stopCaptureAsync();
        }
        else
        {
            _startCapture();
        }
    }

    private void RefreshState()
    {
        OnPropertyChanged(nameof(CaptureState));
        OnPropertyChanged(nameof(IsCapturing));
        OnPropertyChanged(nameof(ActionText));
        OnPropertyChanged(nameof(StatusText));
        ToggleCaptureCommand.NotifyCanExecuteChanged();
    }

    private void OnPropertyChanged([CallerMemberName] string? propertyName = null)
    {
        PropertyChanged?.Invoke(this, new PropertyChangedEventArgs(propertyName));
    }
}
