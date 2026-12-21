using System.Runtime.InteropServices;
using System.Windows;
using System.Windows.Interop;
using System.Windows.Media;
using HoloLink.Presentation.Services;
using static HoloLink.Presentation.Interop.DwmNativeMethods;

namespace HoloLink.Presentation.Interop;

public static class WindowBackdrop
{
    public static readonly DependencyProperty RoundCornersProperty =
        DependencyProperty.RegisterAttached("RoundCorners", typeof(bool), typeof(WindowBackdrop),
            new PropertyMetadata(false));

    public static bool GetRoundCorners(Window window) => (bool)window.GetValue(RoundCornersProperty);

    public static void SetRoundCorners(Window window, bool value) => window.SetValue(RoundCornersProperty, value);

    // 테마 리소스가 교체되면 이미 열린 창도 같은 경로로 DWM 설정을 갱신한다.
    public static readonly DependencyProperty ThemeProperty =
        DependencyProperty.RegisterAttached(
        "Theme",
        typeof(AppTheme?),
        typeof(WindowBackdrop),
        new PropertyMetadata(null, OnThemeChanged));

    public static AppTheme? GetTheme(Window window) => (AppTheme?)window.GetValue(ThemeProperty);

    public static void SetTheme(Window window, AppTheme? value) => window.SetValue(ThemeProperty, value);

    private static void OnThemeChanged(DependencyObject sender, DependencyPropertyChangedEventArgs e)
    {
        if (sender is not Window window)
        {
            return;
        }

        if (e.NewValue is null)
        {
            window.SourceInitialized -= OnSourceInitialized;
            window.StateChanged -= UpdateInsets;
            window.SizeChanged -= UpdateInsets;
            return;
        }

        if (e.OldValue is null)
        {
            window.SourceInitialized += OnSourceInitialized;
            window.StateChanged += UpdateInsets;
            window.SizeChanged += UpdateInsets;
        }

        if (new WindowInteropHelper(window).Handle != 0)
        {
            Apply(window);
        }
    }

    private static void OnSourceInitialized(object? sender, EventArgs e)
    {
        // 창 핸들이 만들어진 뒤에만 네이티브 속성을 설정할 수 있다.
        var window = (Window)sender!;
        Apply(window);
        UpdateInsets(window, e);
    }

    private static void Apply(Window window)
    {
        var hwnd = new WindowInteropHelper(window).Handle;
        bool mica = false;

        if (OperatingSystem.IsWindowsVersionAtLeast(10, 0, 22000))
        {
            int dark = GetTheme(window) == AppTheme.Dark ? 1 : 0;
            DwmSetWindowAttribute(hwnd, WindowAttribute.UseImmersiveDarkMode, dark, sizeof(int));

            if (GetRoundCorners(window))
            {
                // 실제 창 모서리는 DWM이 자르고 테두리는 WPF가 한 번만 그린다.
                DwmSetWindowAttribute(hwnd, WindowAttribute.WindowCornerPreference, RoundWindowCorners, sizeof(int));
                DwmSetWindowAttribute(hwnd, WindowAttribute.BorderColor, NoBorderColor, sizeof(int));
            }

            if (OperatingSystem.IsWindowsVersionAtLeast(10, 0, 22621) && !SystemParameters.HighContrast)
            {
                mica = DwmSetWindowAttribute(
                    hwnd,
                    WindowAttribute.SystemBackdropType,
                    MainWindowBackdrop,
                    sizeof(int)) >= 0;
            }
        }

        // 창 전체를 투명 창으로 만들지 않고 DWM 배경이 보이는 부분만 비운다.
        if (mica)
        {
            window.Background = Brushes.Transparent;
        }
        else
        {
            window.SetResourceReference(Window.BackgroundProperty, "WindowBackgroundBrush");
        }
    }

    private static void UpdateInsets(object? sender, EventArgs e)
    {
        var window = (Window)sender!;
        Thickness padding = default;

        if (window.WindowState == WindowState.Maximized)
        {
            // 최대화 시 작업 영역 밖으로 넘어간 프레임만큼만 콘텐츠를 안쪽으로 옮긴다.
            var hwnd = new WindowInteropHelper(window).Handle;
            const uint nearest = 2;
            var info = new MonitorInfo { Size = Marshal.SizeOf<MonitorInfo>() };

            if (hwnd != 0 && GetMonitorInfoW(MonitorFromWindow(hwnd, nearest), ref info)
                && GetWindowRect(hwnd, out var rect))
            {
                var dpi = VisualTreeHelper.GetDpi(window);
                padding = new Thickness(
                    Math.Max(0, info.Work.Left - rect.Left) / dpi.DpiScaleX,
                    Math.Max(0, info.Work.Top - rect.Top) / dpi.DpiScaleY,
                    Math.Max(0, rect.Right - info.Work.Right) / dpi.DpiScaleX,
                    Math.Max(0, rect.Bottom - info.Work.Bottom) / dpi.DpiScaleY);
            }
        }

        window.Padding = padding;
    }
}
