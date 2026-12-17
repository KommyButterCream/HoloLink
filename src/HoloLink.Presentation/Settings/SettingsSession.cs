using System.Windows;
using HoloLink.Presentation.Activities;
using HoloLink.Presentation.Controls;
using HoloLink.Presentation.Services;

namespace HoloLink.Presentation.Settings;

// 실행 중인 앱마다 하나씩 유지하며 저장 실패가 영상 처리를 중단하지 않게 한다.
public sealed class SettingsSession<T> where T : AppSettings, new()
{
    private readonly JsonSettingsStore<T> _store;
    private readonly ThemeService _theme;
    private ActivityHistory? _history;
    private WindowPlacement? _placementAtReset;
    private string? _lastError;

    public T Value => _store.Value;

    public SettingsSession(ThemeService theme, string? root = null)
    {
        _store = new(root);
        _theme = theme;
        theme.Apply(Value.Appearance.Theme);
    }

    public void Initialize(Window owner, ActivityHistory history)
    {
        _history = history;
        if (_store.Notice is { } notice)
        {
            history.Add(ActivitySeverity.Warning, notice);
        }
        Value.Window?.Restore(owner);
    }

    public void Show(Window owner, Action reset)
    {
        var model = new SettingsViewModel(Value, _theme, Save, () =>
        {
            // 초기화 직후 종료해도 기존 창 위치가 다시 저장되지 않게 한다.
            _placementAtReset = WindowPlacement.Capture(owner);
            reset();
        });
        new SettingsWindow(model) { Owner = owner }.ShowDialog();
    }

    public string? Save(bool discardBackup = false)
    {
        if (!_store.Save(discardBackup))
        {
            if (_store.Notice is { } message && message != _lastError)
            {
                _history?.Add(ActivitySeverity.Warning, message);
            }
            _lastError = _store.Notice;
            return _lastError;
        }
        _lastError = null;
        return null;
    }

    public bool CanClose(Window owner, bool active, string message) =>
        !active || !Value.General.ConfirmExit ||
        MessageBox.Show(owner, message, "HoloLink 종료", MessageBoxButton.YesNo,
            MessageBoxImage.Question, MessageBoxResult.No) == MessageBoxResult.Yes;

    public void SavePlacement(Window owner)
    {
        if (Value.General.RememberWindowPlacement && WindowPlacement.Capture(owner) is { } placement &&
            placement != Value.Window && placement != _placementAtReset)
        {
            Value.Window = placement;
            Save();
        }
    }
}
