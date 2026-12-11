using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using OmniCodec.Core;

namespace OmniCodec.App;

/// <summary>Picks the badge template of a <see cref="Badge"/> kind.</summary>
public sealed partial class BadgeTemplateSelector : DataTemplateSelector
{
    public DataTemplate? WindowsTemplate { get; set; }
    public DataTemplate? OmniCodecTemplate { get; set; }
    public DataTemplate? MissingTemplate { get; set; }
    public DataTemplate? NeutralTemplate { get; set; }

    protected override DataTemplate? SelectTemplateCore(object item) => (item as Badge)?.Kind switch
    {
        BadgeKind.Windows => WindowsTemplate,
        BadgeKind.OmniCodec => OmniCodecTemplate,
        BadgeKind.Missing => MissingTemplate,
        _ => NeutralTemplate,
    };

    protected override DataTemplate? SelectTemplateCore(object item, DependencyObject container) => SelectTemplateCore(item);
}

/// <summary>Picks the severity icon of a doctor issue.</summary>
public sealed partial class SeverityIconSelector : DataTemplateSelector
{
    public DataTemplate? ErrorTemplate { get; set; }
    public DataTemplate? WarningTemplate { get; set; }
    public DataTemplate? InfoTemplate { get; set; }

    protected override DataTemplate? SelectTemplateCore(object item) => (item as DoctorIssue)?.Level switch
    {
        IssueSeverity.Error => ErrorTemplate,
        IssueSeverity.Warning => WarningTemplate,
        _ => InfoTemplate,
    };

    protected override DataTemplate? SelectTemplateCore(object item, DependencyObject container) => SelectTemplateCore(item);
}
