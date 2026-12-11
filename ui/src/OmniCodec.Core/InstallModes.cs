namespace OmniCodec.Core;

/// <summary>docs/INSTALLER.md §10.1: Portable (the app stays where it is) or Installer (the app is copied into
/// the runtime folder, with a Start menu shortcut). In both modes the runtime goes to Program Files.</summary>
public enum InstallMode
{
    Portable,
    Installer,
}

public static class InstallCommands
{
    /// <summary><c>runtime install --from &lt;package&gt; [--app &lt;this exe&gt;]</c>.</summary>
    public static CliCommand RuntimeInstall(string packageDirectory, InstallMode mode, string? appPath)
    {
        var args = new List<string> { "runtime", "install", "--from", packageDirectory };
        if (mode == InstallMode.Installer)
        {
            if (string.IsNullOrWhiteSpace(appPath)) throw new ArgumentException("Installer mode needs the app's path", nameof(appPath));
            args.Add("--app");
            args.Add(appPath);
        }
        args.Add("--json");
        return new CliCommand(args, true,
            mode == InstallMode.Installer ? "Installation d'OmniCodec" : "Installation du runtime");
    }

    public static InstallMode? ParseMode(string? mode) => mode?.Trim().ToLowerInvariant() switch
    {
        "installer" => InstallMode.Installer,
        "portable" => InstallMode.Portable,
        _ => null,
    };
}

/// <summary>Command line of the silent mode (winget, IT departments, docs/INSTALLER.md §10.1):
/// <c>OmniCodec.exe --install [--portable] --silent [--modules heif,web] [--ext +.jxl,-.flif]</c>.
/// Without --modules and --ext the CLI's default selection applies (formats Windows does not already decode).</summary>
public sealed record SilentRequest(InstallMode Mode, IReadOnlyList<string> Modules, IReadOnlyList<string> Extensions)
{
    public const int ExitOk = 0;
    public const int ExitFailed = 1;
    public const int ExitBadArguments = 2;

    /// <summary>True when the command line asks for the silent mode (then no window is shown).</summary>
    public static bool IsRequested(IEnumerable<string> args) =>
        args.Any(a => string.Equals(a, "--install", StringComparison.OrdinalIgnoreCase));

    /// <summary>Parses the arguments after the exe name. Throws ArgumentException with a French message.</summary>
    public static SilentRequest Parse(IReadOnlyList<string> args)
    {
        bool install = false, silent = false, portable = false;
        var modules = new List<string>();
        var exts = new List<string>();
        for (int i = 0; i < args.Count; i++)
        {
            var a = args[i];
            string Value()
            {
                if (i + 1 >= args.Count || args[i + 1].StartsWith("--", StringComparison.Ordinal))
                    throw new ArgumentException($"{a} : valeur attendue");
                return args[++i];
            }
            switch (a.ToLowerInvariant())
            {
                case "--install": install = true; break;
                case "--silent": silent = true; break;
                case "--portable": portable = true; break;
                case "--modules":
                    modules.AddRange(Value().Split(',', StringSplitOptions.RemoveEmptyEntries | StringSplitOptions.TrimEntries));
                    break;
                case "--ext":
                    exts.AddRange(Value().Split(',', StringSplitOptions.RemoveEmptyEntries | StringSplitOptions.TrimEntries));
                    break;
                default: throw new ArgumentException($"argument inconnu : {a}");
            }
        }
        if (!install) throw new ArgumentException("--install attendu");
        if (!silent) throw new ArgumentException("--install s'utilise avec --silent (sans --silent, lancez l'application normalement)");
        foreach (var m in modules)
            if (m.Length == 0 || !m.All(c => char.IsAsciiLetterOrDigit(c) || c == '_'))
                throw new ArgumentException($"nom de module invalide : {m}");
        foreach (var e in exts)
            if (e.Length < 2 || !e.Skip(e[0] is '+' or '-' ? 1 : 0).All(c => char.IsAsciiLetterOrDigit(c) || c == '.'))
                throw new ArgumentException($"extension invalide : {e}");
        return new SilentRequest(portable ? InstallMode.Portable : InstallMode.Installer, modules, exts);
    }

    /// <summary>The CLI commands, in order: copy the runtime (and the app), then register the formats from it.</summary>
    public IReadOnlyList<CliCommand> Commands(string packageDirectory, string appPath)
    {
        var install = new List<string> { "install" };
        if (Modules.Count > 0) { install.Add("--modules"); install.Add(string.Join(',', Modules)); }
        if (Extensions.Count > 0) { install.Add("--ext"); install.Add(string.Join(',', Extensions)); }
        install.Add("--json");
        return
        [
            InstallCommands.RuntimeInstall(packageDirectory, Mode, appPath),
            new CliCommand(install, true, "Activation des formats"),
        ];
    }
}
