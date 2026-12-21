using System.Windows;

namespace HoloLink.Presentation.Services;

public enum AppTheme
{
    Dark,
    Light
}

public sealed class ThemeService
{
    private ResourceDictionary? _palette;

    public AppTheme CurrentTheme { get; private set; } = AppTheme.Dark;

    public void Apply(AppTheme theme)
    {
        var app = Application.Current;
        app.Dispatcher.VerifyAccess();

        if (_palette is not null && CurrentTheme == theme)
        {
            return;
        }

        if (!Enum.IsDefined(theme))
        {
            throw new ArgumentOutOfRangeException(nameof(theme));
        }

        // 새 사전을 먼저 로드해 실패해도 기존 화면의 색상을 유지한다.
        var next = new ResourceDictionary
        {
            Source = new Uri($"/HoloLink.Presentation;component/Themes/{theme}.xaml", UriKind.Relative)
        };

        // 창 배경도 브러시와 같은 시점에 갱신한다.
        next["WindowTheme"] = theme;

        // 공통 크기와 스타일은 유지하고 이 서비스가 등록한 색상 사전만 교체한다.
        var dictionaries = app.Resources.MergedDictionaries;

        if (_palette is null)
        {
            dictionaries.Add(next);
        }
        else
        {
            dictionaries[dictionaries.IndexOf(_palette)] = next;
        }

        _palette = next;
        CurrentTheme = theme;
    }
}
