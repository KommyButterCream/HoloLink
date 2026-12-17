using System.Text.Json;
using System.Text.Json.Serialization;
using HoloLink.Presentation.Settings;

namespace HoloLink.Server.Models;

public sealed record SharingSettings(
    bool RememberSettings = true, string BindAddress = "127.0.0.1", ushort Port = 9000,
    string? DisplayName = null, uint TargetFps = 60, uint BitrateMbps = 40);

public sealed class ServerSettings : AppSettings
{
    public SharingSettings Sharing { get; set; } = new();
    [JsonIgnore] public override bool IsServer => true;
    [JsonIgnore] public override bool RememberSession
    {
        get => Sharing.RememberSettings;
        set => Sharing = Sharing with { RememberSettings = value };
    }

    public override void ForgetSession() => Sharing = new(RememberSession);

    protected override void LoadSession(JsonElement root)
    {
        var item = root.Field("sharing");
        if (!item.Flag("rememberSettings", true))
        {
            Sharing = new(false);
            return;
        }

        Sharing = new(true, item.Address("bindAddress", true), item.Port(), item.Text("displayName"),
            item.Number("targetFps") is int fps and (30 or 60 or 120) ? (uint)fps : 60U,
            item.Number("bitrateMbps") is int rate and >= 4 and <= 100 ? (uint)rate : 40U);
    }
}
