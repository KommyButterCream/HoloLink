using System.Runtime.InteropServices;
using System.Text;

namespace HoloLink.Managed.Interop;

[StructLayout(LayoutKind.Sequential)]
internal unsafe struct NativeConnectedDevice
{
    public ulong Epoch;
    public ulong Generation;
    public ulong ConnectedMilliseconds;
    public ulong RoundTripMicroseconds;
    public uint Index;
    public fixed byte Address[4];
    public ushort Port;
    public DeviceStreamState State;
    public byte HasRoundTripTime;
    public fixed byte DeviceName[65];

    public ConnectedDevice ToManaged()
    {
        // 네이티브 버퍼의 수명과 무관하게 문자열을 소유한다.
        fixed (byte* name = DeviceName)
        {
            var bytes = new ReadOnlySpan<byte>(name, 65);
            int length = bytes.IndexOf((byte)0);

            return new ConnectedDevice(
                new DeviceConnectionId(Epoch, Index, Generation),
                Encoding.UTF8.GetString(bytes[..length]),
                Port == 0 ? null : $"{Address[0]}.{Address[1]}.{Address[2]}.{Address[3]}",
                Port, State, TimeSpan.FromMilliseconds((double)ConnectedMilliseconds),
                HasRoundTripTime == 0 ? null : RoundTripMicroseconds / 1000.0);
        }
    }
}
