using System.Windows;
using HoloLink.Presentation.Settings;

namespace HoloLink.Presentation.Controls;

public partial class SettingsWindow : Window
{
    public SettingsWindow(SettingsViewModel model)
    {
        InitializeComponent();
        DataContext = model;
    }

    private void OnDone(object sender, RoutedEventArgs e) => Close();

    private void OnReset(object sender, RoutedEventArgs e)
    {
        if (MessageBox.Show(this, "저장한 설정을 기본값으로 되돌릴까요? 진행 중인 공유와 연결은 유지됩니다.",
            "설정 초기화", MessageBoxButton.YesNo, MessageBoxImage.Question, MessageBoxResult.No) == MessageBoxResult.Yes)
        {
            ((SettingsViewModel)DataContext).Reset();
        }
    }
}
