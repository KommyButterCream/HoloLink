using System.Globalization;
using System.Windows;
using System.Windows.Data;
using HoloLink.Presentation.Activities;

namespace HoloLink.Presentation.Controls;

public partial class ActivityWindow : Window
{
    public ActivityWindow(ActivityHistory history)
    {
        InitializeComponent();
        DataContext = history;

        // 창마다 별도 뷰를 만들어 다시 열어도 그룹 설정이 누적되지 않게 한다.
        var view = new ListCollectionView(history.Entries);
        view.GroupDescriptions.Add(new PropertyGroupDescription(nameof(ActivityEntry.Date)));
        HistoryList.ItemsSource = view;
        Closed += (_, _) => view.DetachFromSourceCollection();
    }
}

public sealed class ActivityDateConverter : IValueConverter
{
    public object Convert(object value, Type targetType, object parameter, CultureInfo culture)
    {
        if (value is not DateTime date)
        {
            return string.Empty;
        }

        return (DateTime.Today - date).Days switch
        {
            0 => "오늘",
            1 => "어제",
            _ => date.ToString("yyyy.MM.dd", culture)
        };
    }

    public object ConvertBack(object value, Type targetType, object parameter, CultureInfo culture)
        => Binding.DoNothing;
}
