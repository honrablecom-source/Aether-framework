using System.IO;
using System.Text.Json;
using System.Text.Json.Serialization;
using System.Windows;
using System.Windows.Media;

namespace volt.Core
{
    public sealed class ThemeDefinition
    {
        public string Name { get; set; } = "Volt Dark";
        public bool IsDark { get; set; } = true;
        [JsonIgnore] public bool Packaged { get; set; }
        /// <summary>App colours (WPF brush keys) as #RRGGBB.</summary>
        public Dictionary<string, string> Colors { get; set; } = new();
        /// <summary>Monaco colours: editor.* keys and token.* syntax colours.</summary>
        public Dictionary<string, string> Editor { get; set; } = new();

        public ThemeDefinition Clone(string name) => new()
        {
            Name = name,
            IsDark = IsDark,
            Colors = new Dictionary<string, string>(Colors),
            Editor = new Dictionary<string, string>(Editor),
        };
    }

    /// <summary>Owns the packaged and custom themes and pushes the active one into the app resources.</summary>
    public static class ThemeManager
    {
        public static event Action<ThemeDefinition>? ThemeChanged;
        public static ThemeDefinition Current { get; private set; } = Dark();
        public static List<ThemeDefinition> Themes { get; } = new();

        static string ThemeDir => Path.Combine(AppPaths.Root, "themes");
        static readonly JsonSerializerOptions Json = new() { WriteIndented = true };

        public static readonly string[] AppKeys =
        {
            "Bg.Title", "Bg.Base", "Bg.Editor", "Bg.Deep", "Bg.Input", "Bg.Button", "Bg.Badge", "Bg.Hover", "Bg.Selected",
            "Border.Title", "Border", "Border.Alt", "Border.Strong", "Border.Badge", "Border.Nav", "Border.Panel",
            "Text.Bright", "Text.Primary", "Text.Secondary", "Text.Muted", "Text.Faint", "Text.Disabled",
            "Accent", "Modified", "Danger", "Danger.Bg", "Danger.Border", "Success",
            "Toggle.On", "Toggle.OnBorder", "Toggle.Thumb", "Toggle.Off", "Toggle.OffThumb",
            "Scrollbar", "Progress.Track", "Progress.Fill", "Logo.Primary", "Logo.Secondary",
            "Bg.Field", "Danger.Soft", "Step.Ring", "Step.Line", "Step.LineDim",
        };

        public static ThemeDefinition Dark() => new()
        {
            Name = "Volt Dark", IsDark = true, Packaged = true,
            Colors = new()
            {
                ["Bg.Title"] = "#161616", ["Bg.Base"] = "#171717", ["Bg.Editor"] = "#131313", ["Bg.Deep"] = "#111111",
                ["Bg.Input"] = "#141414", ["Bg.Button"] = "#242424", ["Bg.Badge"] = "#2C2C2C", ["Bg.Hover"] = "#222222",
                ["Bg.Selected"] = "#242424",
                ["Border.Title"] = "#242424", ["Border"] = "#252525", ["Border.Alt"] = "#262626", ["Border.Strong"] = "#363636",
                ["Border.Badge"] = "#5A5A5A", ["Border.Nav"] = "#4A4A4A", ["Border.Panel"] = "#212121",
                ["Text.Bright"] = "#E5E5E5", ["Text.Primary"] = "#CCCCCC", ["Text.Secondary"] = "#A3A3A3",
                ["Text.Muted"] = "#8F8F8F", ["Text.Faint"] = "#737373", ["Text.Disabled"] = "#6C6C6C",
                ["Accent"] = "#A3A3A3", ["Modified"] = "#E2AD09", ["Danger"] = "#EF4444", ["Danger.Bg"] = "#361E1E",
                ["Danger.Border"] = "#5E2626", ["Success"] = "#22C55E",
                ["Toggle.On"] = "#3A3A3A", ["Toggle.OnBorder"] = "#6D6D6D", ["Toggle.Thumb"] = "#F2F2F2",
                ["Toggle.Off"] = "#292929", ["Toggle.OffThumb"] = "#CCCCCC",
                ["Scrollbar"] = "#313131", ["Progress.Track"] = "#262626", ["Progress.Fill"] = "#4A4A4A",
                ["Logo.Primary"] = "#C8C8C8", ["Logo.Secondary"] = "#C8C8C8",
                ["Bg.Field"] = "#191919", ["Danger.Soft"] = "#251717", ["Step.Ring"] = "#3A3A3B", ["Step.Line"] = "#2E2E2E", ["Step.LineDim"] = "#202020",
            },
            Editor = new()
            {
                ["editor.background"] = "#131313", ["editor.foreground"] = "#D4D4D4",
                ["editor.lineHighlightBackground"] = "#1A1A1A", ["editorLineNumber.foreground"] = "#636369",
                ["editorLineNumber.activeForeground"] = "#CCCCCC", ["editorCursor.foreground"] = "#CFC6FF",
                ["editor.selectionBackground"] = "#264F78", ["editorIndentGuide.background1"] = "#262626",
                ["editorIndentGuide.activeBackground1"] = "#3A3A3A",
                ["token.comment"] = "#5E6878", ["token.keyword"] = "#C586C0", ["token.string"] = "#CE9178",
                ["token.number"] = "#B5CEA8", ["token.function"] = "#DCDCAA", ["token.variable"] = "#9CDCFE",
                ["token.constant"] = "#569CD6", ["token.type"] = "#4EC9B0", ["token.operator"] = "#D4D4D4",
            },
        };

        public static ThemeDefinition Light() => new()
        {
            Name = "Volt Light", IsDark = false, Packaged = true,
            Colors = new()
            {
                ["Bg.Title"] = "#EFEFEF", ["Bg.Base"] = "#F3F3F3", ["Bg.Editor"] = "#FFFFFF", ["Bg.Deep"] = "#E6E6E6",
                ["Bg.Input"] = "#FFFFFF", ["Bg.Button"] = "#E9E9E9", ["Bg.Badge"] = "#E6E6E6", ["Bg.Hover"] = "#E4E4E4",
                ["Bg.Selected"] = "#E2E2E2",
                ["Border.Title"] = "#DCDCDC", ["Border"] = "#DDDDDD", ["Border.Alt"] = "#D6D6D6", ["Border.Strong"] = "#C8C8C8",
                ["Border.Badge"] = "#A8A8A8", ["Border.Nav"] = "#B8B8B8", ["Border.Panel"] = "#DADADA",
                ["Text.Bright"] = "#111111", ["Text.Primary"] = "#262626", ["Text.Secondary"] = "#4D4D4D",
                ["Text.Muted"] = "#666666", ["Text.Faint"] = "#7A7A7A", ["Text.Disabled"] = "#A0A0A0",
                ["Accent"] = "#555555", ["Modified"] = "#C98F00", ["Danger"] = "#DC2626", ["Danger.Bg"] = "#FBE9E9",
                ["Danger.Border"] = "#EFB4B4", ["Success"] = "#16A34A",
                ["Toggle.On"] = "#5A5A5A", ["Toggle.OnBorder"] = "#4A4A4A", ["Toggle.Thumb"] = "#FFFFFF",
                ["Toggle.Off"] = "#D4D4D4", ["Toggle.OffThumb"] = "#FFFFFF",
                ["Scrollbar"] = "#C9C9C9", ["Progress.Track"] = "#DDDDDD", ["Progress.Fill"] = "#9A9A9A",
                ["Logo.Primary"] = "#3A3A3A", ["Logo.Secondary"] = "#3A3A3A",
                ["Bg.Field"] = "#FFFFFF", ["Danger.Soft"] = "#FDECEC", ["Step.Ring"] = "#C8C8C8", ["Step.Line"] = "#C8C8C8", ["Step.LineDim"] = "#DDDDDD",
            },
            Editor = new()
            {
                ["editor.background"] = "#FFFFFF", ["editor.foreground"] = "#1F1F1F",
                ["editor.lineHighlightBackground"] = "#F3F3F3", ["editorLineNumber.foreground"] = "#9A9A9A",
                ["editorLineNumber.activeForeground"] = "#262626", ["editorCursor.foreground"] = "#5B4BC4",
                ["editor.selectionBackground"] = "#ADD6FF", ["editorIndentGuide.background1"] = "#E3E3E3",
                ["editorIndentGuide.activeBackground1"] = "#C8C8C8",
                ["token.comment"] = "#7A8494", ["token.keyword"] = "#AF00DB", ["token.string"] = "#A31515",
                ["token.number"] = "#098658", ["token.function"] = "#795E26", ["token.variable"] = "#001080",
                ["token.constant"] = "#0000FF", ["token.type"] = "#267F99", ["token.operator"] = "#1F1F1F",
            },
        };

        public static void Load(string activeName)
        {
            Themes.Clear();
            Themes.Add(Dark());
            Themes.Add(Light());
            try
            {
                if (Directory.Exists(ThemeDir))
                    foreach (var f in Directory.GetFiles(ThemeDir, "*.json"))
                    {
                        var t = JsonSerializer.Deserialize<ThemeDefinition>(File.ReadAllText(f));
                        if (t != null && !Themes.Any(x => x.Name == t.Name)) Themes.Add(Normalize(t));
                    }
            }
            catch { /* a broken theme file must not stop the app */ }
            Apply(Themes.FirstOrDefault(t => t.Name == activeName) ?? Themes[0]);
        }

        /// <summary>Fills any key a custom theme leaves out from the packaged theme of the same mode.</summary>
        static ThemeDefinition Normalize(ThemeDefinition t)
        {
            var b = t.IsDark ? Dark() : Light();
            foreach (var kv in b.Colors) t.Colors.TryAdd(kv.Key, kv.Value);
            foreach (var kv in b.Editor) t.Editor.TryAdd(kv.Key, kv.Value);
            return t;
        }

        public static void Apply(ThemeDefinition theme)
        {
            Current = theme;
            var res = Application.Current.Resources;
            foreach (var key in AppKeys)
            {
                var hex = theme.Colors.TryGetValue(key, out var v) ? v : "#FF00FF";
                var brush = new SolidColorBrush(ParseColor(hex));
                brush.Freeze();
                res[key] = brush;
                res[key + ".Color"] = brush.Color;
            }
            ThemeChanged?.Invoke(theme);
        }

        public static void Save(ThemeDefinition theme)
        {
            if (theme.Packaged) return;
            Directory.CreateDirectory(ThemeDir);
            File.WriteAllText(FileFor(theme.Name), JsonSerializer.Serialize(theme, Json));
        }

        public static void Delete(ThemeDefinition theme)
        {
            if (theme.Packaged) return;
            Themes.Remove(theme);
            try { File.Delete(FileFor(theme.Name)); } catch { }
        }

        public static void Rename(ThemeDefinition theme, string newName)
        {
            if (theme.Packaged || string.IsNullOrWhiteSpace(newName) || Themes.Any(t => t != theme && t.Name == newName)) return;
            try { File.Delete(FileFor(theme.Name)); } catch { }
            theme.Name = newName;
            Save(theme);
        }

        public static ThemeDefinition Duplicate(ThemeDefinition source)
        {
            string baseName = source.Name + " Copy", name = baseName;
            for (int i = 2; Themes.Any(t => t.Name == name); i++) name = $"{baseName} {i}";
            var copy = source.Clone(name);
            Themes.Add(copy);
            Save(copy);
            return copy;
        }

        public static string Export(ThemeDefinition t) => JsonSerializer.Serialize(t, Json);

        public static ThemeDefinition Import(string json)
        {
            var t = JsonSerializer.Deserialize<ThemeDefinition>(json) ?? throw new InvalidDataException("The file is not a theme.");
            if (string.IsNullOrWhiteSpace(t.Name)) t.Name = "Imported Theme";
            string name = t.Name;
            for (int i = 2; Themes.Any(x => x.Name == name); i++) name = $"{t.Name} {i}";
            t.Name = name;
            Normalize(t);
            Themes.Add(t);
            Save(t);
            return t;
        }

        static string FileFor(string name)
        {
            foreach (var c in Path.GetInvalidFileNameChars()) name = name.Replace(c, '_');
            return Path.Combine(ThemeDir, name + ".json");
        }

        public static Color ParseColor(string hex)
        {
            try { return (Color)ColorConverter.ConvertFromString(hex); }
            catch { return Colors.Magenta; }
        }
    }
}
