using System.Windows;

namespace HoloLink.Presentation.Controls;

public partial class MessageWindow : Window
{
    private MessageWindow(Window owner, string title, string message, string? action)
    {
        InitializeComponent();
        Owner = owner;
        Title = title;
        Message.Text = message;
        Tag = FindResource(action is null ? "ErrorIcon" : "WarningIcon");
        Accept.Content = action ?? "확인";
        Cancel.Visibility = action is null ? Visibility.Collapsed : Visibility.Visible;

        // 종료나 초기화는 Enter를 실수로 눌러도 실행되지 않게 한다.
        var initial = action is null ? Accept : Cancel;
        initial.IsDefault = true;
        Loaded += (_, _) => initial.Focus();
    }

    public static bool Confirm(Window owner, string title, string message, string action) =>
        new MessageWindow(owner, title, message, action).ShowDialog() == true;

    public static void ShowError(Window owner, string title, string message) =>
        new MessageWindow(owner, title, message, null).ShowDialog();

    private void OnAccept(object sender, RoutedEventArgs e) => DialogResult = true;
}
