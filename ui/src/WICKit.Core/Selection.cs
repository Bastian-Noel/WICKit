using System.Collections.ObjectModel;
using System.Text.RegularExpressions;

namespace WICKit.Core;

public enum BadgeKind { Windows, WICKit, Missing, Neutral }

/// <summary>Small label shown next to a module, format or extension.</summary>
public sealed record Badge(string Text, BadgeKind Kind, string Tooltip);

/// <summary>An external component (Ghostscript) a format needs, and whether it is installed on this machine.
/// Shown as a puzzle piece: red when missing, green when present.</summary>
public sealed record ComponentRequirement(string Id, string Name, bool Present)
{
    public string Tooltip => $"Nécessite {Name} — {(Present ? "installé" : "manquant")}";

    internal static ComponentRequirement? Of(IEnumerable<FormatItem> formats)
    {
        var needed = formats.SelectMany(f => f.RequiresExternal.Select(c => (Component: c, Format: f))).ToList();
        if (needed.Count == 0) return null;
        var id = needed[0].Component;
        var present = !needed.Any(n => n.Format.ExternalMissing.Contains(n.Component, StringComparer.OrdinalIgnoreCase));
        return new ComponentRequirement(id, ModuleCatalog.ComponentName(id), present);
    }
}

/// <summary>One extension checkbox.</summary>
public sealed class ExtensionItem : Observable
{
    private bool _isChecked;
    private bool _isVisible = true;
    private bool _isHighlighted;

    internal ExtensionItem(ModuleItem module, FormatItem format, ExtensionInfo info)
    {
        Module = module;
        Format = format;
        Ext = info.Ext;
        Default = info.Default;
        CatalogDefault = info.CatalogDefault ?? info.Default;
        MissingComponent = format.ExternalMissing.FirstOrDefault();
        WindowsDecoder = string.IsNullOrWhiteSpace(info.WindowsDecoder) ? null : info.WindowsDecoder;
        WicChoice = string.IsNullOrWhiteSpace(info.WicChoice) ? null : info.WicChoice;
        // "selected" is the current selection of an installed module, or the proposal for another one.
        InitiallySelected = info.Selected;
        _isChecked = Selectable && info.Selected;
    }

    public ModuleItem Module { get; }
    public FormatItem Format { get; }
    public string Ext { get; }

    /// <summary>Name of the format the extension belongs to (shown under the extension in the grid).</summary>
    public string FormatName => Format.Name;

    /// <summary>The external component this very extension needs (formats.toml requires_external), or null.</summary>
    public ComponentRequirement? Requirement => ComponentRequirement.Of([Format]);

    /// <summary>The puzzle piece is shown next to the extension only when the module's other extensions do not
    /// need the component (the card shows it alone when every extension needs it).</summary>
    public bool ShowRequirement => Requirement is not null && Module.HasMixedRequirements;
    public bool ShowComponentMissing => ShowRequirement && Requirement is { Present: false };
    public bool ShowComponentOk => ShowRequirement && Requirement is { Present: true };
    public string ComponentTooltip => Requirement?.Tooltip ?? "";
    /// <summary>Checked by default on this machine (excludes what Windows already handles and what lacks a component).</summary>
    public bool Default { get; }

    /// <summary>formats.toml <c>default</c>: false for formats not recommended whatever the machine.</summary>
    public bool CatalogDefault { get; }

    /// <summary>Id of the external component this extension needs and that is missing, or null.</summary>
    public string? MissingComponent { get; }

    /// <summary>What the module switch checks: recommended by the catalog and not already handled by Windows.</summary>
    public bool CheckedBySwitch => Selectable && CatalogDefault && WindowsDecoder is null;

    public bool InitiallySelected { get; }
    public string? WindowsDecoder { get; }
    public string? WicChoice { get; }
    public IReadOnlyList<Badge> Badges => BuildBadges();
    public bool HasBadges => Badges.Count > 0;

    /// <summary>The user may check it: module DLL present, format implemented and its plugins present.</summary>
    public bool Selectable => Module.Present && Format.Implemented && Format.Available;

    /// <summary>Registered now (baseline of the diff).</summary>
    public bool CurrentlyActive => Module.Installed && InitiallySelected;

    public bool IsDecodedByWICKit =>
        WicChoice is not null && WicChoice.Contains("WICKit", StringComparison.OrdinalIgnoreCase);

    public bool IsChecked
    {
        get => _isChecked;
        set
        {
            if (!Selectable) value = false;
            if (!Set(ref _isChecked, value)) return;
            OnPropertyChanged(nameof(Badges));
            OnPropertyChanged(nameof(HasBadges));
            Module.NotifySelectionChanged();
        }
    }

    /// <summary>Found by the current search: shown with a colored background.</summary>
    public bool IsHighlighted
    {
        get => _isHighlighted;
        internal set => Set(ref _isHighlighted, value);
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
        var badges = new List<Badge>(Format.Badges);
        if (IsDecodedByWICKit)
            badges.Add(new Badge("Géré par WICKit", BadgeKind.WICKit,
                $"Windows utilise actuellement le décodeur « {WicChoice} » pour {Ext} : miniatures et ouverture dans Photos ou Paint."));
        if (WindowsDecoder is not null)
        {
            if (_isChecked && !CurrentlyActive)
                badges.Add(new Badge("Remplace le décodeur de Windows", BadgeKind.Windows,
                    $"Windows décode déjà {Ext} avec « {WindowsDecoder} » ; en cochant cette case, WICKit prend sa place."));
            else
                badges.Add(new Badge($"Déjà géré par Windows ({WindowsDecoder})", BadgeKind.Windows,
                    $"Un autre décodeur fonctionne déjà sur cet ordinateur pour {Ext} ; WICKit ne le remplace que si vous cochez la case."));
        }
        if (_isChecked && MissingComponent is { } component)
        {
            var name = ModuleCatalog.ComponentName(component);
            badges.Add(new Badge($"⚠ Nécessite {name}", BadgeKind.Missing,
                $"{name} n'est pas installé (ou trop ancien) : {Ext} ne sera activé qu'une fois le composant en place."));
        }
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
        ExternalMissing = info.ExternalMissing;
        RequiresExternal = info.RequiresExternal;
        Extensions = info.Extensions.Select(e => new ExtensionItem(module, this, e)).ToList();
        var badges = new List<Badge>();
        if (!Implemented)
            badges.Add(new Badge("Pas encore disponible", BadgeKind.Neutral,
                "Ce format n'est pas encore décodé par WICKit : il ne peut pas être activé."));
        else if (!Available)
            badges.Add(new Badge("Composant manquant", BadgeKind.Missing,
                "Le décodeur de ce format a besoin d'un plugin absent de cette version (par exemple le décodeur HEVC)."));
        Badges = badges;
    }

    public ModuleItem Module { get; }
    public string Id { get; }
    public string Name { get; }
    /// <summary>Logo of the format (Assets/Logos/&lt;name&gt;.png), null when it has none.</summary>
    public string? LogoName => FormatLogos.For(Id);
    public string? LogoUri => FormatLogos.Uri(LogoName);
    public bool HasLogo => LogoName is not null;
    public bool Implemented { get; }
    public bool Available { get; }
    /// <summary>External components this format needs and that are missing.</summary>
    public IReadOnlyList<string> ExternalMissing { get; }
    /// <summary>External components this format needs, present or not.</summary>
    public IReadOnlyList<string> RequiresExternal { get; }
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
        var description = ModuleCatalog.Describe(Id, info.Name);
        Title = description.Title;
        Summary = description.Summary;
    }

    internal SelectionModel Owner { get; }
    public string Id { get; }
    public string Name { get; }
    public string Dll { get; }

    /// <summary>Plain-language title (falls back to the CLI name for an unknown module).</summary>
    public string Title { get; }

    /// <summary>One sentence about what the module is for; empty for an unknown module.</summary>
    public string Summary { get; }

    public bool Present { get; }
    public bool Installed { get; }
    public IReadOnlyList<FormatItem> Formats { get; }
    public IEnumerable<ExtensionItem> Extensions => Formats.SelectMany(f => f.Extensions);

    /// <summary>The extensions the current search keeps, for the responsive grid of an expanded family (a hidden
    /// item would still take a cell, so the grid is given only the visible ones).</summary>
    public IReadOnlyList<ExtensionItem> VisibleExtensions => Extensions.Where(e => e.IsVisible).ToList();

    internal void NotifyVisibleExtensionsChanged() => OnPropertyChanged(nameof(VisibleExtensions));

    /// <summary>Distinct logos of the module's formats (at most <see cref="FormatLogos.CardMax"/>), for the card header.</summary>
    public IReadOnlyList<string> LogoUris => FormatLogos.CardLogos(Formats.Select(f => f.Id)).Select(n => FormatLogos.Uri(n)!).ToList();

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
            if (value && !Owner.InBulk) CheckDefaultsIfNone();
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

    /// <summary>Not in this version at all: no switch, shown in the "not available yet" group.</summary>
    public bool IsUnavailable => !Present && !Installed;

    public bool IsAvailable => !IsUnavailable;

    /// <summary>The extensions as small text under the title: ".tga .pcx …" (no count: the card says it already).</summary>
    public string ExtensionsPreview => ModuleCatalog.PreviewExtensions(Extensions.Select(e => e.Ext), 6, showCount: false);

    /// <summary>The external component some format of this module needs (Ghostscript), or null.</summary>
    public ComponentRequirement? Requirement => ComponentRequirement.Of(Formats);
    public bool ShowComponentMissing => Requirement is { Present: false };
    public bool ShowComponentOk => Requirement is { Present: true };
    public string ComponentTooltip => Requirement?.Tooltip ?? "";

    /// <summary>Some extensions need a component and some do not (EPS but not SVG): the puzzle piece is then repeated
    /// next to each extension concerned.</summary>
    public bool HasMixedRequirements =>
        Formats.Any(f => f.RequiresExternal.Count > 0) && Formats.Any(f => f.RequiresExternal.Count == 0);

    /// <summary>Tooltip for the technical details (the file behind the module).</summary>
    public string TechnicalInfo => string.IsNullOrEmpty(Dll) ? Id : $"{Id} ({Dll})";

    public string StateText =>
        IsUnavailable ? "Pas inclus dans cette version"
        : Installed && !Present ? "Activé (fichier introuvable)"
        : Installed ? "Activé"
        : "Non activé";

    public string SummaryText
    {
        get
        {
            int selectable = Extensions.Count(e => e.Selectable);
            int checkedCount = Extensions.Count(e => e.IsChecked);
            if (selectable == 0) return IsUnavailable ? "" : "Aucune extension disponible";
            return IsEnabled
                ? $"{checkedCount} cochée{(checkedCount > 1 ? "s" : "")} sur {selectable}"
                : $"{selectable} extension{(selectable > 1 ? "s" : "")}";
        }
    }

    public string ToggleAccessibleName => $"Activer : {Title}";

    /// <summary>Switching a card on checks its extensions, except the ones Windows already handles and the ones
    /// the catalog does not recommend (they stay checkable by hand). An installed card gets its registered set back.</summary>
    private void CheckDefaultsIfNone()
    {
        if (Extensions.Any(e => e.IsChecked)) return;
        foreach (var e in Extensions)
            e.IsChecked = Installed ? e.Selectable && e.InitiallySelected : e.CheckedBySwitch;
    }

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
    IReadOnlyList<string> ExtensionArguments,
    IReadOnlyList<BlockedExtension> Blocked)
{
    public bool IsEmpty => ModulesToInstall.Count == 0 && ModulesRemoved.Count == 0;

    /// <summary>Number shown in the Apply button: extensions added or removed (at least 1 for a module-only change).</summary>
    public int ChangeCount => IsEmpty ? 0 : Math.Max(1, ExtensionsAdded.Count + ExtensionsRemoved.Count);
}

/// <summary>A checked extension whose external component is missing: it cannot be registered yet.</summary>
public sealed record BlockedExtension(string Ext, string FormatId, string FormatName, string Module, string Component);

/// <summary>Extensions the user asked for while a component was missing, now ready to be activated.</summary>
public sealed record PendingActivation(string Component, string ComponentName, string Label,
    IReadOnlyList<ExtensionItem> Extensions);

/// <summary>The checkable tree of the Formats page, built from <c>wickit status --json</c>.</summary>
public sealed class SelectionModel
{
    private static readonly Regex IdPattern = new("^[a-z0-9_]+$", RegexOptions.CultureInvariant);
    private static readonly Regex ExtPattern = new(@"^\.[a-z0-9_+\-]+$", RegexOptions.CultureInvariant);
    private int _suspend;
    private Dictionary<string, bool>? _expandedBeforeSearch;

    public SelectionModel(StatusReport status)
    {
        // Usable modules first, the ones missing from this version last; each group in catalog order
        // (unknown modules keep the CLI order after the known ones).
        var ordered = status.Modules.Select((m, i) => (Item: new ModuleItem(this, m), Index: i))
            .OrderBy(x => x.Item.IsUnavailable)
            .ThenBy(x => ModuleCatalog.OrderOf(x.Item.Id))
            .ThenBy(x => x.Index)
            .Select(x => x.Item);
        Modules = new ObservableCollection<ModuleItem>(ordered);
    }

    /// <summary>Modules that can be switched on or off.</summary>
    public IEnumerable<ModuleItem> AvailableModules => Modules.Where(m => m.IsAvailable);

    /// <summary>Modules missing from this version ("Pas encore disponibles").</summary>
    public IEnumerable<ModuleItem> UnavailableModules => Modules.Where(m => m.IsUnavailable);

    public ObservableCollection<ModuleItem> Modules { get; }
    public IEnumerable<ExtensionItem> Extensions => Modules.SelectMany(m => m.Extensions);

    internal bool InBulk => _suspend > 0;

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

    /// <summary>Nothing is activated yet: proposes the recommended selection as pending changes (the user confirms
    /// with Apply). Returns false, and changes nothing, when formats are already activated.</summary>
    public bool PreselectRecommendedIfNoneActive()
    {
        if (Extensions.Any(e => e.CurrentlyActive) || Modules.Any(m => m.Installed)) return false;
        ApplyRecommended();
        return true;
    }

    /// <summary>"Tout sélectionner": every usable module on, every extension that can be checked, checked.</summary>
    public void SelectAll() => Bulk(() =>
    {
        foreach (var m in Modules)
        {
            foreach (var e in m.Extensions) e.IsChecked = e.Selectable;
            m.IsEnabled = m.Extensions.Any(e => e.IsChecked) || (m.Installed && !m.Present);
        }
    });

    /// <summary>"Tout désélectionner": every module off and every extension unchecked (what is installed is then removed
    /// by Apply).</summary>
    public void SelectNone() => Bulk(() =>
    {
        foreach (var m in Modules)
        {
            foreach (var e in m.Extensions) e.IsChecked = false;
            m.IsEnabled = false;
        }
    });

    /// <summary>
    /// Search: the cards that contain a match are expanded, the others collapsed, and the matching extensions are
    /// highlighted. Clearing the search puts every card back to the state it had before the search began.
    /// </summary>
    public void Filter(string? text)
    {
        var q = (text ?? "").Trim();
        var empty = q.Length == 0;
        if (empty)
        {
            foreach (var m in Modules)
            {
                m.IsVisible = true;
                foreach (var f in m.Formats)
                {
                    f.IsVisible = true;
                    foreach (var e in f.Extensions) { e.IsVisible = true; e.IsHighlighted = false; }
                }
                if (_expandedBeforeSearch is not null && _expandedBeforeSearch.TryGetValue(m.Id, out var was)) m.IsExpanded = was;
            }
            _expandedBeforeSearch = null;
            foreach (var m in Modules) m.NotifyVisibleExtensionsChanged();
            return;
        }

        _expandedBeforeSearch ??= Modules.ToDictionary(m => m.Id, m => m.IsExpanded);
        foreach (var m in Modules)
        {
            bool moduleMatch = Matches(m.Name, q) || Matches(m.Title, q) || Matches(m.Id, q) || Matches(m.Dll, q);
            bool anyFormat = false;
            foreach (var f in m.Formats)
            {
                bool formatMatch = moduleMatch || Matches(f.Name, q) || Matches(f.Id, q);
                bool anyExt = false;
                foreach (var e in f.Extensions)
                {
                    bool extMatch = Matches(e.Ext, q) || Matches(e.Ext.TrimStart('.'), q);
                    e.IsHighlighted = extMatch;
                    e.IsVisible = formatMatch || extMatch;
                    anyExt |= extMatch;
                }
                f.IsVisible = formatMatch || anyExt;
                anyFormat |= f.IsVisible;
            }
            // Cards without a match are hidden (and collapsed, so they come back collapsed if shown meanwhile);
            // the ones with a match are opened.
            m.IsVisible = moduleMatch || anyFormat;
            m.IsExpanded = m.IsVisible;
            m.NotifyVisibleExtensionsChanged();
        }
    }

    /// <summary>True when the current search matches something in <paramref name="module"/>.</summary>
    public static bool HasMatch(ModuleItem module) => module.Extensions.Any(e => e.IsHighlighted) || module.Formats.Any(f => f.IsVisible);

    /// <param name="excludeBlocked">Treat the extensions that need a missing component as unchecked (the CLI refuses
    /// them): what is actually applied when the user chooses to go on without the component.</param>
    public SelectionDiff ComputeDiff(bool excludeBlocked = false)
    {
        var blocked = new List<BlockedExtension>();
        var modulesAdded = new List<string>();
        var modulesRemoved = new List<string>();
        var toInstall = new List<string>();
        var extAdded = new List<string>();
        var extRemoved = new List<string>();
        var extArgs = new List<string>();

        foreach (var m in Modules)
        {
            var baseline = m.Extensions.Where(e => e.CurrentlyActive).Select(e => e.Ext).ToHashSet();
            var desired = DesiredActive(m, excludeBlocked);
            bool on = desired.Count > 0;
            foreach (var e in m.Extensions.Where(e => IsBlocked(m, e)))
                blocked.Add(new BlockedExtension(e.Ext, e.Format.Id, e.Format.Name, m.Id, e.MissingComponent!));

            if (m.Installed && !on) modulesRemoved.Add(m.Id);
            if (on && !m.Installed) modulesAdded.Add(m.Id);
            if (on && (!m.Installed || !baseline.SetEquals(desired)))
            {
                toInstall.Add(m.Id);
                foreach (var e in m.Extensions.Where(e => e.Selectable))
                {
                    if (excludeBlocked && IsBlocked(m, e)) continue;
                    if (e.IsChecked && !e.Default) extArgs.Add("+" + e.Ext);
                    else if (!e.IsChecked && e.Default) extArgs.Add("-" + e.Ext);
                }
            }
            extAdded.AddRange(desired.Except(baseline));
            extRemoved.AddRange(baseline.Except(desired));
        }

        // "+" first: a value starting with "-" right after --ext is less likely to be taken for an option.
        extArgs = [.. extArgs.Where(a => a[0] == '+'), .. extArgs.Where(a => a[0] == '-')];
        return new SelectionDiff(modulesAdded, modulesRemoved, Sorted(extAdded), Sorted(extRemoved), toInstall, extArgs, blocked);
    }

    /// <summary>CLI commands that apply <paramref name="diff"/>: uninstall first, then install.</summary>
    /// <param name="runtimePackage">Folder of the package to copy first (<c>runtime install --from</c>) when the decoders
    /// are not copied to the runtime folder yet: one batch, so one administrator prompt for everything.</param>
    public static IReadOnlyList<CliCommand> BuildCommands(SelectionDiff diff, string? runtimePackage = null)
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
            if (!string.IsNullOrWhiteSpace(runtimePackage))
                commands.Insert(0, InstallCommands.RuntimeInstall(runtimePackage, InstallMode.Portable, null));
        }
        return commands;
    }

    private static bool IsBlocked(ModuleItem m, ExtensionItem e) =>
        m.IsEnabled && e.IsChecked && e.MissingComponent is not null && !e.CurrentlyActive;

    /// <summary>
    /// The pending extensions (component id → extensions, from the app settings) whose component is now present
    /// and that are not registered yet: to offer for activation. Unknown or already active ones are ignored.
    /// </summary>
    public IReadOnlyList<PendingActivation> ReadyPending(IReadOnlyDictionary<string, List<string>> pending)
    {
        var result = new List<PendingActivation>();
        foreach (var (component, list) in pending)
        {
            var items = list
                .Select(x => Extensions.FirstOrDefault(e => string.Equals(e.Ext, x, StringComparison.OrdinalIgnoreCase)))
                .Where(e => e is { Selectable: true, CurrentlyActive: false, MissingComponent: null })
                .Select(e => e!).ToList();
            if (items.Count == 0) continue;
            var label = string.Join(", ", items.Select(e => e.Format.Id.ToUpperInvariant()).Distinct());
            result.Add(new PendingActivation(component, ModuleCatalog.ComponentName(component), label, items));
        }
        return result;
    }

    /// <summary>The pending extensions that no longer need to wait: already registered, or not known any more.</summary>
    public IReadOnlyList<string> ObsoletePending(IReadOnlyList<string> pending) =>
        pending.Where(x =>
        {
            var e = Extensions.FirstOrDefault(e => string.Equals(e.Ext, x, StringComparison.OrdinalIgnoreCase));
            return e is null || e.CurrentlyActive;
        }).ToList();

    /// <summary>The single elevated install that activates <paramref name="items"/> (keeps the modules' other extensions).</summary>
    public static IReadOnlyList<CliCommand> BuildActivation(IEnumerable<ExtensionItem> items, string? runtimePackage = null)
    {
        var list = items.ToList();
        if (list.Count == 0) return [];
        var modules = list.Select(e => e.Module.Id).Distinct().ToList();
        var args = list.Select(e => "+" + e.Ext).Distinct().ToList();
        Validate(modules, IdPattern);
        Validate(args.Select(a => a[1..]), ExtPattern);
        var install = new CliCommand(["install", "--modules", string.Join(",", modules), "--ext", string.Join(",", args), "--json"],
            RequiresElevation: true, $"Activation : {string.Join(", ", list.Select(e => e.Ext))}");
        return string.IsNullOrWhiteSpace(runtimePackage)
            ? [install]
            : [InstallCommands.RuntimeInstall(runtimePackage, InstallMode.Portable, null), install];
    }

    private static HashSet<string> DesiredActive(ModuleItem m, bool excludeBlocked)
    {
        var set = new HashSet<string>();
        if (!m.IsEnabled) return set;
        foreach (var e in m.Extensions)
        {
            // An extension the user cannot change keeps its current state while the module stays on.
            if (excludeBlocked && IsBlocked(m, e)) continue;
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
