// Fake wickit.exe for the app's tests (docs/CLI_JSON.md). Never writes the registry.
//
// Scenario: env WICKIT_FAKE_SCENARIO, else the first line of fake-scenario.txt next to the exe, else "ok".
//   ok           normal answers; write commands need elevation (WICKIT_FAKE_ELEVATED=1 or a real elevated token)
//   noelevation  write commands succeed without elevation
//   malformed    prints broken JSON
//   empty        prints nothing, exit 1
//   crash        prints nothing on stdout, a message on stderr, exit 3
//   fail         write commands answer "ok": false, "error": "registration_failed"
//   badargs      exit 2 with a usage text
//   slow         write commands print progress lines on stderr and take ~2 s
//   sig_invalid / publisher_mismatch / timeout   `fetch` fails with that error code
//   fetchwait    `fetch <sdk>` (no --file) prints one progress line then waits 60 s (cancellation tests)
//   nocli        (handled by tests: the exe is absent)
// State (installed modules, selection, runtime): env WICKIT_FAKE_STATE, else fake-state.json next to the exe.
// Every invocation is appended to env WICKIT_FAKE_LOG when set (one line: elevated flag + arguments).

using System.Security.Principal;
using System.Text;
using System.Text.Json;
using System.Text.Json.Nodes;

Console.OutputEncoding = new UTF8Encoding(false);
var baseDir = AppContext.BaseDirectory;
var scenario = Environment.GetEnvironmentVariable("WICKIT_FAKE_SCENARIO");
if (string.IsNullOrWhiteSpace(scenario))
{
    var f = Path.Combine(baseDir, "fake-scenario.txt");
    scenario = File.Exists(f) ? File.ReadLines(f).FirstOrDefault()?.Trim() : null;
}
scenario = string.IsNullOrWhiteSpace(scenario) ? "ok" : scenario;
var statePath = Environment.GetEnvironmentVariable("WICKIT_FAKE_STATE") ?? Path.Combine(baseDir, "fake-state.json");
// An explicit WICKIT_FAKE_ELEVATED (0 or 1) wins over the real token: CI runners are elevated.
var fakeElevated = Environment.GetEnvironmentVariable("WICKIT_FAKE_ELEVATED");
bool elevated = fakeElevated is "0" or "1" ? fakeElevated == "1" : IsElevated();

var log = Environment.GetEnvironmentVariable("WICKIT_FAKE_LOG");
if (!string.IsNullOrEmpty(log))
    File.AppendAllText(log, (elevated ? "E " : "U ") + string.Join(' ', args) + Environment.NewLine);

if (args.Length == 0 || !args.Contains("--json"))
{
    Console.Error.WriteLine("usage: wickit <status|doctor|install|uninstall|runtime|clear-cache|fetch> ... --json");
    return 2;
}

switch (scenario)
{
    case "malformed":
        Console.Out.Write("{\"schema\": 1, \"modules\": [ {\"id\": \"web\", ");
        return 0;
    case "empty":
        return 1;
    case "crash":
        Console.Error.WriteLine("fatal: simulated crash");
        return 3;
    case "badargs":
        Console.Error.WriteLine("wickit: unknown option");
        return 2;
}

var state = LoadState();
var command = args[0];
bool progress = args.Contains("--progress");

switch (command)
{
    case "fetch":
        return Fetch();
    case "status":
        return Print(BuildStatus(state));
    case "doctor":
        return Print(BuildDoctor(state));
    case "install":
    case "uninstall":
    case "runtime":
    case "clear-cache":
        if (command == "runtime" && (args.Length < 2 || args[1] != "install")) return Usage();
        if (command == "uninstall" && args.Contains("--orphans") && !args.Contains("--all"))
            return UninstallOrphans();
        if (!elevated && scenario != "noelevation")
            return Print(Result(false, "elevation_required", "Droits administrateur nécessaires.", []), 1);
        if (scenario == "fail")
            return Print(Result(false, "registration_failed", "Échec simulé de l'enregistrement.", []), 1);
        if (scenario == "slow" || progress)
        {
            int steps = scenario == "slow" ? 8 : 2;
            for (int i = 1; i <= steps; i++)
            {
                if (progress)
                    Console.Error.WriteLine(JsonSerializer.Serialize(new { progress = (double)i / steps, step = $"Étape {i} sur {steps}" }, new JsonSerializerOptions { Encoder = System.Text.Encodings.Web.JavaScriptEncoder.UnsafeRelaxedJsonEscaping }));
                if (scenario == "slow") Thread.Sleep(250);
            }
        }
        var changed = command switch
        {
            "install" => Install(state, Arg("--modules"), Arg("--ext")),
            "uninstall" when Arg("--install-dir") is { } dir => UninstallPrevious(state, dir),
            "uninstall" => Uninstall(state, args.Contains("--all") ? null : Arg("--modules")),
            "runtime" => RuntimeInstall(state, Arg("--from")),
            _ => [],
        };
        if (changed.Contains("!source_missing"))
            return Print(Result(false, "source_missing", "Dossier du paquet introuvable.", []), 1);
        SaveState(state);
        var message = command == "clear-cache" ? "Cache des miniatures vidé. Redémarrez l'Explorateur pour tout rafraîchir." : null;
        return Print(Result(true, null, message, changed));
    default:
        return Usage();
}

int Usage()
{
    Console.Error.WriteLine("wickit: unknown command");
    return 2;
}

int UninstallOrphans()
{
    if (!elevated && scenario != "noelevation")
        return Print(Result(false, "elevation_required", "Droits administrateur nécessaires.", []), 1);
    var orphans = state.Orphans;
    state.Orphans = false;
    SaveState(state);
    var r = Result(true, null, "Enregistrements orphelins retirés.", []);
    r["removed"] = new JsonArray(orphans ? [(JsonNode)"{00000000-0000-0000-0000-0000000000AA}"] : []);
    return Print(r);
}

List<string> UninstallPrevious(State s, string dir)
{
    var removed = s.Previous.RemoveAll(d => string.Equals(d, dir, StringComparison.OrdinalIgnoreCase));
    return removed > 0 ? [".heic"] : [];
}

static List<SdkDef> Sdks() =>
[
    new("ghostscript", "Ghostscript", "https://ghostscript.com/releases/gsdnld.html", "gs*w64.exe", "Artifex Software, Inc.", ["vector"], false),
    new("inkscape", "Inkscape", "https://inkscape.org/release/", "inkscape*.exe", "Inkscape Project", ["vector"], true),
];

int Fetch()
{
    if (args.Contains("--list"))
    {
        var arr = new JsonArray();
        foreach (var d in Sdks())
            arr.Add(new JsonObject
            {
                ["id"] = d.Id, ["name"] = d.Name, ["page"] = d.Page,
                ["patterns"] = new JsonArray((JsonNode)d.Pattern), ["publisher"] = d.Publisher,
                ["action"] = "run_installer", ["modules"] = new JsonArray(d.Modules.Select(m => (JsonNode)m).ToArray()),
                ["installed"] = d.Installed, ["detail"] = d.Installed ? "Version 10.0 détectée." : null,
            });
        return Print(new JsonObject { ["schema"] = 1, ["ok"] = true, ["sdks"] = arr });
    }
    var id = args.Length > 1 ? args[1] : "";
    var sdk = Sdks().FirstOrDefault(d => d.Id == id);
    if (sdk is null)
        return Print(Result(false, "unknown_sdk", $"Composant inconnu : « {id} ».", []), 2);
    if (sdk.Installed)
    {
        var r = Result(true, null, $"{sdk.Name} est déjà installé.", []);
        r["sdk"] = sdk.Id; r["already_installed"] = true; r["next"] = null;
        return Print(r);
    }

    var file = Arg("--file");
    bool foundExisting = file is not null;
    if (file is null)
    {
        if (progress) Progress(0.1, "Ouverture de la page officielle");
        if (scenario == "fetchwait")
        {
            if (progress) Progress(0.2, "En attente du téléchargement");
            Thread.Sleep(60_000);
        }
        if (scenario == "timeout")
            return Print(Result(false, "timeout", "Aucun fichier complet n'est apparu dans Téléchargements : délai dépassé.", []), 1);
        if (progress) Progress(0.7, "Fichier détecté");
        file = Path.Combine(Arg("--downloads") ?? Path.GetTempPath(), "gs-setup-w64.exe");
        Directory.CreateDirectory(Path.GetDirectoryName(file)!);
        if (!File.Exists(file)) File.WriteAllText(file, "fake installer");
    }
    else if (!File.Exists(file))
        return Print(Result(false, "file_not_found", $"Fichier introuvable : « {file} ».", []), 1);

    var hash = Convert.ToHexString(System.Security.Cryptography.SHA256.HashData(File.ReadAllBytes(file))).ToLowerInvariant();
    bool sigOk = scenario != "sig_invalid";
    bool pubOk = scenario != "publisher_mismatch";
    string? error = !sigOk ? "signature_invalid" : !pubOk ? "publisher_mismatch" : null;
    string? msg = error switch
    {
        "signature_invalid" => "« gs-setup-w64.exe » n'a pas de signature numérique valide : il n'est pas utilisé.",
        "publisher_mismatch" => "« gs-setup-w64.exe » est signé par « Someone Else », pas par l'éditeur attendu : il n'est pas utilisé.",
        _ => "« gs-setup-w64.exe » vérifié : signé par « " + sdk.Publisher + " ».",
    };
    var res = Result(error is null, error, msg, []);
    res["sdk"] = sdk.Id; res["file"] = file; res["found_existing"] = foundExisting;
    res["size"] = new FileInfo(file).Length; res["sha256"] = hash;
    res["signature"] = new JsonObject
    {
        ["valid"] = sigOk, ["status"] = sigOk ? "0x00000000" : "0x800B0100",
        ["signer"] = sigOk ? (pubOk ? sdk.Publisher : "Someone Else") : null,
        ["expected_publisher"] = sdk.Publisher, ["publisher_ok"] = sigOk && pubOk,
    };
    res["next"] = error is null ? new JsonObject { ["action"] = "run_installer", ["path"] = file } : null;
    if (progress) Progress(1.0, error is null ? "Fichier vérifié" : "Fichier refusé");
    return Print(res, error is null ? 0 : 1);
}

void Progress(double p, string step) =>
    Console.Error.WriteLine(JsonSerializer.Serialize(new { progress = p, step },
        new JsonSerializerOptions { Encoder = System.Text.Encodings.Web.JavaScriptEncoder.UnsafeRelaxedJsonEscaping }));

string? Arg(string name)
{
    int i = Array.IndexOf(args, name);
    return i >= 0 && i + 1 < args.Length ? args[i + 1] : null;
}

int Print(JsonNode node, int exitCode = 0)
{
    Console.Out.Write(node.ToJsonString(new JsonSerializerOptions { WriteIndented = true, Encoder = System.Text.Encodings.Web.JavaScriptEncoder.UnsafeRelaxedJsonEscaping }));
    Console.Out.Flush();
    return exitCode;
}

static JsonObject Result(bool ok, string? error, string? message, List<string> changed) => new()
{
    ["schema"] = 1, ["ok"] = ok, ["error"] = error, ["message"] = message,
    ["changed"] = new JsonArray(changed.Select(c => (JsonNode)c).ToArray()),
};

static bool IsElevated()
{
    using var id = WindowsIdentity.GetCurrent();
    return new WindowsPrincipal(id).IsInRole(WindowsBuiltInRole.Administrator);
}

// --- Catalog --------------------------------------------------------------------------------------

static List<Mod> Catalog() =>
[
    new("legacy", "TGA, PCX, XPM, PBM/PGM/PPM", "img_legacy.dll", true,
    [
        new("tga", "Truevision TGA", true, true, [new(".tga", true), new(".icb", true), new(".vda", true), new(".vst", true)]),
        new("pcx", "PCX", true, true, [new(".pcx", true)]),
        new("xpm", "X PixMap", true, true, [new(".xpm", true)]),
        new("ppm", "Portable PixMap", true, true, [new(".ppm", true), new(".pnm", true)]),
    ]),
    new("web", "WebP, JPEG XL, FLIF", "img_web.dll", true,
    [
        new("webp", "WebP", true, true, [new(".webp", false, "Microsoft WebP Decoder")]),
        new("jxl", "JPEG XL", true, true, [new(".jxl", true)]),
        new("flif", "FLIF", true, true, [new(".flif", true)]),
    ]),
    new("heif", "HEIC, AVIF, BPG", "img_heif.dll", true,
    [
        new("heic", "HEIC (HEVC)", true, false, [new(".heic", false, "HEIF Image Extension"), new(".hif", true)]),
        new("avif", "AVIF", true, true, [new(".avif", false, "AV1 Video Extension")]),
        new("bpg", "BPG", true, true, [new(".bpg", true)]),
    ]),
    new("raw", "RAW des appareils photo", "img_raw.dll", true,
    [
        new("raw_canon", "Canon RAW", true, true, [new(".cr2", true), new(".cr3", true), new(".crw", true)]),
        new("raw_nikon", "Nikon RAW", true, true, [new(".nef", true), new(".nrw", true)]),
        new("raw_dng", "Adobe DNG", true, true, [new(".dng", true, "Microsoft DNG Decoder")]),
    ]),
    new("layers", "PSD, ORA, KRA, XCF", "img_layers.dll", true,
    [
        new("psd", "Photoshop", true, true, [new(".psd", true), new(".psb", true)]),
        new("ora", "OpenRaster", true, true, [new(".ora", true)]),
        new("xcf", "GIMP XCF", false, true, [new(".xcf", false)]),
    ]),
    new("vector", "SVG, EPS, AI", "img_vector.dll", false,
    [
        new("svg", "SVG", true, true, [new(".svg", true), new(".svgz", true)]),
        // EPS needs Ghostscript (present when WICKIT_FAKE_GS=1, else missing); AI (PDF) does not.
        new("eps", "Encapsulated PostScript", true, true, [new(".eps", true), new(".epsf", true)], "ghostscript"),
        new("ai", "Adobe Illustrator", true, true, [new(".ai", true)]),
    ]),
];

JsonObject BuildStatus(State s)
{
    var modules = new JsonArray();
    foreach (var m in Catalog())
    {
        bool installed = s.Modules.ContainsKey(m.Id);
        var formats = new JsonArray();
        foreach (var f in m.Formats)
        {
            var exts = new JsonArray();
            foreach (var e in f.Exts)
            {
                bool selected = installed ? s.Modules[m.Id].Contains(e.Ext) : e.Default && f.Implemented && f.Available;
                bool active = installed && selected;
                exts.Add(new JsonObject
                {
                    ["ext"] = e.Ext, ["default"] = e.Default, ["selected"] = selected, ["has_icon"] = true,
                    ["windows_decoder"] = e.Windows,
                    ["wic_choice"] = active ? $"WICKit {f.Name} Decoder" : e.Windows,
                });
            }
            formats.Add(new JsonObject
            {
                ["id"] = f.Id, ["name"] = f.Name, ["implemented"] = f.Implemented,
                ["available"] = f.Available, ["extensions"] = exts,
                ["requires_external"] = f.Needs is null ? new JsonArray() : new JsonArray((JsonNode)f.Needs),
                ["external_missing"] = f.Needs is null || Environment.GetEnvironmentVariable("WICKIT_FAKE_GS") == "1"
                    ? new JsonArray() : new JsonArray((JsonNode)f.Needs),
            });
        }
        modules.Add(new JsonObject
        {
            ["id"] = m.Id, ["name"] = m.Name, ["dll"] = m.Dll,
            ["present"] = m.Present || (m.Id == "vector" && Environment.GetEnvironmentVariable("WICKIT_FAKE_VECTOR") == "1"),
            ["installed"] = installed, ["formats"] = formats, ["extra_field"] = "ignored by the app",
        });
    }
    return new JsonObject
    {
        ["schema"] = 1, ["version"] = "0.3.0-fake",
        ["runtime"] = new JsonObject
        {
            ["installed"] = s.Runtime, ["path"] = s.Runtime ? @"C:\Program Files\WICKit" : null,
            ["version"] = s.Runtime ? "0.3.0-fake" : null,
            ["update_available"] = s.Runtime && s.UpdateAvailable,
            ["running_from_runtime"] = false,
        },
        ["other_installs"] = BuildOtherInstalls(s),
        ["modules"] = modules,
        ["icons"] = new JsonObject
        {
            ["enabled"] = false, ["extensions"] = new JsonArray(), ["replaced"] = new JsonArray(),
            ["replace"] = new JsonObject { ["all"] = false, ["extensions"] = new JsonArray() },
            ["excluded"] = new JsonArray(),
        },
    };
}

static JsonArray BuildOtherInstalls(State s)
{
    var arr = new JsonArray();
    foreach (var dir in s.Previous)
        arr.Add(new JsonObject
        {
            ["kind"] = "previous", ["install_dir"] = dir, ["install_json"] = true, ["runtime_version"] = "0.2.0",
            ["modules"] = new JsonArray((JsonNode)"heif"), ["extensions"] = new JsonArray((JsonNode)".heic"),
            ["dlls"] = new JsonArray((JsonNode)(dir + @"\img_heif.dll")), ["dlls_present"] = true,
        });
    if (s.Orphans)
        arr.Add(new JsonObject
        {
            ["kind"] = "orphan", ["install_dir"] = @"D:\Gone\WICKit", ["install_json"] = false, ["runtime_version"] = null,
            ["modules"] = new JsonArray((JsonNode)"web"), ["extensions"] = new JsonArray((JsonNode)".webp"),
            ["dlls"] = new JsonArray((JsonNode)@"D:\Gone\WICKit\img_web.dll"), ["dlls_present"] = false,
        });
    return arr;
}

JsonObject BuildDoctor(State s)
{
    var issues = new JsonArray();
    if (!s.Runtime)
        issues.Add(Issue("warning", "runtime_missing", "Le runtime n'est pas installé dans C:\\Program Files\\WICKit.", null));
    issues.Add(Issue("info", "windows_decoder", "Windows décode déjà .webp avec « Microsoft WebP Decoder » : non coché par défaut.", ".webp"));
    issues.Add(Issue("warning", "plugin_missing", "Le format HEIC demande un décodeur HEVC absent du paquet.", ".heic"));
    if (s.Modules.ContainsKey("raw"))
        issues.Add(Issue("error", "wic_not_listed", "WIC ne liste pas le décodeur WICKit pour .cr3.", ".cr3"));
    return new JsonObject { ["schema"] = 1, ["ok"] = !issues.Any(i => (string?)i!["severity"] == "error"), ["issues"] = issues };
}

static JsonObject Issue(string severity, string code, string message, string? ext) => new()
{
    ["severity"] = severity, ["code"] = code, ["message"] = message, ["ext"] = ext,
};

List<string> Install(State s, string? modules, string? extArg)
{
    var changed = new List<string>();
    var plus = new HashSet<string>(); var minus = new HashSet<string>();
    foreach (var t in (extArg ?? "").Split(',', StringSplitOptions.RemoveEmptyEntries))
        (t[0] == '-' ? minus : plus).Add(t.TrimStart('+', '-'));
    foreach (var id in (modules ?? "").Split(',', StringSplitOptions.RemoveEmptyEntries))
    {
        var m = Catalog().FirstOrDefault(x => x.Id == id);
        if (m is null || !m.Present) continue;
        var before = s.Modules.TryGetValue(id, out var b) ? b : [];
        var after = m.Formats.Where(f => f.Implemented && f.Available).SelectMany(f => f.Exts)
            .Where(e => (e.Default && !minus.Contains(e.Ext)) || plus.Contains(e.Ext)).Select(e => e.Ext).ToList();
        changed.AddRange(after.Except(before).Concat(before.Except(after)));
        s.Modules[id] = after;
    }
    return changed;
}

List<string> Uninstall(State s, string? modules)
{
    var ids = modules is null ? s.Modules.Keys.ToList() : modules.Split(',').ToList();
    var changed = new List<string>();
    foreach (var id in ids)
        if (s.Modules.Remove(id, out var exts)) changed.AddRange(exts);
    if (modules is null) s.Runtime = false;
    return changed;
}

List<string> RuntimeInstall(State s, string? from)
{
    if (string.IsNullOrEmpty(from) || !Directory.Exists(from)) return ["!source_missing"];
    s.Runtime = true;
    return [];
}

State LoadState()
{
    try
    {
        if (File.Exists(statePath)) return JsonSerializer.Deserialize<State>(File.ReadAllText(statePath)) ?? new State();
    }
    catch (JsonException) { }
    return new State();
}

void SaveState(State s) => File.WriteAllText(statePath, JsonSerializer.Serialize(s));

sealed class State
{
    public bool Runtime { get; set; }
    public bool UpdateAvailable { get; set; }
    public bool Orphans { get; set; }
    public List<string> Previous { get; set; } = [];
    public Dictionary<string, List<string>> Modules { get; set; } = [];
}

sealed record SdkDef(string Id, string Name, string Page, string Pattern, string Publisher, string[] Modules, bool Installed);

sealed record ExtDef(string Ext, bool Default, string? Windows = null);

sealed record Fmt(string Id, string Name, bool Implemented, bool Available, List<ExtDef> Exts, string? Needs = null);
sealed record Mod(string Id, string Name, string Dll, bool Present, List<Fmt> Formats);
