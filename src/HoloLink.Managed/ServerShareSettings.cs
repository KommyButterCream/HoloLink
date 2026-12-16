namespace HoloLink.Managed;

public sealed record ServerShareSettings(
    ServerDisplay Display,
    string BindAddress,
    ushort Port,
    uint TargetFps,
    uint BitrateMbps);
