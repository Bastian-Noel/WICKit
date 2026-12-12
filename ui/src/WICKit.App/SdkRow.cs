using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using WICKit.Core;

namespace WICKit.App;

/// <summary>View model of one external component on the "Composants externes" page.</summary>
public sealed class SdkRow : Observable
{
    private bool _installed, _fetching, _otherFetching, _justInstalled;
    private double _progress;
    private bool _indeterminate = true;
    private string _step = "";
    private FetchResult? _verified;
    private string? _outcomeTitle, _outcomeMessage;
    private InfoBarSeverity _severity = InfoBarSeverity.Informational;

    public SdkRow(SdkInfo info)
    {
        Info = info;
        _installed = info.Installed;
        var known = ModuleCatalog.ComponentName(info.Id);
        Name = known != info.Id ? known : string.IsNullOrWhiteSpace(info.Name) ? info.Id : info.Name!;
        ModulesText = ModuleCatalog.ComponentUsage(info.Id, info.Modules);
        Detail = Messages.CliText(info.Detail, "");
        DownloadLabel = Loc.Format("Sdk_Download", Name);
        CopyLabel = Loc.Format("Sdk_Copy", Name);
        ChooseLabel = Loc.Format("Sdk_Choose", Name);
        CancelLabel = Loc.Format("Sdk_Cancel", Name);
        ProgressLabel = Loc.Format("Sdk_Progress", Name);
        LaunchLabel = Loc.Format("Sdk_Launch", Name);
    }

    public SdkInfo Info { get; }
    public string Id => Info.Id;
    public string Name { get; }
    public string ModulesText { get; }
    public string Detail { get; }
    public string DownloadLabel { get; }
    public string CopyLabel { get; }
    /// <summary>Official download page (copied by "Copy link").</summary>
    public string? Page => Info.Page;
    public string DropHint => Loc.Get("Sdk_DropHint");
    public string ChooseLabel { get; }
    public string CancelLabel { get; }
    public string ProgressLabel { get; }
    public string LaunchLabel { get; }

    public string StateText => _installed
            ? (string.IsNullOrEmpty(Info.Version) ? Loc.Get("Sdk_Installed") : Loc.Format("Sdk_InstalledVersion", Info.Version))
        : Info.TooOld ? Loc.Format("Sdk_TooOld", Info.Version)
        : Loc.Get("Sdk_NotInstalled");

    /// <summary>Set once the component was seen installed during this visit: "Back to formats".</summary>
    public Visibility ShowBack => _justInstalled ? Visibility.Visible : Visibility.Collapsed;
    public bool IsFetching => _fetching;
    public bool IsInstalled => _installed;
    public FetchResult? Verified => _verified;

    public bool CanStart => !_otherFetching;
    public Visibility ShowStart => !_installed && !_fetching ? Visibility.Visible : Visibility.Collapsed;
    public Visibility ShowCancel => _fetching ? Visibility.Visible : Visibility.Collapsed;
    public Visibility ShowProgress => _fetching ? Visibility.Visible : Visibility.Collapsed;
    public Visibility ShowOutcome => _outcomeTitle is null ? Visibility.Collapsed : Visibility.Visible;
    public Visibility ShowFileInfo => _verified is null ? Visibility.Collapsed : Visibility.Visible;
    /// <summary>The launch button exists only for a file the CLI verified; a refused file never gets one.</summary>
    public Visibility ShowLaunch => _verified is { CanRunInstaller: true } && !_installed ? Visibility.Visible : Visibility.Collapsed;
    public double ProgressValue => _progress;
    public bool IsIndeterminate => _indeterminate;
    public string Step => _step;
    public string OutcomeTitle => _outcomeTitle ?? "";
    public string OutcomeMessage => _outcomeMessage ?? "";
    public InfoBarSeverity OutcomeSeverity => _severity;

    public string FileLine => _verified is null ? "" : Loc.Format("Sdk_FileLine", _verified.File, FormatSize(_verified.Size));
    public string SignerLine => _verified?.Signature is { } s
        ? Loc.Format("Comp_Dialog_Signer", s.Signer ?? Loc.Get("Msg_Unknown")) + (s.PublisherOk ? " " + Loc.Get("Sdk_ExpectedPublisher") : "")
        : "";
    public string HashLine => _verified is null ? "" : Loc.Format("Comp_Dialog_Sha", _verified.Sha256);

    public void SetInstalled(bool installed, bool justInstalled = false)
    {
        _installed = installed;
        _justInstalled = installed && justInstalled;
        Notify(nameof(StateText), nameof(ShowStart), nameof(ShowLaunch), nameof(ShowBack));
    }

    /// <summary>The installer was started: the page watches for the component to appear.</summary>
    public bool WaitingForInstall { get; private set; }

    /// <summary>Another row is downloading: the start buttons are disabled (one fetch at a time).</summary>
    public void SetOtherFetching(bool value)
    {
        _otherFetching = value;
        Notify(nameof(CanStart));
    }

    public void Begin(string step)
    {
        _fetching = true;
        _verified = null;
        _outcomeTitle = _outcomeMessage = null;
        _progress = 0;
        _indeterminate = true;
        _step = step;
        Notify(nameof(ShowStart), nameof(ShowCancel), nameof(ShowProgress), nameof(ShowOutcome), nameof(ShowFileInfo),
            nameof(ShowLaunch), nameof(ProgressValue), nameof(IsIndeterminate), nameof(Step));
    }

    public void SetProgress(double fraction, string step)
    {
        _indeterminate = false;
        _progress = Math.Clamp(fraction, 0, 1) * 100;
        if (!string.IsNullOrWhiteSpace(Messages.CliText(step, ""))) _step = step;
        Notify(nameof(ProgressValue), nameof(IsIndeterminate), nameof(Step));
    }

    public void End()
    {
        _fetching = false;
        Notify(nameof(ShowStart), nameof(ShowCancel), nameof(ShowProgress));
    }

    public void ShowMessage(InfoBarSeverity severity, string title, string message)
    {
        _severity = severity;
        _outcomeTitle = title;
        _outcomeMessage = message;
        Notify(nameof(OutcomeSeverity), nameof(OutcomeTitle), nameof(OutcomeMessage), nameof(ShowOutcome));
    }

    public void ShowVerified(FetchResult result)
    {
        _verified = result;
        ShowMessage(InfoBarSeverity.Success, Loc.Get("Sdk_Verified"),
            Messages.CliText(result.Message, Loc.Get("Sdk_VerifiedText")));
        Notify(nameof(ShowFileInfo), nameof(ShowLaunch), nameof(FileLine), nameof(SignerLine), nameof(HashLine));
    }

    public void Launched()
    {
        WaitingForInstall = true;
        OnPropertyChanged(nameof(WaitingForInstall));
        ShowMessage(InfoBarSeverity.Success, Loc.Get("Sdk_Launched"), Loc.Get("Sdk_LaunchedText"));
    }

    private void Notify(params string[] names)
    {
        foreach (var n in names) OnPropertyChanged(n);
    }

    private static string FormatSize(long bytes) => bytes switch
    {
        <= 0 => Loc.Get("Sdk_SizeUnknown"),
        < 1024 * 1024 => Loc.Format("Sdk_SizeKb", $"{bytes / 1024.0:0.#}"),
        _ => Loc.Format("Sdk_SizeMb", $"{bytes / 1048576.0:0.#}"),
    };
}
