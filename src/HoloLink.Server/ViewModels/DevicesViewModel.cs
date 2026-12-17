using System.Collections.ObjectModel;
using System.ComponentModel;
using HoloLink.Managed;

namespace HoloLink.Server.ViewModels;

internal sealed class DevicesViewModel : INotifyPropertyChanged
{
    public event PropertyChangedEventHandler? PropertyChanged;
    public ObservableCollection<DeviceRow> Devices { get; } = [];
    private int _lastCount;
    public string Summary => $"연결 {Devices.Count}대";
    public string EmptyMessage { get; private set; } = string.Empty;

    public void Update(IReadOnlyList<ConnectedDevice> snapshot)
    {
        // 목록 전체를 교체하지 않아 스크롤 위치와 버튼 포커스를 유지한다.
        for (int i = Devices.Count - 1; i >= 0; --i)
        {
            if (!snapshot.Any(item => item.Id == Devices[i].Device.Id))
            {
                Devices.RemoveAt(i);
            }
        }

        foreach (var item in snapshot)
        {
            var row = Devices.FirstOrDefault(entry => entry.Device.Id == item.Id);
            if (row is null)
            {
                Devices.Add(new DeviceRow(item));
            }
            else
            {
                row.Update(item);
            }
        }

        SetMessage(Devices.Count == 0 ? "연결된 기기가 없습니다." : string.Empty);
    }

    public void ShowError()
    {
        Devices.Clear();
        SetMessage("기기 목록을 불러오지 못했습니다. 다시 시도 중입니다.");
    }

    private void SetMessage(string message)
    {
        if (_lastCount != Devices.Count)
        {
            _lastCount = Devices.Count;
            PropertyChanged?.Invoke(this, new(nameof(Summary)));
        }
        if (EmptyMessage != message)
        {
            EmptyMessage = message;
            PropertyChanged?.Invoke(this, new(nameof(EmptyMessage)));
        }
    }
}

internal sealed class DeviceRow(ConnectedDevice device) : INotifyPropertyChanged
{
    public event PropertyChangedEventHandler? PropertyChanged;
    public ConnectedDevice Device { get; private set; } = device;
    public string Endpoint => Device.Address is null ? "주소 미확인" : $"{Device.Address}:{Device.Port}";
    public string Latency => Device.RoundTripTimeMs is double ms ? $"{ms:F2} ms" : "—";
    public string Duration => $"{(long)Device.ConnectedDuration.TotalHours:00}:{Device.ConnectedDuration.Minutes:00}:{Device.ConnectedDuration.Seconds:00}";
    public string StateText => Device.State switch
    {
        DeviceStreamState.AwaitingReady => "준비 중",
        DeviceStreamState.AwaitingIdr => "첫 화면 대기",
        DeviceStreamState.Streaming => "송출 중",
        _ => "상태 미확인"
    };

    public void Update(ConnectedDevice next)
    {
        var previous = Device;
        Device = next;
        if (previous.DisplayName != next.DisplayName)
        {
            PropertyChanged?.Invoke(this, new(nameof(Device)));
        }
        if (previous.State != next.State)
        {
            PropertyChanged?.Invoke(this, new(nameof(StateText)));
        }
        if (previous.RoundTripTimeMs != next.RoundTripTimeMs)
        {
            PropertyChanged?.Invoke(this, new(nameof(Latency)));
        }
        if ((long)previous.ConnectedDuration.TotalSeconds != (long)next.ConnectedDuration.TotalSeconds)
        {
            PropertyChanged?.Invoke(this, new(nameof(Duration)));
        }
    }
}
