using System.Net;
using System.Net.Sockets;
using System.Text.Json;
using System.Text.Json.Serialization;
using HoloLink.Presentation.Services;

namespace HoloLink.Presentation.Settings;

public sealed class AppearanceSettings
{
    [JsonConverter(typeof(JsonStringEnumConverter<AppTheme>))]
    public AppTheme Theme { get; set; }
}

public sealed class GeneralSettings
{
    public bool RememberWindowPlacement { get; set; } = true;
    public bool ConfirmExit { get; set; } = true;
}

public abstract class AppSettings
{
    public const int CurrentVersion = 1;
    public int SchemaVersion => CurrentVersion;
    public AppearanceSettings Appearance { get; } = new();
    public GeneralSettings General { get; } = new();
    public WindowPlacement? Window { get; set; }

    [JsonIgnore]
    public abstract bool IsServer { get; }
    [JsonIgnore]
    public abstract bool RememberSession { get; set; }
    [JsonIgnore]
    public virtual bool AutoFullScreen { get; set; }

    public abstract void ForgetSession();

    // 일부 항목이 잘못되어도 다른 설정은 유지한다.
    internal void Load(JsonElement root)
    {
        var general = root.Field("general");
        General.RememberWindowPlacement = general.Flag("rememberWindowPlacement", true);
        General.ConfirmExit = general.Flag("confirmExit", true);
        Appearance.Theme = root.Field("appearance").Text("theme") == "Light" ? AppTheme.Light : AppTheme.Dark;

        if (General.RememberWindowPlacement)
        {
            Window = WindowPlacement.Read(root.Field("window"));
        }

        LoadSession(root);
    }

    protected abstract void LoadSession(JsonElement root);
}

public static class SettingsFields
{
    public static JsonElement Field(this JsonElement parent, string key) =>
        parent.ValueKind == JsonValueKind.Object && parent.TryGetProperty(key, out var item)
            ? item
            : default;

    public static string? Text(this JsonElement parent, string key) =>
        parent.Field(key) is { ValueKind: JsonValueKind.String } item ? item.GetString() : null;

    public static bool Flag(this JsonElement parent, string key, bool fallback) => parent.Field(key).ValueKind switch
    {
        JsonValueKind.True => true,
        JsonValueKind.False => false,
        _ => fallback
    };

    public static int? Number(this JsonElement parent, string key) =>
        parent.Field(key) is { ValueKind: JsonValueKind.Number } item && item.TryGetInt32(out int value)
            ? value
            : null;

    public static ushort Port(this JsonElement parent) =>
        parent.Number("port") is int port and > 0 and <= 65535 ? (ushort)port : (ushort)9000;

    public static string Address(this JsonElement parent, string key, bool allowAny)
    {
        var text = parent.Text(key);

        return IPAddress.TryParse(text, out var ip) && ip.AddressFamily == AddressFamily.InterNetwork &&
            ip.ToString() == text && (allowAny || !ip.Equals(IPAddress.Any))
            ? text
            : "127.0.0.1";
    }
}
