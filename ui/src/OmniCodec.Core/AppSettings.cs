using System.Text.Json;

namespace OmniCodec.Core;

public enum ThemeChoice { System, Light, Dark }

/// <summary>User preferences, stored in %LOCALAPPDATA%\OmniCodec\app-settings.json (the app is portable and
/// may run from a read-only folder).</summary>
public sealed class AppSettings
{
    public string? CliPath { get; set; }
    public ThemeChoice Theme { get; set; } = ThemeChoice.System;

    private static readonly JsonSerializerOptions Options = new() { WriteIndented = true };

    /// <summary>OMNICODEC_APP_SETTINGS overrides the file (tests and screenshots).</summary>
    public static string DefaultPath =>
        Environment.GetEnvironmentVariable("OMNICODEC_APP_SETTINGS") is { Length: > 0 } custom ? custom :
        Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData), "OmniCodec", "app-settings.json");

    public static AppSettings Load(string? path = null)
    {
        path ??= DefaultPath;
        try
        {
            if (File.Exists(path))
                return JsonSerializer.Deserialize<AppSettings>(File.ReadAllText(path), Options) ?? new AppSettings();
        }
        catch (Exception e) when (e is IOException or JsonException or UnauthorizedAccessException) { }
        return new AppSettings();
    }

    public void Save(string? path = null)
    {
        path ??= DefaultPath;
        try
        {
            Directory.CreateDirectory(Path.GetDirectoryName(path)!);
            File.WriteAllText(path, JsonSerializer.Serialize(this, Options));
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException) { }
    }
}
