using System.Collections.ObjectModel;
using HoloLink.Presentation.Mvvm;

namespace HoloLink.Presentation.Activities;

// 메인 ViewModel이 소유하며 UI 스레드에서만 변경한다.
public sealed class ActivityHistory
{
    private const int Limit = 200;
    private readonly ObservableCollection<ActivityEntry> _entries = [];

    public ActivityHistory()
    {
        Entries = new(_entries);

        ClearCommand = new RelayCommand(Clear, () => _entries.Count > 0);
    }

    public ReadOnlyObservableCollection<ActivityEntry> Entries { get; }
    public RelayCommand ClearCommand { get; }

    public void Add(ActivitySeverity severity, string message, string? detail = null, DateTimeOffset? timestamp = null)
    {
        var entry = new ActivityEntry(timestamp ?? DateTimeOffset.UtcNow, severity, message, detail);

        // 일괄 수신한 네이티브 기록은 UI 알림 시각보다 먼저 발생했을 수 있다.
        int index = 0;

        while (index < _entries.Count && _entries[index].Timestamp > entry.Timestamp)
        {
            ++index;
        }

        _entries.Insert(index, entry);

        if (_entries.Count > Limit)
        {
            _entries.RemoveAt(Limit);
        }

        if (_entries.Count == 1)
        {
            ClearCommand.NotifyCanExecuteChanged();
        }
    }

    public void Clear()
    {
        _entries.Clear();

        ClearCommand.NotifyCanExecuteChanged();
    }
}
