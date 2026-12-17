namespace HoloLink.Managed;

public enum DeviceStreamState : byte
{
    AwaitingReady,
    AwaitingIdr,
    Streaming
}

// 동일한 인덱스가 재사용될 수 있으므로 세대 번호까지 함께 비교한다.
public readonly record struct DeviceConnectionId(ulong Epoch, uint Index, ulong Generation);

public sealed record ConnectedDevice(
    DeviceConnectionId Id,
    string DeviceName,
    string? Address,
    ushort Port,
    DeviceStreamState State,
    TimeSpan ConnectedDuration,
    double? RoundTripTimeMs)
{
    public string DisplayName => string.IsNullOrWhiteSpace(DeviceName)
        ? Address ?? "알 수 없는 기기"
        : DeviceName;
}
