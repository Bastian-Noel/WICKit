using System.Text.Json;
using System.Text.Json.Serialization;

namespace WICKit.Core;

// Data types of the wickit.exe JSON contract (docs/CLI_JSON.md, schema 1).
// Unknown fields are ignored; missing fields keep the defaults below (the contract allows extra
// fields but never removes one, so a missing field means a malformed or older document).

public sealed class StatusReport
{
    public int Schema { get; set; }
    public string? Version { get; set; }
    public RuntimeInfo Runtime { get; set; } = new();
    public List<ModuleInfo> Modules { get; set; } = [];
    public IconsInfo Icons { get; set; } = new();
    /// <summary>Explorer context menu "Convert to PNG / JPEG" (docs/WINDOWS_INTEGRATION.md §6.5).</summary>
    public ContextMenuInfo ContextMenu { get; set; } = new();
    /// <summary>WICKit in the Explorer "Open with" list (docs/WINDOWS_INTEGRATION.md §6.7).</summary>
    public OpenWithInfo OpenWith { get; set; } = new();
    /// <summary>WICKit decoders registered outside the current installation (kind previous or orphan).</summary>
    public List<OtherInstall> OtherInstalls { get; set; } = [];
}

public sealed class OtherInstall
{
    public const string KindPrevious = "previous";
    public const string KindOrphan = "orphan";

    /// <summary>"previous" (a folder with an install.json) or "orphan" (no install.json describes it).</summary>
    public string Kind { get; set; } = "";
    public string? InstallDir { get; set; }
    /// <summary>The folder has an install.json (a boolean in the current CLI).</summary>
    [JsonConverter(typeof(LooseBoolConverter))]
    public bool InstallJson { get; set; }
    public string? RuntimeVersion { get; set; }
    public List<string> Modules { get; set; } = [];
    public List<string> Extensions { get; set; } = [];
    public List<string> Dlls { get; set; } = [];
    [JsonConverter(typeof(LooseBoolConverter))]
    public bool DllsPresent { get; set; }

    [JsonIgnore] public bool IsPrevious => string.Equals(Kind, KindPrevious, StringComparison.OrdinalIgnoreCase);
    [JsonIgnore] public bool IsOrphan => string.Equals(Kind, KindOrphan, StringComparison.OrdinalIgnoreCase);
}

/// <summary>Reads a boolean that may be sent as a string (a path counts as true) or null (false).</summary>
public sealed class LooseBoolConverter : JsonConverter<bool>
{
    public override bool Read(ref Utf8JsonReader reader, Type typeToConvert, JsonSerializerOptions options) =>
        reader.TokenType switch
        {
            JsonTokenType.True => true,
            JsonTokenType.False or JsonTokenType.Null => false,
            JsonTokenType.String => !string.IsNullOrEmpty(reader.GetString()),
            JsonTokenType.Number => reader.GetDouble() != 0,
            _ => SkipFalse(ref reader),
        };

    private static bool SkipFalse(ref Utf8JsonReader reader) { reader.Skip(); return false; }

    public override void Write(Utf8JsonWriter writer, bool value, JsonSerializerOptions options) => writer.WriteBooleanValue(value);
}

/// <summary>Reads a string that may be sent as a number (WinVerifyTrust status as 0xHHHHHHHH or a number).</summary>
public sealed class LooseStringConverter : JsonConverter<string?>
{
    public override string? Read(ref Utf8JsonReader reader, Type typeToConvert, JsonSerializerOptions options) =>
        reader.TokenType switch
        {
            JsonTokenType.String => reader.GetString(),
            JsonTokenType.Number => reader.GetDouble().ToString(System.Globalization.CultureInfo.InvariantCulture),
            JsonTokenType.True => "true",
            JsonTokenType.False => "false",
            JsonTokenType.Null => null,
            _ => Skip(ref reader),
        };

    private static string? Skip(ref Utf8JsonReader reader) { reader.Skip(); return null; }

    public override void Write(Utf8JsonWriter writer, string? value, JsonSerializerOptions options) => writer.WriteStringValue(value);
}

public sealed class RuntimeInfo
{
    public bool Installed { get; set; }
    public string? Path { get; set; }
    public string? Version { get; set; }
    /// <summary>"portable" or "installer" (docs/INSTALLER.md §10.1); null when not installed or with an older CLI.</summary>
    public string? Mode { get; set; }
    /// <summary>The installed runtime is older than this CLI and this CLI is not the runtime's copy.</summary>
    public bool UpdateAvailable { get; set; }
    /// <summary>This CLI is the runtime's own copy.</summary>
    public bool RunningFromRuntime { get; set; }
}

public sealed class IconsInfo
{
    /// <summary>The icon pack is registered (docs/WINDOWS_INTEGRATION.md §6.4).</summary>
    public bool Enabled { get; set; }
    /// <summary>Extensions that got one of our icons.</summary>
    public List<string> Extensions { get; set; } = [];
    public string? Dir { get; set; }
    /// <summary>Extensions whose existing icon (a program's) was replaced by ours, on request (docs §6.4).</summary>
    public List<string> Replaced { get; set; } = [];
    /// <summary>What was asked: every extension, or this list.</summary>
    public IconsReplaceRequest Replace { get; set; } = new();
    /// <summary>Extensions the user left out of the icon pack (<c>install --icons-exclude</c>).</summary>
    public List<string> Excluded { get; set; } = [];
}

public sealed class IconsReplaceRequest
{
    public bool All { get; set; }
    public List<string> Extensions { get; set; } = [];
}

public sealed class ContextMenuInfo
{
    public bool Enabled { get; set; }
    public List<string> Extensions { get; set; } = [];
    public string? Exe { get; set; }
}

public sealed class OpenWithInfo
{
    public bool Enabled { get; set; }
    /// <summary>The user turned it off: it is not registered again by default.</summary>
    public bool TurnedOff { get; set; }
    /// <summary>Installer mode: the app is installed at a stable path. False in Portable mode or without runtime.</summary>
    public bool Available { get; set; }
    public List<string> Extensions { get; set; } = [];
    public string? Exe { get; set; }
}

public sealed class ModuleInfo
{
    public string Id { get; set; } = "";
    public string? Name { get; set; }
    public string? Dll { get; set; }
    /// <summary>DLL available in the package or the runtime.</summary>
    public bool Present { get; set; }
    /// <summary>Registered (listed in install.json).</summary>
    public bool Installed { get; set; }
    public List<FormatInfo> Formats { get; set; } = [];
}

public sealed class FormatInfo
{
    public string Id { get; set; } = "";
    public string? Name { get; set; }
    public bool Implemented { get; set; } = true;
    /// <summary>Plugins required by the format are present (requires_any in formats.toml).</summary>
    public bool Available { get; set; } = true;
    /// <summary>Components installed separately that the decoder needs (formats.toml requires_external).</summary>
    public List<string> RequiresExternal { get; set; } = [];
    /// <summary>The subset of <see cref="RequiresExternal"/> that is missing (or too old) on this machine.</summary>
    public List<string> ExternalMissing { get; set; } = [];
    public List<ExtensionInfo> Extensions { get; set; } = [];
}

public sealed class ExtensionInfo
{
    public string Ext { get; set; } = "";
    public bool Default { get; set; }
    /// <summary>formats.toml <c>default</c>, independent of this machine (null: older CLI, use <see cref="Default"/>).</summary>
    public bool? CatalogDefault { get; set; }
    public bool Selected { get; set; }
    /// <summary>WICKit has a logo for this extension in its icon pack (null: older CLI, assume yes).</summary>
    public bool? HasIcon { get; set; }
    /// <summary>Another working decoder already on this machine, or null.</summary>
    public string? WindowsDecoder { get; set; }
    /// <summary>Decoder WIC really picks now, or null.</summary>
    public string? WicChoice { get; set; }
}

public sealed class DoctorReport
{
    public int Schema { get; set; }
    public bool Ok { get; set; }
    public List<DoctorIssue> Issues { get; set; } = [];
}

public sealed class DoctorIssue
{
    /// <summary>"error", "warning" or "info".</summary>
    public string Severity { get; set; } = "info";
    public string Code { get; set; } = "";
    public string Message { get; set; } = "";
    public string? Ext { get; set; }

    [JsonIgnore]
    public IssueSeverity Level => Severity.ToLowerInvariant() switch
    {
        "error" => IssueSeverity.Error,
        "warning" => IssueSeverity.Warning,
        _ => IssueSeverity.Info,
    };
}

public enum IssueSeverity { Info, Warning, Error }

/// <summary>Result of install / uninstall / runtime install / clear-cache.</summary>
public sealed class CommandReport
{
    public int Schema { get; set; }
    public bool Ok { get; set; }
    public string? Error { get; set; }
    public string? Message { get; set; }
    public List<string> Changed { get; set; } = [];
}

/// <summary>One external component (SDK) of <c>fetch --list</c>.</summary>
public sealed class SdkInfo
{
    public string Id { get; set; } = "";
    public string? Name { get; set; }
    /// <summary>Official download page opened by the CLI.</summary>
    public string? Page { get; set; }
    public List<string> Patterns { get; set; } = [];
    public string? Publisher { get; set; }
    public string? Action { get; set; }
    public List<string> Modules { get; set; } = [];
    /// <summary>Usable: present and not older than <see cref="MinimumVersion"/>.</summary>
    public bool Installed { get; set; }
    /// <summary>A copy exists but is too old (security fixes): to update.</summary>
    public bool TooOld { get; set; }
    public string? Version { get; set; }
    public string? MinimumVersion { get; set; }
    public string? Detail { get; set; }
}

public sealed class FetchList
{
    public int Schema { get; set; }
    public bool Ok { get; set; }
    public List<SdkInfo> Sdks { get; set; } = [];
}

public sealed class SignatureInfo
{
    public bool Valid { get; set; }
    /// <summary>HRESULT of WinVerifyTrust, formatted by the CLI (0xHHHHHHHH).</summary>
    [JsonConverter(typeof(LooseStringConverter))]
    public string? Status { get; set; }
    public string? Signer { get; set; }
    public string? ExpectedPublisher { get; set; }
    public bool PublisherOk { get; set; }
}

public sealed class NextAction
{
    /// <summary>Only "run_installer" exists today.</summary>
    public string? Action { get; set; }
    public string? Path { get; set; }
}

/// <summary>Result of <c>fetch &lt;sdk&gt;</c> (success: a verified file; the CLI never runs it).</summary>
public sealed class FetchResult
{
    public int Schema { get; set; }
    public bool Ok { get; set; }
    public string? Error { get; set; }
    public string? Message { get; set; }
    public string? Sdk { get; set; }
    public bool AlreadyInstalled { get; set; }
    public bool FoundExisting { get; set; }
    public string? File { get; set; }
    public long Size { get; set; }
    public string? Sha256 { get; set; }
    public SignatureInfo? Signature { get; set; }
    /// <summary>Null when the component is already installed or the file was refused.</summary>
    public NextAction? Next { get; set; }

    /// <summary>True only for a verified file the user may be offered to run.</summary>
    [JsonIgnore]
    public bool CanRunInstaller => Ok && Next is { Action: "run_installer", Path.Length: > 0 };
}

/// <summary>A <c>{"progress": 0.42, "step": "..."}</c> line printed on stderr with --progress.</summary>
public sealed record ProgressLine(double Progress, string? Step);

/// <summary>Outcome of parsing one JSON document from the CLI.</summary>
public sealed class ParseResult<T> where T : class
{
    public T? Value { get; private init; }
    public string? Error { get; private init; }
    public bool Success => Value is not null;

    public static ParseResult<T> Ok(T value) => new() { Value = value };
    public static ParseResult<T> Fail(string error) => new() { Error = error };
}

public static class CliJson
{
    /// <summary>Highest schema this app understands; newer ones are parsed as far as possible.</summary>
    public const int SupportedSchema = 1;

    private static readonly JsonSerializerOptions Options = new()
    {
        PropertyNamingPolicy = JsonNamingPolicy.SnakeCaseLower,
        PropertyNameCaseInsensitive = true,
        ReadCommentHandling = JsonCommentHandling.Skip,
        AllowTrailingCommas = true,
        NumberHandling = JsonNumberHandling.AllowReadingFromString,
    };

    public static ParseResult<StatusReport> ParseStatus(string? text)
    {
        var r = Parse<StatusReport>(text);
        if (!r.Success) return r;
        var s = r.Value!;
        s.OtherInstalls ??= [];
        foreach (var o in s.OtherInstalls) { o.Modules ??= []; o.Extensions ??= []; o.Dlls ??= []; }
        if (s.Modules.Any(m => string.IsNullOrWhiteSpace(m.Id)))
            return ParseResult<StatusReport>.Fail("module without \"id\"");
        foreach (var m in s.Modules)
        {
            m.Formats ??= [];
            foreach (var f in m.Formats)
            {
                f.Extensions ??= [];
                f.Extensions.RemoveAll(e => string.IsNullOrWhiteSpace(e.Ext));
                foreach (var e in f.Extensions) e.Ext = NormalizeExt(e.Ext);
            }
        }
        return r;
    }

    public static ParseResult<DoctorReport> ParseDoctor(string? text)
    {
        var r = Parse<DoctorReport>(text);
        if (r.Success) r.Value!.Issues ??= [];
        return r;
    }

    public static ParseResult<FetchList> ParseFetchList(string? text)
    {
        var r = Parse<FetchList>(text);
        if (!r.Success) return r;
        r.Value!.Sdks ??= [];
        if (r.Value.Sdks.Any(x => string.IsNullOrWhiteSpace(x.Id)))
            return ParseResult<FetchList>.Fail("sdk without \"id\"");
        foreach (var x in r.Value.Sdks) { x.Modules ??= []; x.Patterns ??= []; }
        return r;
    }

    public static ParseResult<FetchResult> ParseFetchResult(string? text) => Parse<FetchResult>(text);

    public static ParseResult<CommandReport> ParseCommand(string? text)
    {
        var r = Parse<CommandReport>(text);
        if (r.Success) r.Value!.Changed ??= [];
        return r;
    }

    /// <summary>Parses one stderr line; returns null when it is not a progress line (human text).</summary>
    public static ProgressLine? ParseProgressLine(string? line)
    {
        if (string.IsNullOrWhiteSpace(line)) return null;
        line = line.Trim();
        if (!line.StartsWith('{')) return null;
        try
        {
            using var doc = JsonDocument.Parse(line);
            var root = doc.RootElement;
            if (root.ValueKind != JsonValueKind.Object) return null;
            if (!root.TryGetProperty("progress", out var p) || p.ValueKind != JsonValueKind.Number) return null;
            var value = Math.Clamp(p.GetDouble(), 0.0, 1.0);
            string? step = root.TryGetProperty("step", out var s) && s.ValueKind == JsonValueKind.String ? s.GetString() : null;
            return new ProgressLine(value, step);
        }
        catch (JsonException)
        {
            return null;
        }
    }

    public static string NormalizeExt(string ext)
    {
        ext = ext.Trim().ToLowerInvariant();
        return ext.StartsWith('.') ? ext : "." + ext;
    }

    private static ParseResult<T> Parse<T>(string? text) where T : class
    {
        if (string.IsNullOrWhiteSpace(text)) return ParseResult<T>.Fail("empty output");
        text = text.Trim().TrimStart('﻿');
        try
        {
            using var doc = JsonDocument.Parse(text, new JsonDocumentOptions
            {
                CommentHandling = JsonCommentHandling.Skip,
                AllowTrailingCommas = true,
            });
            if (doc.RootElement.ValueKind != JsonValueKind.Object)
                return ParseResult<T>.Fail("the JSON document is not an object");
            if (!doc.RootElement.TryGetProperty("schema", out var schema) || schema.ValueKind != JsonValueKind.Number)
                return ParseResult<T>.Fail("missing \"schema\"");
            var value = doc.RootElement.Deserialize<T>(Options);
            return value is null ? ParseResult<T>.Fail("null document") : ParseResult<T>.Ok(value);
        }
        catch (JsonException e)
        {
            return ParseResult<T>.Fail(e.Message);
        }
        catch (InvalidOperationException e)
        {
            return ParseResult<T>.Fail(e.Message);
        }
    }
}
