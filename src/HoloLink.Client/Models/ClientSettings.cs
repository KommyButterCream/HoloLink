using System.Text.Json;
using System.Text.Json.Serialization;
using HoloLink.Presentation.Settings;

namespace HoloLink.Client.Models;

public sealed class ConnectionSettings
{
    public bool RememberEndpoint { get; set; } = true;
    public string ServerAddress { get; set; } = "127.0.0.1";
    public ushort Port { get; set; } = 9000;
    public bool AutoFullScreen { get; set; }
}

public sealed class ClientSettings : AppSettings
{
    public ConnectionSettings Connection { get; } = new();
    [JsonIgnore] public override bool IsServer => false;
    [JsonIgnore] public override bool RememberSession
    {
        get => Connection.RememberEndpoint;
        set => Connection.RememberEndpoint = value;
    }
    [JsonIgnore] public override bool AutoFullScreen
    {
        get => Connection.AutoFullScreen;
        set => Connection.AutoFullScreen = value;
    }

    public override void ForgetSession()
    {
        Connection.ServerAddress = "127.0.0.1";
        Connection.Port = 9000;
    }

    protected override void LoadSession(JsonElement root)
    {
        var item = root.Field("connection");
        AutoFullScreen = item.Flag("autoFullScreen", false);
        RememberSession = item.Flag("rememberEndpoint", true);
        if (RememberSession)
        {
            Connection.ServerAddress = item.Address("serverAddress", false);
            Connection.Port = item.Port();
        }
    }
}
