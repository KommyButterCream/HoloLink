using System.Runtime.InteropServices;

namespace HoloLink.Managed.Interop;

// Runtime의 HoloLinkDisplayInfo와 필드 순서, 크기, 정렬을 맞춘다.
[StructLayout(LayoutKind.Sequential)]
internal unsafe struct NativeDisplayInfo
{
    private const int DeviceNameLength = 32;

    public ulong AdapterLuid;
    public nint Monitor;
    public uint OutputIndex;
    public int Left;
    public int Top;
    public uint Width;
    public uint Height;
    public uint RotationDegrees;
    public uint IsPrimary;
    public fixed char DeviceName[DeviceNameLength];

    public string ReadDeviceName()
    {
        fixed (char* name = DeviceName)
        {
            var buffer = new ReadOnlySpan<char>(name, DeviceNameLength);
            int end = buffer.IndexOf('\0');

            return new string(end < 0 ? buffer : buffer[..end]);
        }
    }
}

[StructLayout(LayoutKind.Sequential)]
internal unsafe struct NativeServerConfig
{
    public NativeDisplayInfo Display;
    public uint TargetFps;
    public uint BitrateBps;
    public byte* BindAddress;
    public ushort Port;
}
