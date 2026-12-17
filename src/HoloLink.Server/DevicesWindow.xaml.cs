using System.Runtime.InteropServices;
using System.Windows;
using System.Windows.Threading;
using HoloLink.Presentation;
using HoloLink.Server.ViewModels;

namespace HoloLink.Server;

public partial class DevicesWindow : Window
{
    private readonly NativeVideoHost _host;
    private readonly DevicesViewModel _model = new();
    private readonly DispatcherTimer _timer = new(DispatcherPriority.Background)
    {
        Interval = TimeSpan.FromSeconds(1)
    };

    public DevicesWindow(NativeVideoHost host)
    {
        InitializeComponent();
        _host = host;
        DataContext = _model;
        _timer.Tick += Refresh;
        Loaded += (_, _) =>
        {
            _host.CaptureStateChanged += Refresh;
            Refresh(this, EventArgs.Empty);
            _timer.Start();
        };
        Closed += (_, _) =>
        {
            _timer.Stop();
            _timer.Tick -= Refresh;
            _host.CaptureStateChanged -= Refresh;
        };
    }

    private void Refresh(object? sender, EventArgs e)
    {
        try
        {
            _model.Update(_host.GetConnectedDevices());
        }
        catch (COMException)
        {
            _model.ShowError();
        }
    }

    private void OnDisconnect(object sender, RoutedEventArgs e)
    {
        if (sender is not FrameworkElement { DataContext: DeviceRow row })
        {
            return;
        }

        // 확인 중 목록이 변경되어도 처음 선택한 연결만 해제한다.
        var device = row.Device;
        if (MessageBox.Show(this, $"{device.DisplayName} 기기의 화면 수신을 종료할까요?",
            "연결 해제", MessageBoxButton.YesNo, MessageBoxImage.Question, MessageBoxResult.No) != MessageBoxResult.Yes)
        {
            return;
        }

        try
        {
            _host.DisconnectDevice(device.Id);
            Refresh(this, EventArgs.Empty);
        }
        catch (COMException error)
        {
            MessageBox.Show(this, error.Message, "연결 해제", MessageBoxButton.OK, MessageBoxImage.Warning);
        }
    }
}
