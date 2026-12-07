using System.Globalization;
using System.IO;
using System.Text;
using System.Windows.Media;

namespace GenerativeIME.DictManager;

public enum ColorSettingMode
{
    None,
    Invert,
    InvertBg,
    Fixed
}

public enum ColorBlindSupportMode
{
    Off,
    Cud,
    HighContrast
}

public sealed class BunsetsuVisualSettings
{
    public bool ShowBadges { get; set; } = true;
    public bool TintRotation { get; set; } = true;
    public int HueStepDeg { get; set; } = 30;
    public ColorBlindSupportMode ColorBlindMode { get; set; } = ColorBlindSupportMode.Off;
}

public sealed class SegmentDisplayStyle
{
    public ColorSettingMode TextColorMode { get; set; } = ColorSettingMode.None;
    public string TextColorHex { get; set; } = "#FFFFFF";
    public ColorSettingMode BgColorMode { get; set; } = ColorSettingMode.None;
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
    public BunsetsuVisualSettings Bunsetsu { get; set; } = new();

    public static DisplayAttributeConfig Default() => new()
    {
        Focus = new SegmentDisplayStyle
        {
            TextColorMode = ColorSettingMode.Fixed,
            TextColorHex = "#FFFFFF",
            BgColorMode = ColorSettingMode.Fixed,
            BgColorHex = "#0066CC",
            UnderlineStyle = "none",
            UnderlineBold = false,
            UseUnderlineColor = false,
            UnderlineColorHex = "#0066CC"
        },
        Input = new SegmentDisplayStyle
        {
            TextColorMode = ColorSettingMode.Fixed,
            TextColorHex = "#FFFFFF",
            BgColorMode = ColorSettingMode.Fixed,
            BgColorHex = "#000000",
            UnderlineStyle = "none",
            UnderlineBold = false,
            UseUnderlineColor = false,
            UnderlineColorHex = "#0000FF"
        }
    };

    public static DisplayAttributeConfig InvertedAppearancePreset() => new()
    {
        Focus = new SegmentDisplayStyle
        {
            TextColorMode = ColorSettingMode.Fixed,
            TextColorHex = "#FFFFFF",
            BgColorMode = ColorSettingMode.Fixed,
            BgColorHex = "#0066CC",
            UnderlineStyle = "none",
            UnderlineBold = false,
            UseUnderlineColor = false,
            UnderlineColorHex = "#0066CC"
        },
        Input = new SegmentDisplayStyle
        {
            TextColorMode = ColorSettingMode.InvertBg,
            TextColorHex = "#FFFFFF",
            BgColorMode = ColorSettingMode.Invert,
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
            TextColorMode = ColorSettingMode.None,
            TextColorHex = "#FFFFFF",
            BgColorMode = ColorSettingMode.None,
            BgColorHex = "#0066CC",
            UnderlineStyle = "squiggle",
            UnderlineBold = true,
            UseUnderlineColor = true,
            UnderlineColorHex = "#DC5000"
        },
        Input = new SegmentDisplayStyle
        {
            TextColorMode = ColorSettingMode.None,
            TextColorHex = "#FFFFFF",
            BgColorMode = ColorSettingMode.None,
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

            if (key.StartsWith("bunsetsu.", StringComparison.Ordinal))
            {
                ApplyBunsetsuField(cfg.Bunsetsu, key[9..], val);
                continue;
            }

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
        sb.AppendLine("# Color format: #RRGGBB | invert | invert_bg | none");
        sb.AppendLine("# Underline format: none | solid | dot | dash | squiggle");
        sb.AppendLine("# Bunsetsu colorblind_mode: off | cud | high_contrast");
        AppendSegment(sb, "focus", cfg.Focus);
        AppendSegment(sb, "input", cfg.Input);
        sb.Append("bunsetsu.badges=").AppendLine(cfg.Bunsetsu.ShowBadges ? "true" : "false");
        sb.Append("bunsetsu.tint_rotation=").AppendLine(cfg.Bunsetsu.TintRotation ? "true" : "false");
        sb.Append("bunsetsu.hue_step=").AppendLine(Math.Clamp(cfg.Bunsetsu.HueStepDeg, 0, 180).ToString(CultureInfo.InvariantCulture));
        sb.Append("bunsetsu.colorblind_mode=").AppendLine(FormatColorBlindMode(cfg.Bunsetsu.ColorBlindMode));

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
                    target.TextColorMode = ColorSettingMode.None;
                }
                else if (lower is "invert" or "inverted")
                {
                    target.TextColorMode = ColorSettingMode.Invert;
                }
                else if (lower is "invert_bg" or "invertbg")
                {
                    target.TextColorMode = ColorSettingMode.InvertBg;
                }
                else if (TryNormalizeHex(val, out var hex))
                {
                    target.TextColorMode = ColorSettingMode.Fixed;
                    target.TextColorHex = hex;
                }
                break;

            case "bg":
                if (lower is "none" or "default")
                {
                    target.BgColorMode = ColorSettingMode.None;
                }
                else if (lower is "invert" or "inverted")
                {
                    target.BgColorMode = ColorSettingMode.Invert;
                }
                else if (TryNormalizeHex(val, out var hex))
                {
                    target.BgColorMode = ColorSettingMode.Fixed;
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

    private static string FormatColor(ColorSettingMode mode, string hex) => mode switch
    {
        ColorSettingMode.Invert => "invert",
        ColorSettingMode.InvertBg => "invert_bg",
        ColorSettingMode.Fixed when TryNormalizeHex(hex, out var norm) => norm,
        _ => "none"
    };

    private static void AppendSegment(StringBuilder sb, string prefix, SegmentDisplayStyle s)
    {
        var textVal = FormatColor(s.TextColorMode, s.TextColorHex);
        var bgVal = FormatColor(s.BgColorMode, s.BgColorHex);
        var ulStyle = ValidUnderlines.Contains(s.UnderlineStyle) ? s.UnderlineStyle : "none";
        var ulColor = s.UseUnderlineColor && TryNormalizeHex(s.UnderlineColorHex, out var uHex) ? uHex : "none";

        sb.Append(prefix).Append(".text=").AppendLine(textVal);
        sb.Append(prefix).Append(".bg=").AppendLine(bgVal);
        sb.Append(prefix).Append(".underline=").AppendLine(ulStyle);
        sb.Append(prefix).Append(".underline_bold=").AppendLine(s.UnderlineBold ? "true" : "false");
        sb.Append(prefix).Append(".underline_color=").AppendLine(ulColor);
    }

    private static void ApplyBunsetsuField(BunsetsuVisualSettings target, string field, string val)
    {
        var lower = val.ToLowerInvariant();
        switch (field)
        {
            case "badges":
                if (lower is "true" or "1" or "yes") target.ShowBadges = true;
                else if (lower is "false" or "0" or "no") target.ShowBadges = false;
                break;

            case "tint_rotation":
                if (lower is "true" or "1" or "yes") target.TintRotation = true;
                else if (lower is "false" or "0" or "no") target.TintRotation = false;
                break;

            case "hue_step":
                if (int.TryParse(val, NumberStyles.Integer, CultureInfo.InvariantCulture, out var deg))
                    target.HueStepDeg = Math.Clamp(deg, 0, 180);
                break;

            case "colorblind_mode":
                if (lower is "off" or "none" or "default")
                    target.ColorBlindMode = ColorBlindSupportMode.Off;
                else if (lower is "cud" or "okabe_ito" or "colorblind" or "on")
                    target.ColorBlindMode = ColorBlindSupportMode.Cud;
                else if (lower is "high_contrast" or "highcontrast" or "hc" or "monochrome")
                    target.ColorBlindMode = ColorBlindSupportMode.HighContrast;
                break;
        }
    }

    public static string FormatColorBlindMode(ColorBlindSupportMode mode) => mode switch
    {
        ColorBlindSupportMode.Cud => "cud",
        ColorBlindSupportMode.HighContrast => "high_contrast",
        _ => "off"
    };

    public static ColorBlindSupportMode ParseColorBlindModeTag(string tag) => tag.ToLowerInvariant() switch
    {
        "cud" => ColorBlindSupportMode.Cud,
        "high_contrast" => ColorBlindSupportMode.HighContrast,
        _ => ColorBlindSupportMode.Off
    };

    private static void RgbToHsl(Color c, out double h, out double s, out double l)
    {
        double r = c.R / 255.0;
        double g = c.G / 255.0;
        double b = c.B / 255.0;
        double cMax = Math.Max(r, Math.Max(g, b));
        double cMin = Math.Min(r, Math.Min(g, b));
        double delta = cMax - cMin;

        l = (cMax + cMin) * 0.5;
        if (delta < 1e-6)
        {
            h = 0.0;
            s = 0.0;
            return;
        }

        s = delta / (1.0 - Math.Abs(2.0 * l - 1.0));
        if (cMax == r) h = 60.0 * (((g - b) / delta) % 6.0);
        else if (cMax == g) h = 60.0 * (((b - r) / delta) + 2.0);
        else h = 60.0 * (((r - g) / delta) + 4.0);
        if (h < 0.0) h += 360.0;
    }

    private static Color HslToRgb(double h, double s, double l)
    {
        s = Math.Clamp(s, 0.0, 1.0);
        l = Math.Clamp(l, 0.0, 1.0);
        h %= 360.0;
        if (h < 0.0) h += 360.0;

        double c = (1.0 - Math.Abs(2.0 * l - 1.0)) * s;
        double x = c * (1.0 - Math.Abs((h / 60.0) % 2.0 - 1.0));
        double m = l - c * 0.5;

        double r1 = 0, g1 = 0, b1 = 0;
        if (h < 60.0) { r1 = c; g1 = x; }
        else if (h < 120.0) { r1 = x; g1 = c; }
        else if (h < 180.0) { g1 = c; b1 = x; }
        else if (h < 240.0) { g1 = x; b1 = c; }
        else if (h < 300.0) { r1 = x; b1 = c; }
        else { r1 = c; b1 = x; }

        static byte ToByte(double v) => (byte)Math.Clamp((int)Math.Round(v * 255.0), 0, 255);
        return Color.FromRgb(ToByte(r1 + m), ToByte(g1 + m), ToByte(b1 + m));
    }

    public static double RelativeLuminance(Color c)
    {
        static double Lin(byte v)
        {
            double x = v / 255.0;
            return x <= 0.03928 ? x / 12.92 : Math.Pow((x + 0.055) / 1.055, 2.4);
        }
        return 0.2126 * Lin(c.R) + 0.7152 * Lin(c.G) + 0.0722 * Lin(c.B);
    }

    public static Color BestContrastText(Color bg) =>
        RelativeLuminance(bg) > 0.35 ? Color.FromRgb(0x11, 0x18, 0x27) : Colors.White;

    public static Color ComputeBunsetsuSlotBg(
        Color baseBg,
        bool isDarkApp,
        int slotIndex,
        ColorBlindSupportMode mode,
        int hueStepDeg = 30)
    {
        int idx = ((slotIndex % 6) + 6) % 6;
        if (mode == ColorBlindSupportMode.Cud)
        {
            Color[] dark =
            [
                Color.FromRgb(0x1E, 0x3A, 0x5F),
                Color.FromRgb(0x6B, 0x3E, 0x00),
                Color.FromRgb(0x0F, 0x4C, 0x5C),
                Color.FromRgb(0x5C, 0x27, 0x51),
                Color.FromRgb(0x5A, 0x4A, 0x00),
                Color.FromRgb(0x28, 0x4B, 0x73),
            ];
            Color[] light =
            [
                Color.FromRgb(0xD6, 0xE9, 0xFA),
                Color.FromRgb(0xFC, 0xE1, 0xB6),
                Color.FromRgb(0xC7, 0xEC, 0xEF),
                Color.FromRgb(0xF2, 0xD5, 0xEB),
                Color.FromRgb(0xFA, 0xEE, 0xAE),
                Color.FromRgb(0xCE, 0xE0, 0xFA),
            ];
            return isDarkApp ? dark[idx] : light[idx];
        }

        if (mode == ColorBlindSupportMode.HighContrast)
        {
            return isDarkApp
                ? (idx % 2 == 0 ? Color.FromRgb(0x14, 0x14, 0x14) : Color.FromRgb(0x3F, 0x3F, 0x46))
                : (idx % 2 == 0 ? Color.FromRgb(0xE5, 0xE7, 0xEB) : Color.FromRgb(0xBD, 0xC5, 0xD1));
        }

        double[] satLevels = [0.26, 0.48, 0.32, 0.56, 0.28, 0.50];
        double[] lightOffsets = [0.00, 0.05, 0.02, 0.07, 0.03, 0.06];
        double clampedHueStep = Math.Clamp(hueStepDeg, 0, 180);

        RgbToHsl(baseBg, out double h, out double s, out double l);
        if (s < 0.06)
        {
            double targetH = (215.0 + idx * clampedHueStep) % 360.0;
            double targetS = satLevels[idx];
            double targetL = l < 0.14
                ? 0.17 + lightOffsets[idx] * 1.1
                : l > 0.88
                    ? 0.89 - lightOffsets[idx] * 1.1
                    : Math.Clamp(l + (idx % 2 == 0 ? -0.03 : 0.05), 0.15, 0.90);
            return HslToRgb(targetH, targetS, targetL);
        }

        double outH = (h + idx * clampedHueStep) % 360.0;
        double satDelta = (satLevels[idx] - 0.36) * 0.85;
        double outS = Math.Clamp(s + satDelta, 0.14, 0.95);
        double lDir = l < 0.5 ? 1.0 : -1.0;
        double outL = Math.Clamp(l + lDir * lightOffsets[idx], 0.12, 0.92);
        return HslToRgb(outH, outS, outL);
    }

    public static Color ComputeBunsetsuLineColor(
        Color baseBg,
        bool isDarkApp,
        int slotIndex,
        ColorBlindSupportMode mode,
        int hueStepDeg = 30)
    {
        int idx = ((slotIndex % 6) + 6) % 6;
        if (mode == ColorBlindSupportMode.Cud)
        {
            Color[] dark =
            [
                Color.FromRgb(0x56, 0xB4, 0xE9),
                Color.FromRgb(0xE6, 0x9F, 0x00),
                Color.FromRgb(0x00, 0xC4, 0x9A),
                Color.FromRgb(0xCC, 0x79, 0xA7),
                Color.FromRgb(0xF0, 0xE4, 0x42),
                Color.FromRgb(0x74, 0xA9, 0xFF),
            ];
            Color[] light =
            [
                Color.FromRgb(0x00, 0x72, 0xB2),
                Color.FromRgb(0xD5, 0x5E, 0x00),
                Color.FromRgb(0x00, 0x7A, 0x5E),
                Color.FromRgb(0x9E, 0x3D, 0x75),
                Color.FromRgb(0x9A, 0x7B, 0x00),
                Color.FromRgb(0x2B, 0x5C, 0x9E),
            ];
            return isDarkApp ? dark[idx] : light[idx];
        }

        if (mode == ColorBlindSupportMode.HighContrast)
        {
            return isDarkApp ? Colors.White : Color.FromRgb(0x11, 0x18, 0x27);
        }

        double clampedHueStep = Math.Clamp(hueStepDeg, 0, 180);
        RgbToHsl(baseBg, out double h, out double s, out double _);
        double baseH = s < 0.06 ? 215.0 : h;
        double targetH = (baseH + idx * clampedHueStep) % 360.0;
        double[] lineSat = [0.74, 0.88, 0.78, 0.92, 0.72, 0.86];
        double targetL = isDarkApp
            ? (idx % 2 == 0 ? 0.64 : 0.72)
            : (idx % 2 == 0 ? 0.38 : 0.46);
        return HslToRgb(targetH, lineSat[idx], targetL);
    }
}
