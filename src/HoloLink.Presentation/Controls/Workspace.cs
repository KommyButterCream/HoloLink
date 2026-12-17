using System.Windows;
using System.Windows.Controls;
using System.Windows.Input;

namespace HoloLink.Presentation.Controls;

/// <summary>
/// 중앙 영상은 Content에 두고 역할별 버튼과 설정 패널은 별도 영역에 배치한다.
/// </summary>
public sealed class Workspace : ContentControl
{
    public static readonly RoutedCommand ShowSettings = new(nameof(ShowSettings), typeof(Workspace));
    public static readonly RoutedCommand ShowHistory = new(nameof(ShowHistory), typeof(Workspace));
    public static readonly RoutedCommand ShowDetails = new(nameof(ShowDetails), typeof(Workspace));

    public static readonly DependencyProperty RoleProperty =
        DependencyProperty.Register(nameof(Role), typeof(VideoHostRole), typeof(Workspace));

    public VideoHostRole Role
    {
        get => (VideoHostRole)GetValue(RoleProperty);
        set => SetValue(RoleProperty, value);
    }

    public static readonly DependencyProperty VideoTitleProperty =
        DependencyProperty.Register(nameof(VideoTitle), typeof(string), typeof(Workspace));

    public string? VideoTitle
    {
        get => (string?)GetValue(VideoTitleProperty);
        set => SetValue(VideoTitleProperty, value);
    }

    public static readonly DependencyProperty PrimaryActionProperty =
        DependencyProperty.Register(nameof(PrimaryAction), typeof(UIElement), typeof(Workspace));

    public UIElement? PrimaryAction
    {
        get => (UIElement?)GetValue(PrimaryActionProperty);
        set => SetValue(PrimaryActionProperty, value);
    }

    public static readonly DependencyProperty StatusBadgeProperty =
        DependencyProperty.Register(nameof(StatusBadge), typeof(UIElement), typeof(Workspace));

    public UIElement? StatusBadge
    {
        get => (UIElement?)GetValue(StatusBadgeProperty);
        set => SetValue(StatusBadgeProperty, value);
    }

    public static readonly DependencyProperty VideoCaptionProperty =
        DependencyProperty.Register(nameof(VideoCaption), typeof(UIElement), typeof(Workspace));

    public UIElement? VideoCaption
    {
        get => (UIElement?)GetValue(VideoCaptionProperty);
        set => SetValue(VideoCaptionProperty, value);
    }

    public static readonly DependencyProperty MetricsProperty =
        DependencyProperty.Register(nameof(Metrics), typeof(UIElement), typeof(Workspace));

    public UIElement? Metrics
    {
        get => (UIElement?)GetValue(MetricsProperty);
        set => SetValue(MetricsProperty, value);
    }

    public static readonly DependencyProperty PanelActionProperty =
        DependencyProperty.Register(nameof(PanelAction), typeof(UIElement), typeof(Workspace));

    public UIElement? PanelAction
    {
        get => (UIElement?)GetValue(PanelActionProperty);
        set => SetValue(PanelActionProperty, value);
    }

    public static readonly DependencyProperty SettingsPanelProperty =
        DependencyProperty.Register(nameof(SettingsPanel), typeof(UIElement), typeof(Workspace));

    public UIElement? SettingsPanel
    {
        get => (UIElement?)GetValue(SettingsPanelProperty);
        set => SetValue(SettingsPanelProperty, value);
    }
}
