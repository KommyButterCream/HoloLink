using System.Windows;
using HoloLink.Client.ViewModels;

namespace HoloLink.Client;

public partial class ConnectionWindow : Window
{
    public ConnectionWindow(ClientMainViewModel model)
    {
        InitializeComponent();
        // 메인 창의 통계와 연결 상태를 그대로 구독한다.
        DataContext = model;
    }
}
