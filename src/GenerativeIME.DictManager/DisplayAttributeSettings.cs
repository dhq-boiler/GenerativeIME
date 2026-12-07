using System.Globalization;
using System.IO;
using System.Text;
using System.Windows.Media;

namespace GenerativeIME.DictManager;

public sealed class SegmentDisplayStyle
{
    public bool UseTextColor { get; set; }
    public string TextColorHex { get; set; } = "#FFFFFF";
    public bool UseBgColor { get; set; }
    public string BgColorHex { get; set; } = "#000000";
    public string UnderlineStyle { get; set; } = "none";
    public bool UnderlineBold { get; set; }
    public bool UseUnderlineColor { get; set; }
    public string UnderlineColorHex { get; set; } = "#0000FF";
}

public sealed class DisplayAttributeConfig
{
    public SegmentDisplayStyle Focus { get; set; } = new();
    public SegmentDisplayStyle Input { get; set; } = new();

    public static DisplayAttributeConfig Default() => new()
    {
        Focus = new SegmentDisplayStyle
        {
            UseTextColor = true,
            TextColorHex = "#FFFFFF",
            UseBgColor = true,
            BgColorHex = "#0066CC",
            UnderlineStyle = "none",
            UnderlineBold = false,
            UseUnderlineColor = false,
            UnderlineColorHex = "#0066CC"
        },
        Input = new SegmentDisplayStyle
        {
            UseTextColor = true,
            TextColorHex = "#FFFFFF",
            UseBgColor = true,
            BgColorHex = "#000000",
            UnderlineStyle = "none",
            UnderlineBold = false,
            UseUnderlineColor = false,
            UnderlineColorHex = "#0000FF"
        }
    };

    public static DisplayAttributeConfig LegacyUnderlinePreset() => new()
    {
        Focus = new SegmentDisplayStyle
        {
            UseTextColor = false,
            TextColorHex = "#FFFFFF",
            UseBgColor = false,
            BgColorHex = "#0066CC",
            UnderlineStyle = "squiggle",
            UnderlineBold = true,
            UseUnderlineColor = true,
            UnderlineColorHex = "#DC5000"
        },
        Input = new SegmentDisplayStyle
        {
            UseTextColor = false,
            TextColorHex = "#FFFFFF",
            UseBgColor = false,
            BgColorHex = "#000000",
            UnderlineStyle = "solid",
            UnderlineBold = false,
            UseUnderlineColor = true,
            UnderlineColorHex = "#0000FF"
        }
    };
}

public static class DisplayAttributeStore
{
    private static readonly string[] ValidUnderlines = ["none", "solid", "dot", "dash", "squiggle"];

    public static string SettingsPath()
    {
        var appData = Environment.GetFolderPath(Environment.SpecialFolder.ApplicationData);
        return Path.Combine(appData, "GenerativeIME", "display-attributes.ini");
    }

    public static bool TryNormalizeHex(string? raw, out string normalized)
    {
        normalized = "";
        if (string.IsNullOrWhiteSpace(raw))
        {
            return false;
        }

        var s = raw.Trim();
        if (s.StartsWith('#'))
        {
            s = s[1..];
        }

        if (s.Length != 6 || !uint.TryParse(s, NumberStyles.HexNumber, CultureInfo.InvariantCulture, out _))
        {
            return false;
        }

        normalized = "#" + s.ToUpperInvariant();
        return true;
    }

    public static bool TryParseColor(string? raw, out Color color)
    {
        color = Colors.Transparent;
        if (!TryNormalizeHex(raw, out var norm))
        {
            return false;
        }

        var r = byte.Parse(norm.AsSpan(1, 2), NumberStyles.HexNumber, CultureInfo.InvariantCulture);
        var g = byte.Parse(norm.AsSpan(3, 2), NumberStyles.HexNumber, CultureInfo.InvariantCulture);
        var b = byte.Parse(norm.AsSpan(5, 2), NumberStyles.HexNumber, CultureInfo.InvariantCulture);
        color = Color.FromRgb(r, g, b);
        return true;
    }

    public static DisplayAttributeConfig Load()
    {
        var cfg = DisplayAttributeConfig.Default();
        var path = SettingsPath();
        if (!File.Exists(path))
        {
            return cfg;
        }

        foreach (var rawLine in File.ReadAllLines(path, Encoding.UTF8))
        {
            var line = rawLine.Trim();
            if (line.Length == 0 || line.StartsWith('#') || line.StartsWith(';'))
            {
                continue;
            }

            var eq = line.IndexOf('=');
            if (eq <= 0)
            {
                continue;
            }

            var key = line[..eq].Trim().ToLowerInvariant();
            var val = line[(eq + 1)..].Trim();

            SegmentDisplayStyle? target = null;
            string field;
            if (key.StartsWith("focus.", StringComparison.Ordinal))
            {
                target = cfg.Focus;
                field = key[6..];
            }
            else if (key.StartsWith("input.", StringComparison.Ordinal))
            {
                target = cfg.Input;
                field = key[6..];
            }
            else
            {
                continue;
            }

            ApplyField(target, field, val);
        }

        return cfg;
    }

    public static void Save(DisplayAttributeConfig cfg)
    {
        var path = SettingsPath();
        var dir = Path.GetDirectoryName(path);
        if (!string.IsNullOrEmpty(dir))
        {
            Directory.CreateDirectory(dir);
        }

        var sb = new StringBuilder();
        sb.AppendLine("# GenerativeIME composition display attributes");
        sb.AppendLine("# Color format: #RRGGBB or none");
        sb.AppendLine("# Underline format: none | solid | dot | dash | squiggle");
        AppendSegment(sb, "focus", cfg.Focus);
        AppendSegment(sb, "input", cfg.Input);

        var tmp = path + ".tmp";
        File.WriteAllText(tmp, sb.ToString(), new UTF8Encoding(false));
        File.Move(tmp, path, overwrite: true);
    }

    private static void ApplyField(SegmentDisplayStyle target, string field, string val)
    {
        var lower = val.ToLowerInvariant();
        switch (field)
        {
            case "text":
                if (lower is "none" or "default")
                {
                    target.UseTextColor = false;
                }
                else if (TryNormalizeHex(val, out var hex))
                {
                    target.UseTextColor = true;
                    target.TextColorHex = hex;
                }
                break;

            case "bg":
                if (lower is "none" or "default")
                {
                    target.UseBgColor = false;
                }
                else if (TryNormalizeHex(val, out var hex))
                {
                    target.UseBgColor = true;
                    target.BgColorHex = hex;
                }
                break;

            case "underline":
                if (ValidUnderlines.Contains(lower))
                {
                    target.UnderlineStyle = lower;
                }
                break;

            case "underline_bold":
                if (lower is "true" or "1" or "yes") target.UnderlineBold = true;
                else if (lower is "false" or "0" or "no") target.UnderlineBold = false;
                break;

            case "underline_color":
                if (lower is "none" or "default")
                {
                    target.UseUnderlineColor = false;
                }
                else if (TryNormalizeHex(val, out var hex))
                {
                    target.UseUnderlineColor = true;
                    target.UnderlineColorHex = hex;
                }
                break;
        }
    }

    private static void AppendSegment(StringBuilder sb, string prefix, SegmentDisplayStyle s)
    {
        var textVal = s.UseTextColor && TryNormalizeHex(s.TextColorHex, out var tHex) ? tHex : "none";
        var bgVal = s.UseBgColor && TryNormalizeHex(s.BgColorHex, out var bHex) ? bHex : "none";
        var ulStyle = ValidUnderlines.Contains(s.UnderlineStyle) ? s.UnderlineStyle : "none";
        var ulColor = s.UseUnderlineColor && TryNormalizeHex(s.UnderlineColorHex, out var uHex) ? uHex : "none";

        sb.Append(prefix).Append(".text=").AppendLine(textVal);
        sb.Append(prefix).Append(".bg=").AppendLine(bgVal);
        sb.Append(prefix).Append(".underline=").AppendLine(ulStyle);
        sb.Append(prefix).Append(".underline_bold=").AppendLine(s.UnderlineBold ? "true" : "false");
        sb.Append(prefix).Append(".underline_color=").AppendLine(ulColor);
    }
}
