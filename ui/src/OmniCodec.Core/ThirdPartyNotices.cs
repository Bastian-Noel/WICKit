namespace OmniCodec.Core;

public sealed record NoticeEntry(string Component, string Licence, string Usage);

/// <summary>Reads the table of THIRD_PARTY_NOTICES.md (copied next to the app) for the "À propos" section.</summary>
public static class ThirdPartyNotices
{
    public const string FileName = "THIRD_PARTY_NOTICES.md";

    public static (List<NoticeEntry> Entries, List<string> Paragraphs) Parse(string markdown)
    {
        var entries = new List<NoticeEntry>();
        var paragraphs = new List<string>();
        bool headerSeen = false;
        var current = new List<string>();
        foreach (var raw in markdown.Replace("\r", "").Split('\n'))
        {
            var line = raw.Trim();
            if (line.StartsWith('|'))
            {
                Flush();
                var cells = line.Trim('|').Split('|').Select(c => Clean(c.Trim())).ToArray();
                if (cells.All(c => c.Length == 0 || c.All(ch => ch is '-' or ':' or ' '))) continue;  // separator row
                if (!headerSeen) { headerSeen = true; continue; }                                       // header row
                entries.Add(new NoticeEntry(cells.ElementAtOrDefault(0) ?? "", cells.ElementAtOrDefault(1) ?? "",
                    cells.ElementAtOrDefault(2) ?? ""));
            }
            else if (line.Length == 0 || line.StartsWith('#'))
            {
                Flush();
            }
            else
            {
                current.Add(Clean(line));
            }
        }
        Flush();
        return (entries, paragraphs);

        void Flush()
        {
            if (current.Count > 0) paragraphs.Add(string.Join(' ', current));
            current.Clear();
        }
    }

    private static string Clean(string s) => s.Replace("**", "").Replace("`", "");
}
