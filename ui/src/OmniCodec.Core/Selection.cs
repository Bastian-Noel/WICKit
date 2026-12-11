using System.Collections.ObjectModel;
using System.Text.RegularExpressions;

namespace OmniCodec.Core;

public enum BadgeKind { Windows, OmniCodec, Missing, Neutral }

/// <summary>Small label shown next to a module, format or extension.</summary>
public sealed record Badge(string Text, BadgeKind Kind, string Tooltip);

/// <summary>One extension checkbox.</summary>
public sealed class ExtensionItem : Observable
{
    private bool _isChecked;
    private bool _isVisible = true;

    internal ExtensionItem(ModuleItem module, FormatItem format, ExtensionInfo info)
    {
        Module = module;
        Format = format;
        Ext = info.Ext;
        Default = info.Default;
        WindowsDecoder = string.IsNullOrWhiteSpace(info.WindowsDecoder) ? null : info.WindowsDecoder;
        WicChoice = string.IsNullOrWhiteSpace(info.WicChoice) ? null : info.WicChoice;
        // "selected" is the current selection of an installed module, or the proposal for another one.
        InitiallySelected = info.Selected;
        _isChecked = Selectable && info.Selected;
        Badges = BuildBadges();
    }

    public ModuleItem Module { get; }
    public FormatItem Format { get; }
    public string Ext { get; }
    public bool Default { get; }
    public bool InitiallySelected { get; }
    public string? WindowsDecoder { get; }
    public string? WicChoice { get; }
    public IReadOnlyList<Badge> Badges { get; }
    public bool HasBadges => Badges.Count > 0;

    /// <summary>The user may check it: module DLL present, format implemented and its plugins present.</summary>
    public bool Selectable => Module.Present && Format.Implemented && Format.Available;

    /// <summary>Registered now (baseline of the diff).</summary>
    public bool CurrentlyActive => Module.Installed && InitiallySelected;

    public bool IsDecodedByOmniCodec =>
        WicChoice is not null && WicChoice.Contains("OmniCodec", StringComparison.OrdinalIgnoreCase);

    public bool IsChecked
    {
        get => _isChecked;
        set
        {
            if (!Selectable) value = false;
            if (Set(ref _isChecked, value)) Module.NotifySelectionChanged();
        }
    }

    public bool IsEnabled => Selectable && Module.IsEnabled;

    public bool IsVisible
    {
        get => _isVisible;
        internal set => Set(ref _isVisible, value);
    }

    public string AccessibleName
    {
        get
        {
            var parts = new List<string> { $"Extension {Ext}", Format.Name };
            parts.AddRange(Badges.Select(b => b.Text));
            return string.Join(", ", parts);
        }
    }

    internal void RaiseEnabledChanged() => OnPropertyChanged(nameof(IsEnabled));

    private List<Badge> BuildBadges()
    {
        var badges = new List<Badge>();
        if (IsDecodedByOmniCodec)
            badges.Add(new Badge("Décodé par OmniCodec", BadgeKind.OmniCodec,
                $"Windows utilise actuellement le décodeur « {WicChoice} » pour {Ext}."));
        if (WindowsDecoder is not null)
            badges.Add(new Badge($"Windows le gère déjà : {WindowsDecoder}", BadgeKind.Windows,
                $"Un autre décodeur fonctionne déjà sur cet ordinateur pour {Ext} ; OmniCodec ne le remplace pas par défaut."));
        return badges;
    }
}

/// <summary>One format of a module (a group of extensions).</summary>
public sealed class FormatItem : Observable
{
    private bool _isVisible = true;

    internal FormatItem(ModuleItem module, FormatInfo info)
    {
        Module = module;
        Id = info.Id;
        Name = string.IsNullOrWhiteSpace(info.Name) ? info.Id : info.Name;
        Implemented = info.Implemented;
        Available = info.Available;
        Extensions = info.Extensions.Select(e => new ExtensionItem(module, this, e)).ToList();
        var badges = new List<Badge>();
        if (!Implemented)
            badges.Add(new Badge("Pas encore pris en charge", BadgeKind.Neutral,
                "Ce format n'est pas encore décodé par OmniCodec : il ne peut pas être activé."));
        else if (!Available)
            badges.Add(new Badge("Plugin manquant", BadgeKind.Missing,
                "Le décodeur de ce format a besoin d'un plugin absent du paquet (par exemple un décodeur HEVC)."));
        Badges = badges;
    }

    public ModuleItem Module { get; }
    public string Id { get; }
    public string Name { get; }
    public bool Implemented { get; }
    public bool Available { get; }
    public IReadOnlyList<ExtensionItem> Extensions { get; }
    public IReadOnlyList<Badge> Badges { get; }
    public bool HasBadges => Badges.Count > 0;

    public bool IsVisible
    {
        get => _isVisible;
        internal set => Set(ref _isVisible, value);
    }
}

/// <summary>One module (DLL): a toggle and its formats.</summary>
public sealed class ModuleItem : Observable
{
    private bool _isEnabled;
    private bool _isVisible = true;
    private bool _isExpanded;

    internal ModuleItem(SelectionModel owner, ModuleInfo info)
    {
        Owner = owner;
        Id = info.Id;
        Name = string.IsNullOrWhiteSpace(info.Name) ? info.Id : info.Name;
        Dll = info.Dll ?? "";
        Present = info.Present;
        Installed = info.Installed;
        Formats = info.Formats.Select(f => new FormatItem(this, f)).ToList();
        _isEnabled = Installed;
    }

    internal SelectionModel Owner { get; }
    public string Id { get; }
    public string Name { get; }
    public string Dll { get; }
    public bool Present { get; }
    public bool Installed { get; }
    public IReadOnlyList<FormatItem> Formats { get; }
    public IEnumerable<ExtensionItem> Extensions => Formats.SelectMany(f => f.Extensions);

    /// <summary>The toggle can be used: something to install, or an installed module to remove.</summary>
    public bool CanToggle => Installed || (Present && Extensions.Any(e => e.Selectable));

    public bool IsEnabled
    {
        get => _isEnabled;
        set
        {
            if (!CanToggle) value = false;
            if (!Set(ref _isEnabled, value)) return;
            foreach (var e in Extensions) e.RaiseEnabledChanged();
            NotifySelectionChanged();
        }
    }

    public bool IsVisible
    {
        get => _isVisible;
        internal set => Set(ref _isVisible, value);
    }

    public bool IsExpanded
    {
        get => _isExpanded;
        set => Set(ref _isExpanded, value);
    }

    public string StateText =>
        !Present && !Installed ? "Absent du paquet"
        : Installed && !Present ? "Installé (DLL introuvable)"
        : Installed ? "Installé"
        : "Non installé";

    public string SummaryText
    {
        get
        {
            int selectable = Extensions.Count(e => e.Selectable);
            int checkedCount = Extensions.Count(e => e.IsChecked);
            if (selectable == 0) return Present ? "Aucune extension disponible" : "Module non compilé dans ce paquet";
            return IsEnabled ? $"{checkedCount} extension(s) sur {selectable}" : $"{selectable} extension(s) disponible(s)";
        }
    }

    public string ToggleAccessibleName => $"Activer le module {Name}";

    internal void NotifySelectionChanged()
    {
        OnPropertyChanged(nameof(SummaryText));
        Owner.NotifyChanged();
    }
}

/// <summary>Difference between what is registered now and what the user checked.</summary>
public sealed record SelectionDiff(
    IReadOnlyList<string> ModulesAdded,
    IReadOnlyList<string> ModulesRemoved,
    IReadOnlyList<string> ExtensionsAdded,
    IReadOnlyList<string> ExtensionsRemoved,
    IReadOnlyList<string> ModulesToInstall,
    IReadOnlyList<string> ExtensionArguments)
{
    public bool IsEmpty => ModulesToInstall.Count == 0 && ModulesRemoved.Count == 0;
    public int ChangeCount => ExtensionsAdded.Count + ExtensionsRemoved.Count;
}

/// <summary>The checkable tree of the Formats page, built from <c>omnicodec status --json</c>.</summary>
public sealed class SelectionModel
{
    private static readonly Regex IdPattern = new("^[a-z0-9_]+$", RegexOptions.CultureInvariant);
    private static readonly Regex ExtPattern = new(@"^\.[a-z0-9_+\-]+$", RegexOptions.CultureInvariant);
    private int _suspend;

    public SelectionModel(StatusReport status)
    {
        Modules = new ObservableCollection<ModuleItem>(status.Modules.Select(m => new ModuleItem(this, m)));
    }

    public ObservableCollection<ModuleItem> Modules { get; }
    public IEnumerable<ExtensionItem> Extensions => Modules.SelectMany(m => m.Extensions);

    /// <summary>Raised after any toggle or checkbox change (once per bulk operation).</summary>
    public event EventHandler? Changed;

    internal void NotifyChanged()
    {
        if (_suspend == 0) Changed?.Invoke(this, EventArgs.Empty);
    }

    /// <summary>Back to what is registered now.</summary>
    public void ResetToCurrent() => Bulk(() =>
    {
        foreach (var m in Modules)
        {
            m.IsEnabled = m.Installed;
            foreach (var e in m.Extensions) e.IsChecked = e.Selectable && e.InitiallySelected;
        }
    });

    /// <summary>"Sélection recommandée": every usable module on, extensions checked by default only
    /// (never the ones Windows already handles well: formats.toml default = false).</summary>
    public void ApplyRecommended() => Bulk(() =>
    {
        foreach (var m in Modules)
        {
            foreach (var e in m.Extensions) e.IsChecked = e.Selectable && e.Default;
            m.IsEnabled = m.Extensions.Any(e => e.IsChecked) || (m.Installed && !m.Present);
        }
    });

    /// <summary>Shows only what matches <paramref name="text"/> (module, format or extension).</summary>
    public void Filter(string? text)
    {
        var q = (text ?? "").Trim();
        var empty = q.Length == 0;
        foreach (var m in Modules)
        {
            bool moduleMatch = empty || Matches(m.Name, q) || Matches(m.Id, q) || Matches(m.Dll, q);
            bool anyFormat = false;
            foreach (var f in m.Formats)
            {
                bool formatMatch = moduleMatch || Matches(f.Name, q) || Matches(f.Id, q);
                bool anyExt = false;
                foreach (var e in f.Extensions)
                {
                    bool v = formatMatch || Matches(e.Ext, q) || Matches(e.Ext.TrimStart('.'), q);
                    e.IsVisible = v;
                    anyExt |= v;
                }
                f.IsVisible = formatMatch || anyExt;
                anyFormat |= f.IsVisible;
            }
            m.IsVisible = moduleMatch || anyFormat;
            if (!empty && m.IsVisible && !moduleMatch) m.IsExpanded = true;
        }
    }

    public SelectionDiff ComputeDiff()
    {
        var modulesAdded = new List<string>();
        var modulesRemoved = new List<string>();
        var toInstall = new List<string>();
        var extAdded = new List<string>();
        var extRemoved = new List<string>();
        var extArgs = new List<string>();

        foreach (var m in Modules)
        {
            var baseline = m.Extensions.Where(e => e.CurrentlyActive).Select(e => e.Ext).ToHashSet();
            var desired = DesiredActive(m);
            bool on = desired.Count > 0;

            if (m.Installed && !on) modulesRemoved.Add(m.Id);
            if (on && !m.Installed) modulesAdded.Add(m.Id);
            if (on && (!m.Installed || !baseline.SetEquals(desired)))
            {
                toInstall.Add(m.Id);
                foreach (var e in m.Extensions.Where(e => e.Selectable))
                {
                    if (e.IsChecked && !e.Default) extArgs.Add("+" + e.Ext);
                    else if (!e.IsChecked && e.Default) extArgs.Add("-" + e.Ext);
                }
            }
            extAdded.AddRange(desired.Except(baseline));
            extRemoved.AddRange(baseline.Except(desired));
        }

        // "+" first: a value starting with "-" right after --ext is less likely to be taken for an option.
        extArgs = [.. extArgs.Where(a => a[0] == '+'), .. extArgs.Where(a => a[0] == '-')];
        return new SelectionDiff(modulesAdded, modulesRemoved, Sorted(extAdded), Sorted(extRemoved), toInstall, extArgs);
    }

    /// <summary>CLI commands that apply <paramref name="diff"/>: uninstall first, then install.</summary>
    public static IReadOnlyList<CliCommand> BuildCommands(SelectionDiff diff)
    {
        var commands = new List<CliCommand>();
        if (diff.ModulesRemoved.Count > 0)
        {
            Validate(diff.ModulesRemoved, IdPattern);
            commands.Add(new CliCommand(
                ["uninstall", "--modules", string.Join(",", diff.ModulesRemoved), "--json"],
                RequiresElevation: true,
                $"Retrait des modules : {string.Join(", ", diff.ModulesRemoved)}"));
        }
        if (diff.ModulesToInstall.Count > 0)
        {
            Validate(diff.ModulesToInstall, IdPattern);
            Validate(diff.ExtensionArguments.Select(a => a[1..]), ExtPattern);
            var args = new List<string> { "install", "--modules", string.Join(",", diff.ModulesToInstall) };
            if (diff.ExtensionArguments.Count > 0) args.AddRange(["--ext", string.Join(",", diff.ExtensionArguments)]);
            args.Add("--json");
            commands.Add(new CliCommand(args, RequiresElevation: true,
                $"Installation des modules : {string.Join(", ", diff.ModulesToInstall)}"));
        }
        return commands;
    }

    private static HashSet<string> DesiredActive(ModuleItem m)
    {
        var set = new HashSet<string>();
        if (!m.IsEnabled) return set;
        foreach (var e in m.Extensions)
        {
            // An extension the user cannot change keeps its current state while the module stays on.
            if (e.Selectable ? e.IsChecked : e.CurrentlyActive) set.Add(e.Ext);
        }
        return set;
    }

    private void Bulk(Action action)
    {
        _suspend++;
        try { action(); }
        finally { _suspend--; }
        NotifyChanged();
    }

    private static bool Matches(string? value, string query) =>
        value is not null && value.Contains(query, StringComparison.CurrentCultureIgnoreCase);

    private static List<string> Sorted(IEnumerable<string> values) =>
        values.Distinct().OrderBy(v => v, StringComparer.Ordinal).ToList();

    private static void Validate(IEnumerable<string> values, Regex pattern)
    {
        foreach (var v in values)
        {
            if (!pattern.IsMatch(v))
                throw new ArgumentException($"Identifiant refusé dans une commande : « {v} ».");
        }
    }
}
