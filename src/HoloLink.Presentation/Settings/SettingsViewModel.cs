using System.ComponentModel;
using HoloLink.Presentation.Services;

namespace HoloLink.Presentation.Settings;

public sealed class SettingsViewModel(
    AppSettings settings,
    ThemeService theme,
    Func<bool, string?> save,
    Action reset)
    : INotifyPropertyChanged
{
    public event PropertyChangedEventHandler? PropertyChanged;

    public bool IsServer => settings.IsServer;
    public string ExitLabel => IsServer ? "공유 중 종료 확인" : "연결 중 종료 확인";
    public string Section => IsServer ? "화면 공유" : "서버 연결";
    public string RememberLabel => IsServer ? "마지막 송출 설정 기억" : "마지막 서버 주소 기억";
    public string? Error { get; private set; }

    public bool Dark
    {
        get => settings.Appearance.Theme == AppTheme.Dark;
        set
        {
            if (value && !Dark)
                ApplyTheme(AppTheme.Dark);
        }
    }

    public bool Light
    {
        get => !Dark;
        set
        {
            if (value && !Light)
                ApplyTheme(AppTheme.Light);
        }
    }

    private void ApplyTheme(AppTheme selected)
    {
        settings.Appearance.Theme = selected;

        theme.Apply(selected);

        Commit();
    }

    public bool RememberWindow
    {
        get => settings.General.RememberWindowPlacement;
        set
        {
            if (RememberWindow == value)
                return;

            settings.General.RememberWindowPlacement = value;

            if (!value)
                settings.Window = null;

            Commit(!value);
        }
    }

    public bool ConfirmExit
    {
        get => settings.General.ConfirmExit;
        set
        {
            if (ConfirmExit == value)
                return;

            settings.General.ConfirmExit = value;

            Commit();
        }
    }

    public bool RememberSession
    {
        get => settings.RememberSession;
        set
        {
            if (RememberSession == value)
                return;

            settings.RememberSession = value;

            if (!value)
                settings.ForgetSession();

            Commit(!value);
        }
    }

    public bool AutoFullScreen
    {
        get => settings.AutoFullScreen;
        set
        {
            if (AutoFullScreen == value)
                return;

            settings.AutoFullScreen = value;

            Commit();
        }
    }

    public void Reset()
    {
        settings.Appearance.Theme = AppTheme.Dark;
        settings.General.RememberWindowPlacement = true;
        settings.General.ConfirmExit = true;
        settings.Window = null;
        settings.RememberSession = true;
        settings.AutoFullScreen = false;
        settings.ForgetSession();

        theme.Apply(AppTheme.Dark);
        reset();

        Commit(true);
    }

    private void Commit(bool discardBackup = false)
    {
        Error = save(discardBackup);

        PropertyChanged?.Invoke(this, new(string.Empty));
    }
}
