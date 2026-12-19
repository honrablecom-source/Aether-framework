using System.IO;
using System.Text.Json;

namespace volt.Core
{
    public static class AppPaths
    {
        /// <summary>Data folder. VOLT_DATA_DIR overrides it (useful for running a second, isolated copy).</summary>
        public static string Root { get; } = Environment.GetEnvironmentVariable("VOLT_DATA_DIR") is { Length: > 0 } custom
            ? custom
            : Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData), "volt");
        public static string Scripts => Path.Combine(Root, "scripts");
        public static string AutoExec => Path.Combine(Root, "autoexec");
        public static string SettingsFile => Path.Combine(Root, "settings.json");
        public static string SessionFile => Path.Combine(Root, "session.json");
        public static string AccountFile => Path.Combine(Root, "account.json");
        public static string Logs => Path.Combine(Root, "logs");

        /// <summary>A path for display, with the Windows user folder replaced so no account name is shown.</summary>
        public static string Display(string path)
        {
            var local = Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData);
            var profile = Environment.GetFolderPath(Environment.SpecialFolder.UserProfile);
            if (path.StartsWith(local, StringComparison.OrdinalIgnoreCase)) return "%LocalAppData%" + path[local.Length..];
            if (path.StartsWith(profile, StringComparison.OrdinalIgnoreCase)) return "%UserProfile%" + path[profile.Length..];
            return path;
        }

        public static void Ensure()
        {
            Directory.CreateDirectory(Scripts);
            Directory.CreateDirectory(AutoExec);
            Directory.CreateDirectory(Logs);
        }
    }

    /// <summary>Every user preference shown on the Settings page. Saved as JSON next to the scripts.</summary>
    public sealed class AppSettings
    {
        // Editor
        public int FontSize { get; set; } = 14;
        public string FontFamily { get; set; } = "Cascadia Code";
        public int TabSize { get; set; } = 4;
        public bool InsertSpaces { get; set; } = true;
        public string WordWrap { get; set; } = "Off";
        public string RenderWhitespace { get; set; } = "Selection";
        public bool MinimapEnabled { get; set; } = true;
        public string MinimapSide { get; set; } = "Right";
        public string CursorStyle { get; set; } = "Line";
        public string CursorBlinking { get; set; } = "Blink";

        // Appearance
        public string Theme { get; set; } = "Volt Dark";
        public int ZoomLevel { get; set; }
        public bool PrivacyMode { get; set; } = true;
        public bool StatusBar { get; set; } = true;
        public string ActivityBarPosition { get; set; } = "Left";
        public bool AlwaysOnTop { get; set; }

        // Client
        public int BridgePort { get; set; } = 24892;
        public bool AutoExecuteOnConnect { get; set; } = true;
        public bool MultiInstance { get; set; } = true;
        public string RunTarget { get; set; } = "Selected Terminal";
        public string DecompilerMode { get; set; } = "Default";
        public int DecompilerTimeout { get; set; } = 10;
        public bool SaveInstanceScripts { get; set; } = true;
        public string SaveInstanceMode { get; set; } = "Full";

        // Workbench
        public string StartupEditor { get; set; } = "Home";
        public bool UninstallFilesOnClose { get; set; } = true;
        public bool AutoUpdateFiles { get; set; } = true;
        public int TerminalFontSize { get; set; } = 13;
        public string TerminalFontFamily { get; set; } = "System Monospace";
        public bool AutoCloseDisconnected { get; set; }
        public bool KeepFocusOnDisconnected { get; set; } = true;
        public int TerminalLogStorage { get; set; } = 512;

        // Layout state
        public double SidebarWidth { get; set; } = 255;
        public double PanelHeight { get; set; } = 199;
        public bool SidebarCollapsed { get; set; }
        public string ExplorerView { get; set; } = "Folders";
        public List<string> Recent { get; set; } = new();
        /// <summary>Roblox install folder picked on the Home page; null = detect automatically.</summary>
        public string? RobloxFolder { get; set; }

        static readonly JsonSerializerOptions Json = new() { WriteIndented = true };

        public static AppSettings Load()
        {
            try
            {
                if (File.Exists(AppPaths.SettingsFile))
                    return JsonSerializer.Deserialize<AppSettings>(File.ReadAllText(AppPaths.SettingsFile)) ?? new();
            }
            catch { }
            return new AppSettings();
        }

        public void Save()
        {
            try
            {
                Directory.CreateDirectory(AppPaths.Root);
                File.WriteAllText(AppPaths.SettingsFile, JsonSerializer.Serialize(this, Json));
            }
            catch { }
        }
    }

    public sealed class SessionTab
    {
        public string Title { get; set; } = "";
        public string? Path { get; set; }
        public string Content { get; set; } = "";
        public bool Dirty { get; set; }
    }

    public sealed class SessionState
    {
        public List<SessionTab> Tabs { get; set; } = new();
        public int Active { get; set; }
        public int NextUntitled { get; set; } = 1;
    }
}
