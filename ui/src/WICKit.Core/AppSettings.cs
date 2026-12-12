using System.Text.Json;

namespace WICKit.Core;

public enum ThemeChoice { System, Light, Dark }

/// <summary>Display of the Formats page: detailed rows (summary and extensions) or one dense line per family.</summary>
public enum FormatsView { Detailed, Compact }

/// <summary>User preferences, stored in %LOCALAPPDATA%\WICKit\app-settings.json (the app is portable and
/// may run from a read-only folder).</summary>
public sealed class AppSettings
{
    public string? CliPath { get; set; }
    public ThemeChoice Theme { get; set; } = ThemeChoice.System;

    /// <summary>Interface language: a code of <see cref="Languages.Supported"/>, or null to follow Windows.</summary>
    public string? Language { get; set; }

    /// <summary>Extensions the user asked for on the Formats page while the component they need was missing:
    /// component id (<c>ghostscript</c>) to extensions. Offered again once the component is detected.</summary>
    public Dictionary<string, List<string>> PendingComponentExtensions { get; set; } = [];

    /// <summary>Remembers <paramref name="extensions"/> as waiting for <paramref name="component"/>.</summary>
    public void AddPending(string component, IEnumerable<string> extensions)
    {
        if (!PendingComponentExtensions.TryGetValue(component, out var list))
            PendingComponentExtensions[component] = list = [];
        foreach (var e in extensions)
            if (!list.Contains(e, StringComparer.OrdinalIgnoreCase)) list.Add(e);
    }

    /// <summary>Forgets <paramref name="extensions"/> (all of the component's when null).</summary>
    public void RemovePending(string component, IEnumerable<string>? extensions = null)
    {
        if (!PendingComponentExtensions.TryGetValue(component, out var list)) return;
        if (extensions is null) list.Clear();
        else list.RemoveAll(x => extensions.Contains(x, StringComparer.OrdinalIgnoreCase));
        if (list.Count == 0) PendingComponentExtensions.Remove(component);
    }

    /// <summary>The first-launch wizard was finished or skipped: it is not shown again by itself (the État page can
    /// start it again).</summary>
    public bool WelcomeDone { get; set; }

    private static readonly JsonSerializerOptions Options = new() { WriteIndented = true };

    /// <summary>WICKIT_APP_SETTINGS overrides the file (tests and screenshots).</summary>
    public static string DefaultPath =>
        Environment.GetEnvironmentVariable("WICKIT_APP_SETTINGS") is { Length: > 0 } custom ? custom :
        Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData), "WICKit", "app-settings.json");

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

    /// <summary>How the Formats page shows the families: detailed or compact (remembered).</summary>
    public FormatsView FormatsView { get; set; } = FormatsView.Detailed;

    /// <summary>Icon pack choices made on the "Icônes et aperçu" page, kept while the pack is off:
    /// extensions left out, and whether the icon of programs is replaced too.</summary>
    public List<string> IconsExcluded { get; set; } = [];
    public bool IconsReplaceApps { get; set; }
}
