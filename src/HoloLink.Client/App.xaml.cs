using System.Windows;
using HoloLink.Presentation;
using HoloLink.Presentation.Services;

namespace HoloLink.Client;

public partial class App : Application
{
    public ThemeService Theme { get; } = new();

    protected override void OnStartup(StartupEventArgs e)
    {
        base.OnStartup(e);

        if (!RuntimeStartup.TryInitialize())
        {
            Shutdown(1);
            return;
        }

        // UI 테마 적용
        Theme.Apply(AppTheme.Dark);

        MainWindow = new MainWindow();
        MainWindow.Show();
    }
}
