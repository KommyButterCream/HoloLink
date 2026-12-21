using System.Windows;
using System.Windows.Controls;

namespace HoloLink.Presentation.Controls;

public partial class TitleBar : UserControl
{
    public TitleBar()
    {
        InitializeComponent();
    }

    private void OnMinimize(object sender, RoutedEventArgs e)
    {
        SystemCommands.MinimizeWindow(Window.GetWindow(this));
    }

    private void OnToggleMaximize(object sender, RoutedEventArgs e)
    {
        var window = Window.GetWindow(this);

        if (window.WindowState == WindowState.Maximized)
        {
            SystemCommands.RestoreWindow(window);
        }
        else
        {
            SystemCommands.MaximizeWindow(window);
        }
    }

    private void OnClose(object sender, RoutedEventArgs e)
    {
        // 각 앱의 OnClosing에서 비동기 세션 종료를 마치도록 창에 닫기를 요청한다.
        SystemCommands.CloseWindow(Window.GetWindow(this));
    }
}
