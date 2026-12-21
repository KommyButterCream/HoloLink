using System.Runtime.InteropServices;
using System.Text;

namespace HoloLink.Managed.Interop;

[StructLayout(LayoutKind.Sequential)]
internal unsafe struct NativeServerActivity
{
    public long UnixMilliseconds;
    public ServerActivityKind Kind;
    public fixed byte Address[4];
    public ushort Port;
    public fixed byte Name[65];

    public ServerActivity ToManaged()
    {
        fixed (byte* name = Name)
        {
            var bytes = new ReadOnlySpan<byte>(name, 65);
            string label = Encoding.UTF8.GetString(bytes[..bytes.IndexOf((byte)0)]);
            string address = $"{Address[0]}.{Address[1]}.{Address[2]}.{Address[3]}";

            if (string.IsNullOrWhiteSpace(label))
            {
                label = Port == 0 ? "알 수 없는 기기" : address;
            }

            return new ServerActivity(DateTimeOffset.FromUnixTimeMilliseconds(UnixMilliseconds),
                Kind, label, Port == 0 ? string.Empty : $"{address}:{Port}");
        }
    }
}
