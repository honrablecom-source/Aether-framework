using System.Windows;
using volt.Core;

namespace volt
{
    public partial class App : Application
    {
        public static AppSettings Settings { get; private set; } = new();

        protected override void OnStartup(StartupEventArgs e)
        {
            AppPaths.Ensure();
            Settings = AppSettings.Load();
            ThemeManager.Load(Settings.Theme);
            AccountService.Load();
            base.OnStartup(e);
            var window = new MainWindow();
            // --offscreen: open outside the visible desktop without focus (automated screenshots)
            if (e.Args.Contains("--offscreen", StringComparer.OrdinalIgnoreCase))
            {
                window.WindowStartupLocation = WindowStartupLocation.Manual;
                window.Left = -4000; window.Top = 100;
                window.ShowActivated = false;
            }
            window.Show();
            // --page=account | --page=settings[:Appearance] opens straight onto a page
            var page = e.Args.FirstOrDefault(a => a.StartsWith("--page=", StringComparison.OrdinalIgnoreCase))?[7..];
            if (page != null) window.OpenPage(page);
        }
    }
}
