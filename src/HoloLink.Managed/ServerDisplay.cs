using HoloLink.Managed.Interop;

namespace HoloLink.Managed;

public sealed class ServerDisplay
{
    // 출력 순서가 바뀌어도 Runtime이 원래 선택한 모니터인지 확인할 수 있게 보존한다.
    internal NativeDisplayInfo Snapshot { get; }

    internal ServerDisplay(NativeDisplayInfo display)
    {
        Snapshot = display;
        DeviceName = display.ReadDeviceName();
    }

    public string DeviceName { get; }
    public uint OutputIndex => Snapshot.OutputIndex;
    public int Left => Snapshot.Left;
    public int Top => Snapshot.Top;
    public uint Width => Snapshot.Width;
    public uint Height => Snapshot.Height;
    public uint RotationDegrees => Snapshot.RotationDegrees;
    public bool IsPrimary => Snapshot.IsPrimary != 0;

    // 출력 인덱스와 해상도는 모니터 배치가 바뀌면 달라질 수 있다.
    public bool IsSameOutput(ServerDisplay other) =>
        Snapshot.AdapterLuid == other.Snapshot.AdapterLuid &&
        Snapshot.Monitor == other.Snapshot.Monitor &&
        DeviceName == other.DeviceName;
}
