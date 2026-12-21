namespace HoloLink.Managed;

// 네이티브 HoloLinkActivityKind와 값이 일치해야 한다.
public enum ServerActivityKind : uint
{
    Connected = 1,
    Disconnected,
    Removed,
    ReadyTimeout,
    HeartbeatTimeout,
    Backlog,
    ProtocolError,
    NetworkError,
    PreparationEnded,
    SendFailed
}

public readonly record struct ServerActivity(
    DateTimeOffset Timestamp, 
    ServerActivityKind Kind, 
    string DeviceName, 
    string Endpoint);
