using HoloLink.Managed;

namespace HoloLink.Server.Models;

public sealed class DisplayOption(ServerDisplay display)
{
    public ServerDisplay Display { get; } = display;

    public string Caption
    {
        get
        {
            // Windows 장치 이름의 번호와 DXGI 열거 순서는 다를 수 있다.
            const string prefix = @"\\.\DISPLAY";
            string name = Display.DeviceName;
            if (name.StartsWith(prefix, StringComparison.OrdinalIgnoreCase))
            {
                name = $"디스플레이 {name[prefix.Length..]}";
            }

            return $"{name} · {Display.Width} × {Display.Height}";
        }
    }

    public string Label => Display.RotationDegrees != 0
        ? $"{Caption} (회전)"
        : Display.IsPrimary ? $"{Caption} (주)" : Caption;
}
