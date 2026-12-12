namespace WICKit.Core;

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
            Loc.Get(mode == InstallMode.Installer ? "Cmd_InstallWickit" : "Cmd_InstallRuntime"));
    }

    /// <summary>The update command. In Installer mode the installed app is replaced too (<c>--app</c>) when this exe
    /// is strictly newer than the installed version; an older or equal exe never replaces it (the CLI keeps the
    /// installed app otherwise). The CLI rolls back the files it added if a copy fails.</summary>
    public static CliCommand Update(string packageDirectory, string? installedMode, string? installedVersion,
        string? exeVersion, string? appPath)
    {
        bool replaceApp = string.Equals(installedMode, "installer", StringComparison.OrdinalIgnoreCase)
            && !string.IsNullOrWhiteSpace(appPath) && VersionText.Compare(exeVersion, installedVersion) > 0;
        return replaceApp ? RuntimeInstall(packageDirectory, InstallMode.Installer, appPath) : CliCommands.UpdateRuntime(packageDirectory);
    }

    public static InstallMode? ParseMode(string? mode) => mode?.Trim().ToLowerInvariant() switch
    {
        "installer" => InstallMode.Installer,
        "portable" => InstallMode.Portable,
        _ => null,
    };
}

/// <summary>Command line of the silent mode (winget, IT departments, docs/INSTALLER.md §10.1):
/// <c>WICKit.exe --install [--portable] --silent [--modules heif,web] [--ext +.jxl,-.flif]</c>.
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
            new CliCommand(install, true, Loc.Get("Cmd_EnableFormats")),
        ];
    }
}

/// <summary>What the first-launch wizard will do (docs/INSTALLER.md §10.1): the mode and whether to activate the
/// recommended formats. One elevated batch for everything, none when nothing touches Windows.</summary>
public sealed record WelcomePlan(InstallMode Mode, bool EnableFormats)
{
    /// <summary>Portable + Skip changes nothing in Windows: no administrator prompt.</summary>
    public bool NeedsElevation => Mode == InstallMode.Installer || EnableFormats;

    /// <summary>Same commands as the silent mode with the default selection, or the copy alone.</summary>
    public IReadOnlyList<CliCommand> Commands(string packageDirectory, string appPath) =>
        !NeedsElevation ? []
        : EnableFormats ? new SilentRequest(Mode, [], []).Commands(packageDirectory, appPath)
        : [InstallCommands.RuntimeInstall(packageDirectory, Mode, appPath)];

    /// <summary>The list shown on the Résumé screen: what changes in Windows.</summary>
    public IReadOnlyList<string> Changes(string currentAppPath)
    {
        var lines = new List<string>();
        if (!NeedsElevation)
        {
            lines.Add(Loc.Format("Plan_NothingChanges", System.IO.Path.GetDirectoryName(currentAppPath)));
            lines.Add(Loc.Get("Plan_EnableLater"));
            return lines;
        }
        if (Mode == InstallMode.Installer)
        {
            lines.Add(Loc.Get("Plan_Installer_Copy"));
            lines.Add(Loc.Get("Plan_Installer_Shortcut"));
            lines.Add(Loc.Get("Plan_Installer_Entry"));
        }
        else
        {
            lines.Add(Loc.Format("Plan_Portable_Stays", System.IO.Path.GetDirectoryName(currentAppPath)));
            lines.Add(Loc.Get("Plan_Portable_Decoders"));
            lines.Add(Loc.Get("Plan_Portable_Entry"));
        }
        if (Mode == InstallMode.Installer)
            lines.Add(Loc.Get("Plan_Installer_Decoders"));
        if (Mode == InstallMode.Installer && EnableFormats)
            lines.Add(Loc.Get("Plan_OpenWith"));
        lines.Add(EnableFormats
            ? Loc.Get("Plan_FormatsOn")
            : Loc.Get("Plan_FormatsOff"));
        lines.Add(Loc.Get("Plan_RemoveLater"));
        return lines;
    }
}
