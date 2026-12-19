using System.Collections.ObjectModel;
using System.Collections.Specialized;
using System.ComponentModel;
using System.Diagnostics;
using System.IO;
using System.Runtime.InteropServices;
using System.Text.Json;
using System.Text.Json.Nodes;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Data;
using System.Windows.Input;
using System.Windows.Interop;
using System.Windows.Media;
using System.Windows.Media.Animation;
using System.Windows.Shapes;
using System.Windows.Shell;
using System.Windows.Threading;
using Microsoft.Web.WebView2.Core;
using Microsoft.Win32;
using volt.Core;
using UiIcon = volt.Core.Icon;

namespace volt
{
    public partial class MainWindow : Window, INotifyPropertyChanged
    {
        // ------------------------------------------------------------ models
        sealed class EditorTab
        {
            public string Id = Guid.NewGuid().ToString("N");
            public string Title = "";
            public string? Path;
            public bool Dirty;
            public bool IsHome;
            public Border Element = null!;
            public TextBlock Label = null!;
            public UiIcon Glyph = null!;
            public FrameworkElement Accent = null!;
            public Grid Trailing = null!;
            public Ellipse? DirtyDot;
            public Button? CloseButton;
            public string Content = "";
        }

        public sealed class TermLine
        {
            public LogLevel Level { get; init; }
            public string Text { get; init; } = "";
            public DateTime Time { get; init; } = DateTime.Now;
            public string Display => $"[{Time:HH:mm:ss}] {Text}";
            public Brush Brush => Level switch
            {
                LogLevel.Warning => (Brush)Application.Current.Resources["Modified"],
                LogLevel.Error => (Brush)Application.Current.Resources["Danger"],
                LogLevel.System => (Brush)Application.Current.Resources["Text.Faint"],
                _ => (Brush)Application.Current.Resources["Text.Primary"],
            };
        }

        sealed class TerminalSession
        {
            public Instance Instance = null!;
            public ObservableCollection<TermLine> Lines = new();
            public ICollectionView View = null!;
            public bool Connected = true;
            public Border Tab = null!;
        }

        // ------------------------------------------------------------ state
        readonly List<EditorTab> _tabs = new();
        EditorTab? _active;
        EditorTab? _lastEditor;
        int _nextUntitled = 1;
        bool _monacoReady;
        readonly List<string> _pendingMessages = new();
        bool _contentChanged;
        readonly DispatcherTimer _autosave = new() { Interval = TimeSpan.FromSeconds(4) };

        readonly InstanceBridge _bridge = new();
        readonly List<TerminalSession> _terminals = new();
        TerminalSession? _activeTerminal;
        readonly HashSet<LogLevel> _levels = new() { LogLevel.Info, LogLevel.Warning, LogLevel.Error, LogLevel.System };
        string _terminalFilter = "";
        StreamWriter? _log;
        string? _logPath;

        bool _closingConfirmed;
        bool _showingInstances;
        static AppSettings S => App.Settings;

        public event PropertyChangedEventHandler? PropertyChanged;
        public FontFamily TerminalFont => new(S.TerminalFontFamily == "System Monospace" ? "Consolas" : S.TerminalFontFamily + ", Consolas");
        public double TerminalFontSize => S.TerminalFontSize;

        public MainWindow()
        {
            InitializeComponent();
            DataContext = this;

            ScriptsSection.RootPath = AppPaths.Scripts;
            AutoExecSection.RootPath = AppPaths.AutoExec;
            foreach (var s in new[] { ScriptsSection, AutoExecSection })
            {
                s.FlatView = S.ExplorerView == "List";
                s.OpenRequested += OpenFile;
                s.RunRequested += async p => await RunScriptAsync(SafeRead(p), System.IO.Path.GetFileName(p));
                s.Renamed += OnFileRenamed;
                s.Deleted += OnFileDeleted;
                s.Watch();
            }
            FoldersText.Text = S.ExplorerView;


            AccountPage.BackRequested += ShowWorkbench;
            SettingsPage.BackRequested += ShowWorkbench;
            SettingsPage.SettingChanged += ApplySetting;

            ThemeManager.ThemeChanged += _ => { SendTheme(); RefreshTerminalBrushes(); };

            _bridge.Connected += i => Dispatcher.BeginInvoke(() => OnInstanceConnected(i));
            _bridge.Disconnected += i => Dispatcher.BeginInvoke(() => OnInstanceDisconnected(i));
            _bridge.Output += (i, lvl, msg) => Dispatcher.BeginInvoke(() => AppendLine(i, lvl, msg));
            _bridge.Start(S.BridgePort);

            _autosave.Tick += async (_, _) => { if (_contentChanged) await SaveSessionAsync(); };
            _autosave.Start();

            StateChanged += (_, _) => UpdateMaximizeState();
            SourceInitialized += (_, _) => ApplyDwm();
            Loaded += async (_, _) => await InitEditorAsync();
            Closing += MainWindow_Closing;
            PreviewKeyDown += MainWindow_PreviewKeyDown;

            CreateHomeTab();
            RestoreSession();
            ApplyAllSettings();
            UpdateInstanceStatus();
        }

        // ============================================================ window chrome
        [DllImport("dwmapi.dll")] static extern int DwmSetWindowAttribute(IntPtr hwnd, int attr, ref int value, int size);

        void ApplyDwm()
        {
            var hwnd = new WindowInteropHelper(this).Handle;
            int dark = ThemeManager.Current.IsDark ? 1 : 0;
            DwmSetWindowAttribute(hwnd, 20, ref dark, sizeof(int));      // immersive dark mode
            int round = 2;
            DwmSetWindowAttribute(hwnd, 33, ref round, sizeof(int));     // rounded corners
        }

        void UpdateMaximizeState()
        {
            bool max = WindowState == WindowState.Maximized;
            MaxGlyph.Kind = max ? "win-restore" : "win-max";
            MaxButton.ToolTip = max ? "Restore" : "Maximize";
            // a maximized WindowChrome window hangs past the screen by the frame width;
            // normally the content sits 1px inside the frame like the reference
            var f = SystemParameters.WindowResizeBorderThickness;
            Root.Margin = max ? new Thickness(f.Left + 4, f.Top + 4, f.Right + 4, f.Bottom + 4) : new Thickness(1);
        }

        void Minimize_Click(object sender, RoutedEventArgs e) => WindowState = WindowState.Minimized;
        void Maximize_Click(object sender, RoutedEventArgs e) => WindowState = WindowState == WindowState.Maximized ? WindowState.Normal : WindowState.Maximized;
        void Close_Click(object sender, RoutedEventArgs e) => Close();

        // ============================================================ pages
        void ShowWorkbench()
        {
            AccountPage.Visibility = Visibility.Collapsed;
            SettingsPage.Visibility = Visibility.Collapsed;
            Workbench.Visibility = Visibility.Visible;
            TitleText.Text = "Volt - 1.0.27";
            if (_active is { IsHome: false }) Post(new { type = "focus" });
        }

        void Account_Click(object sender, RoutedEventArgs e)
        {
            Workbench.Visibility = Visibility.Collapsed;
            SettingsPage.Visibility = Visibility.Collapsed;
            AccountPage.Visibility = Visibility.Visible;
            TitleText.Text = "Account";
        }

        void Settings_Click(object sender, RoutedEventArgs e)
        {
            Workbench.Visibility = Visibility.Collapsed;
            AccountPage.Visibility = Visibility.Collapsed;
            SettingsPage.Visibility = Visibility.Visible;
            TitleText.Text = "Settings";
        }

        void Home_Click(object sender, RoutedEventArgs e) => Activate(_tabs[0]);

        public void OpenPage(string page)
        {
            var parts = page.Split(':', 2);
            switch (parts[0].ToLowerInvariant())
            {
                case "account": Account_Click(this, new RoutedEventArgs()); break;
                case "settings":
                    Settings_Click(this, new RoutedEventArgs());
                    if (parts.Length > 1) SettingsPage.Navigate(parts[1]);
                    break;
                case "home": Activate(_tabs[0]); break;
            }
        }

        void Instances_Click(object sender, RoutedEventArgs e)
        {
            _showingInstances = !_showingInstances;
            ExplorerSections.Visibility = _showingInstances ? Visibility.Collapsed : Visibility.Visible;
            InstancesSection.Visibility = _showingInstances ? Visibility.Visible : Visibility.Collapsed;
            ExplorerActions.Visibility = _showingInstances ? Visibility.Collapsed : Visibility.Visible;
            ExplorerTitle.Text = _showingInstances ? "Instances" : "Explorer";
            RenderInstanceList();
        }

        // ============================================================ Monaco
        async Task InitEditorAsync()
        {
            try
            {
                var env = await CoreWebView2Environment.CreateAsync(null, System.IO.Path.Combine(AppPaths.Root, "WebView2"));
                await EditorView.EnsureCoreWebView2Async(env);
                var core = EditorView.CoreWebView2;
                core.Settings.AreDefaultContextMenusEnabled = false;
                core.Settings.IsStatusBarEnabled = false;
                core.Settings.AreBrowserAcceleratorKeysEnabled = false;
                core.Settings.IsZoomControlEnabled = false;
                core.Settings.AreDevToolsEnabled = Debugger.IsAttached;
                core.SetVirtualHostNameToFolderMapping("volt.local", AppContext.BaseDirectory, CoreWebView2HostResourceAccessKind.Allow);
                core.WebMessageReceived += OnWebMessage;
                EditorView.ZoomFactor = Zoom;
                core.Navigate("https://volt.local/Editor/index.html");
            }
            catch (Exception ex)
            {
                MessageBox.Show(this, "The code editor needs the Microsoft Edge WebView2 Runtime.\n\n" + ex.Message, "Volt", MessageBoxButton.OK, MessageBoxImage.Error);
            }
        }

        void OnWebMessage(object? sender, CoreWebView2WebMessageReceivedEventArgs e)
        {
            JsonNode? msg;
            try { msg = JsonNode.Parse(e.WebMessageAsJson); } catch { return; }
            switch (msg?["type"]?.GetValue<string>())
            {
                case "ready":
                    _monacoReady = true;
                    SendOptions();
                    SendTheme();
                    foreach (var t in _tabs.Where(t => !t.IsHome))
                        Post(new { type = "open", id = t.Id, value = t.Content, dirty = t.Dirty, activate = false });
                    foreach (var m in _pendingMessages) EditorView.CoreWebView2.PostWebMessageAsJson(m);
                    _pendingMessages.Clear();
                    if (_active is { IsHome: false }) Post(new { type = "activate", id = _active.Id });
                    break;
                case "cursor":
                    StatusCursor.Text = $"Ln {msg["line"]}, Col {msg["column"]}";
                    break;
                case "dirty":
                    var tab = _tabs.FirstOrDefault(t => t.Id == msg["id"]?.GetValue<string>());
                    if (tab != null) { tab.Dirty = msg["dirty"]!.GetValue<bool>(); UpdateTabVisual(tab); }
                    _contentChanged = true;
                    break;
                case "changed":
                    _contentChanged = true;
                    break;
                case "command":
                    switch (msg["name"]?.GetValue<string>())
                    {
                        case "save": _ = SaveActiveAsync(); break;
                        case "newTab": NewUntitled(); break;
                        case "closeTab": if (_active is { IsHome: false }) _ = CloseTabAsync(_active); break;
                        case "toggleSidebar": ToggleSidebar(); break;
                    }
                    break;
            }
        }

        void Post(object message)
        {
            var json = JsonSerializer.Serialize(message);
            if (_monacoReady && EditorView.CoreWebView2 != null) EditorView.CoreWebView2.PostWebMessageAsJson(json);
            else _pendingMessages.Add(json);
        }

        async Task<string> GetValueAsync(EditorTab tab)
        {
            if (!_monacoReady || EditorView.CoreWebView2 is null) return tab.Content;

            var call = EditorView.CoreWebView2.ExecuteScriptAsync($"getValue({JsonSerializer.Serialize(tab.Id)})");

            // The WebView answers off-thread and a wedged renderer never answers at
            // all; an unbounded await here is what made the first Run of a session sit
            // there doing nothing. Cap it and fall back to the text the tab last held.
            var settled = await Task.WhenAny(call, Task.Delay(1500));
            if (settled != call) return tab.Content;

            try { return JsonSerializer.Deserialize<string>(await call) ?? ""; }
            catch { return tab.Content; }
        }

        void SendOptions() => Post(new
        {
            type = "options",
            options = new
            {
                fontSize = S.FontSize, fontFamily = S.FontFamily, tabSize = S.TabSize, insertSpaces = S.InsertSpaces,
                wordWrap = S.WordWrap, renderWhitespace = S.RenderWhitespace, minimapEnabled = S.MinimapEnabled,
                minimapSide = S.MinimapSide, cursorStyle = S.CursorStyle, cursorBlinking = S.CursorBlinking,
            },
        });

        void SendTheme()
        {
            var t = ThemeManager.Current;
            var colors = t.Editor.Where(kv => !kv.Key.StartsWith("token.")).ToDictionary(kv => kv.Key, kv => kv.Value);
            var tokens = t.Editor.Where(kv => kv.Key.StartsWith("token.")).ToDictionary(kv => kv.Key[6..], kv => kv.Value);
            Post(new { type = "theme", theme = new { dark = t.IsDark, colors, tokens } });
            if (t.Editor.TryGetValue("editor.background", out var bg))
            {
                var c = ThemeManager.ParseColor(bg);
                EditorView.DefaultBackgroundColor = System.Drawing.Color.FromArgb(c.A, c.R, c.G, c.B);
            }
            if (IsLoaded) ApplyDwm();
        }

        // ============================================================ tabs
        void CreateHomeTab()
        {
            var home = new EditorTab { Title = "Home", IsHome = true };
            BuildTabElement(home);
            _tabs.Add(home);
            TabStrip.Children.Add(home.Element);
        }

        EditorTab AddTab(string title, string? path, string content, bool dirty, bool activate = true)
        {
            var tab = new EditorTab { Title = title, Path = path, Content = content, Dirty = dirty };
            BuildTabElement(tab);
            _tabs.Add(tab);
            TabStrip.Children.Add(tab.Element);
            Post(new { type = "open", id = tab.Id, value = content, dirty, activate = false });

            // Restored tabs are created without activation, so tracking the editor
            // only in Activate() left Run with nothing to aim at after a restart —
            // pressing it opened a blank tab instead. Any editor tab is a candidate.
            _lastEditor = tab;
            if (activate) Activate(tab);
            return tab;
        }

        void BuildTabElement(EditorTab tab)
        {
            var border = new Border
            {
                Height = 40, BorderThickness = new Thickness(0, 0, 1, 0), Cursor = Cursors.Hand,
                MinWidth = tab.IsHome ? 0 : 162, Background = Brushes.Transparent,
            };
            border.SetResourceReference(Border.BorderBrushProperty, "Border.Alt");
            var grid = new Grid();
            var accent = new Border { Height = 2, VerticalAlignment = VerticalAlignment.Top, Visibility = Visibility.Collapsed };
            accent.SetResourceReference(Border.BackgroundProperty, "Accent");
            grid.Children.Add(accent);

            var row = new StackPanel { Orientation = Orientation.Horizontal, VerticalAlignment = VerticalAlignment.Center, Margin = new Thickness(tab.IsHome ? 15 : 17, 0, tab.IsHome ? 19 : 14, 0) };
            var glyph = new UiIcon { Kind = tab.IsHome ? "home" : "square-code", Size = tab.IsHome ? 18 : 16, StrokeThickness = tab.IsHome ? 1.5 : 1.7, VerticalAlignment = VerticalAlignment.Center };
            var label = new TextBlock { Text = tab.Title, FontSize = 12.5, VerticalAlignment = VerticalAlignment.Center, Margin = new Thickness(tab.IsHome ? 8 : 8, 0, 0, 1) };
            row.Children.Add(glyph);
            row.Children.Add(label);

            var trailing = new Grid { Width = tab.IsHome ? 13 : 16, Height = 16, Margin = new Thickness(tab.IsHome ? 12 : 6, 0, 0, 0), VerticalAlignment = VerticalAlignment.Center };
            if (tab.IsHome)
            {
                var pin = new UiIcon { Kind = "pin", Size = 13, StrokeThickness = 1.7, RenderTransformOrigin = new Point(0.5, 0.5), RenderTransform = new RotateTransform(45) };
                pin.SetResourceReference(UiIcon.ForegroundProperty, "Text.Muted");
                trailing.Children.Add(pin);
                border.ToolTip = "Home (pinned)";
            }
            else
            {
                var dot = new Ellipse { Width = 7, Height = 7, HorizontalAlignment = HorizontalAlignment.Center, VerticalAlignment = VerticalAlignment.Center };
                dot.SetResourceReference(Shape.FillProperty, "Modified");
                var close = new Button { Width = 16, Height = 16, Visibility = Visibility.Collapsed, ToolTip = "Close (Ctrl+W)", Content = new UiIcon { Kind = "x", Size = 12, StrokeThickness = 2 } };
                close.SetResourceReference(StyleProperty, "GhostButton");
                close.Click += async (_, e) => { e.Handled = true; await CloseTabAsync(tab); };
                trailing.Children.Add(dot);
                trailing.Children.Add(close);
                tab.DirtyDot = dot;
                tab.CloseButton = close;
                border.MouseEnter += (_, _) => UpdateTabVisual(tab, hover: true);
                border.MouseLeave += (_, _) => UpdateTabVisual(tab);
            }
            row.Children.Add(trailing);
            grid.Children.Add(row);
            border.Child = grid;

            border.MouseLeftButtonDown += (_, e) => { if (e.OriginalSource is DependencyObject d && IsInside<Button>(d)) return; Activate(tab); };
            border.MouseUp += async (_, e) => { if (e.ChangedButton == MouseButton.Middle && !tab.IsHome) await CloseTabAsync(tab); };
            border.ContextMenu = TabMenu(tab);

            tab.Element = border; tab.Label = label; tab.Glyph = glyph; tab.Accent = accent; tab.Trailing = trailing;
            UpdateTabVisual(tab);
        }

        ContextMenu TabMenu(EditorTab tab)
        {
            var m = new ContextMenu();
            void Item(string h, Action a, bool enabled = true) { var i = new MenuItem { Header = h, IsEnabled = enabled }; i.Click += (_, _) => a(); m.Items.Add(i); }
            if (tab.IsHome) { Item("Open Home", () => Activate(tab)); return m; }
            Item("Close", () => _ = CloseTabAsync(tab));
            Item("Close Others", async () => { foreach (var t in _tabs.Where(t => !t.IsHome && t != tab).ToList()) await CloseTabAsync(t); });
            m.Items.Add(new Separator());
            Item("Save", async () => { Activate(tab); await SaveActiveAsync(); });
            Item("Save As...", async () => { Activate(tab); await SaveActiveAsync(forceDialog: true); });
            m.Items.Add(new Separator());
            Item("Run", async () => await RunScriptAsync(await GetValueAsync(tab), tab.Title));
            return m;
        }

        static bool IsInside<T>(DependencyObject d) where T : DependencyObject
        {
            while (d != null) { if (d is T) return true; d = d is Visual or System.Windows.Media.Media3D.Visual3D ? VisualTreeHelper.GetParent(d) : LogicalTreeHelper.GetParent(d); }
            return false;
        }

        void UpdateTabVisual(EditorTab tab, bool hover = false)
        {
            bool active = tab == _active;
            if (active) tab.Element.SetResourceReference(Border.BackgroundProperty, "Bg.Editor");
            else tab.Element.Background = Brushes.Transparent;
            tab.Accent.Visibility = active ? Visibility.Visible : Visibility.Collapsed;
            tab.Label.SetResourceReference(TextBlock.ForegroundProperty, active ? "Text.Primary" : "Text.Secondary");
            tab.Glyph.SetResourceReference(UiIcon.ForegroundProperty, active ? "Text.Primary" : "Text.Secondary");
            tab.Label.Text = tab.Title;
            if (tab.DirtyDot != null && tab.CloseButton != null)
            {
                bool showClose = hover || (!tab.Dirty && active);
                tab.CloseButton.Visibility = showClose ? Visibility.Visible : Visibility.Collapsed;
                tab.DirtyDot.Visibility = !showClose && tab.Dirty ? Visibility.Visible : Visibility.Collapsed;
            }
            if (active) UpdateBreadcrumb();
        }

        void Activate(EditorTab tab)
        {
            var prev = _active;
            _active = tab;
            if (!tab.IsHome) _lastEditor = tab;
            if (prev != null) UpdateTabVisual(prev);
            UpdateTabVisual(tab);
            ShowWorkbench();

            HomePage.Visibility = tab.IsHome ? Visibility.Visible : Visibility.Collapsed;
            EditorView.Visibility = tab.IsHome ? Visibility.Collapsed : Visibility.Visible;
            Breadcrumb.Visibility = tab.IsHome ? Visibility.Collapsed : Visibility.Visible;
            if (!tab.IsHome) Post(new { type = "activate", id = tab.Id });
            tab.Element.BringIntoView();
            UpdateBreadcrumb();
            _contentChanged = true;
        }

        void UpdateBreadcrumb()
        {
            if (_active == null) return;
            BreadcrumbText.Text = _active.Title;
            StatusFile.Text = _active.Title;
        }

        EditorTab NewUntitled(string content = "")
        {
            var used = _tabs.Select(t => t.Title).ToHashSet();
            while (used.Contains($"Untitled {_nextUntitled}")) _nextUntitled++;
            return AddTab($"Untitled {_nextUntitled++}", null, content, dirty: content.Length > 0);
        }

        void NewTab_Click(object sender, RoutedEventArgs e) => NewUntitled();

        void OpenFile(string path)
        {
            var existing = _tabs.FirstOrDefault(t => t.Path != null && string.Equals(t.Path, path, StringComparison.OrdinalIgnoreCase));
            if (existing != null) { Activate(existing); return; }
            AddTab(System.IO.Path.GetFileName(path), path, SafeRead(path), false);
            S.Recent.RemoveAll(p => string.Equals(p, path, StringComparison.OrdinalIgnoreCase));
            S.Recent.Insert(0, path);
            if (S.Recent.Count > 12) S.Recent.RemoveRange(12, S.Recent.Count - 12);
            S.Save();
        }

        void OpenFileDialogAndOpen()
        {
            var dlg = new OpenFileDialog { Filter = "Scripts (*.lua;*.luau;*.txt)|*.lua;*.luau;*.txt|All files (*.*)|*.*", InitialDirectory = AppPaths.Scripts };
            if (dlg.ShowDialog(this) == true) OpenFile(dlg.FileName);
        }

        static string SafeRead(string path)
        {
            try { return File.ReadAllText(path); } catch { return ""; }
        }

        async Task CloseTabAsync(EditorTab tab)
        {
            if (tab.IsHome) return;
            if (tab.Dirty)
            {
                var r = MessageBox.Show(this, $"Do you want to save the changes you made to {tab.Title}?", "Volt",
                    MessageBoxButton.YesNoCancel, MessageBoxImage.Warning);
                if (r == MessageBoxResult.Cancel) return;
                if (r == MessageBoxResult.Yes)
                {
                    Activate(tab);
                    if (!await SaveActiveAsync()) return;
                }
            }
            int idx = _tabs.IndexOf(tab);
            _tabs.Remove(tab);
            TabStrip.Children.Remove(tab.Element);
            Post(new { type = "close", id = tab.Id });
            if (_lastEditor == tab) _lastEditor = null;
            if (_active == tab)
            {
                _active = null;
                Activate(_tabs.Count > 1 ? _tabs[Math.Clamp(idx, 1, _tabs.Count - 1)] : _tabs[0]);
            }
            _contentChanged = true;
        }

        async Task<bool> SaveActiveAsync(bool forceDialog = false)
        {
            var tab = _active;
            if (tab == null || tab.IsHome) return false;
            var text = await GetValueAsync(tab);
            var path = tab.Path;
            if (path == null || forceDialog)
            {
                var dlg = new SaveFileDialog
                {
                    Filter = "Lua script (*.lua)|*.lua|Luau script (*.luau)|*.luau|Text (*.txt)|*.txt|All files (*.*)|*.*",
                    InitialDirectory = AppPaths.Scripts,
                    FileName = tab.Path != null ? System.IO.Path.GetFileName(tab.Path) : tab.Title + ".lua",
                };
                if (dlg.ShowDialog(this) != true) return false;
                path = dlg.FileName;
            }
            try { await File.WriteAllTextAsync(path, text); }
            catch (Exception ex) { MessageBox.Show(this, ex.Message, "Save", MessageBoxButton.OK, MessageBoxImage.Warning); return false; }
            tab.Path = path;
            tab.Title = System.IO.Path.GetFileName(path);
            tab.Dirty = false;
            tab.Content = text;
            Post(new { type = "markSaved", id = tab.Id });
            UpdateTabVisual(tab);
            _contentChanged = true;
            return true;
        }

        void OnFileRenamed(string oldPath, string newPath)
        {
            foreach (var t in _tabs.Where(t => t.Path != null))
            {
                if (string.Equals(t.Path, oldPath, StringComparison.OrdinalIgnoreCase)) t.Path = newPath;
                else if (t.Path!.StartsWith(oldPath + System.IO.Path.DirectorySeparatorChar, StringComparison.OrdinalIgnoreCase)) t.Path = newPath + t.Path[oldPath.Length..];
                else continue;
                t.Title = System.IO.Path.GetFileName(t.Path);
                UpdateTabVisual(t);
            }
        }

        void OnFileDeleted(string path)
        {
            foreach (var t in _tabs.Where(t => t.Path != null && (string.Equals(t.Path, path, StringComparison.OrdinalIgnoreCase)
                         || t.Path.StartsWith(path + System.IO.Path.DirectorySeparatorChar, StringComparison.OrdinalIgnoreCase))))
            {
                t.Path = null;
                t.Dirty = true;
                UpdateTabVisual(t);
            }
        }

        void TabScroller_PreviewMouseWheel(object sender, MouseWheelEventArgs e)
        {
            TabScroller.ScrollToHorizontalOffset(TabScroller.HorizontalOffset - e.Delta / 2.0);
            e.Handled = true;
        }

        // ============================================================ session
        void RestoreSession()
        {
            SessionState? session = null;
            try { if (File.Exists(AppPaths.SessionFile)) session = JsonSerializer.Deserialize<SessionState>(File.ReadAllText(AppPaths.SessionFile)); }
            catch { }
            if (session != null)
            {
                _nextUntitled = Math.Max(1, session.NextUntitled);
                foreach (var t in session.Tabs)
                {
                    var content = t.Path != null && !t.Dirty && File.Exists(t.Path) ? SafeRead(t.Path) : t.Content;
                    AddTab(t.Title, t.Path, content, t.Dirty, activate: false);
                }
            }
            if (_tabs.Count == 1) NewUntitled();

            var target = S.StartupEditor switch
            {
                "Home" => _tabs[0],
                "New File" => NewUntitled(),
                _ => session != null && session.Active > 0 && session.Active < _tabs.Count ? _tabs[session.Active] : _tabs[Math.Min(1, _tabs.Count - 1)],
            };
            Activate(target);
            _contentChanged = false;
        }

        async Task SaveSessionAsync()
        {
            _contentChanged = false;
            try
            {
                Dictionary<string, string> values = new();
                if (_monacoReady)
                {
                    var raw = await EditorView.CoreWebView2.ExecuteScriptAsync("getAll()");
                    values = JsonSerializer.Deserialize<Dictionary<string, string>>(raw) ?? new();
                }
                foreach (var t in _tabs) if (values.TryGetValue(t.Id, out var v)) t.Content = v;
                WriteSession();
            }
            catch { }
        }

        void WriteSession()
        {
            var state = new SessionState
            {
                Tabs = _tabs.Where(t => !t.IsHome).Select(t => new SessionTab { Title = t.Title, Path = t.Path, Content = t.Content, Dirty = t.Dirty }).ToList(),
                Active = _active == null ? 0 : _tabs.IndexOf(_active),
                NextUntitled = _nextUntitled,
            };
            try { File.WriteAllText(AppPaths.SessionFile, JsonSerializer.Serialize(state)); } catch { }
        }

        async void MainWindow_Closing(object? sender, CancelEventArgs e)
        {
            if (_closingConfirmed) return;
            e.Cancel = true;
            await SaveSessionAsync();
            SaveLayout();
            _bridge.Stop();
            _log?.Dispose();
            _closingConfirmed = true;
            Close();
        }

        void SaveLayout()
        {
            var sideCol = Workbench.ColumnDefinitions[S.ActivityBarPosition == "Right" ? 2 : 0];
            if (!S.SidebarCollapsed && sideCol.ActualWidth > 40) S.SidebarWidth = sideCol.ActualWidth;
            if (!_panelMaximized && PanelRow.ActualHeight > 40) S.PanelHeight = PanelRow.ActualHeight;
            S.Save();
        }

        // ============================================================ run
        async void Run_Click(object sender, RoutedEventArgs e)
        {
            // Pressing Run while the Home tab is up used to hit the Home guard and do
            // nothing at all, which reads as "Run needs two presses" — the operator had
            // to click into a script first. Run the last real editor instead.
            var tab = _active is { IsHome: false } ? _active : _lastEditor;
            if (tab == null)
            {
                NewUntitled();
                return;
            }

            var targets = RunTargets();
            if (targets.Count == 0)
            {
                Say("Run failed: no engine attached");
                FlashNoInstance();
                return;
            }

            try
            {
                var script = await GetValueAsync(tab);

                // A freshly opened tab can answer with an empty document for one tick
                // while Monaco attaches the model, which is what made the first Run of
                // a session do nothing and the second work. One short retry, then say
                // so instead of sending an empty chunk.
                if (string.IsNullOrWhiteSpace(script))
                {
                    await Task.Delay(120);
                    script = await GetValueAsync(tab);
                }

                if (string.IsNullOrWhiteSpace(script))
                {
                    Say($"{tab.Title} is empty — nothing to run");
                    return;
                }

                await RunScriptAsync(script, tab.Title);
            }
            catch (Exception ex)
            {
                Say($"Run failed: {ex.Message}");
            }
        }

        // ============================================================ launch
        async void Launch_Click(object sender, RoutedEventArgs e)
        {
            if (!LaunchButton.IsEnabled) return;

            LaunchButton.IsEnabled = false;
            LaunchText.Text = "Launching";

            try
            {
                var ok = await Core.ClientLauncher.LaunchAsync();
                if (!ok)
                {
                    MessageBox.Show(this,
                        Core.ClientLauncher.LastError ?? "The client did not start.",
                        "Launch", MessageBoxButton.OK, MessageBoxImage.Warning);
                    return;
                }

                // The engine link notices the port on its own within a second; the
                // terminal and "connected" line appear from OnInstanceConnected.
                // Pin the folder we actually launched so the Home checklist stops
                // reporting a different build than the one running.
                if (Core.ClientLauncher.LastFolder is { Length: > 0 } folder)
                {
                    S.RobloxFolder = folder;
                    S.Save();
                    HomePage.Refresh();
                }

                LaunchText.Text = "Running";
                await Task.Delay(1500);
            }
            finally
            {
                LaunchButton.IsEnabled = true;
                LaunchText.Text = "Launch";
            }
        }

        // ============================================================ debug
        Core.DebuggerWindow? _debugger;

        void Debug_Click(object sender, RoutedEventArgs e)
        {
            var targets = RunTargets();
            if (targets.Count == 0) { FlashNoInstance(); return; }

            var inst = targets[0];

            if (_debugger is { IsVisible: true })
            {
                _debugger.Activate();
                return;
            }

            _debugger = new Core.DebuggerWindow(
                script => _ = _bridge.ExecuteAsync(inst, script),
                async () => { await _bridge.ExecuteAsync(inst, Core.DebugScript.Source); })
            {
                Owner = this,
            };
            _debugger.Closed += (_, _) => _debugger = null;
            _debugger.Show();
        }

        async Task RunScriptAsync(string script, string name)
        {
            var targets = RunTargets();
            if (targets.Count == 0) { Say($"Failed to send {name}: no engine attached"); FlashNoInstance(); return; }
            foreach (var inst in targets)
            {
                bool ok = await _bridge.ExecuteAsync(inst, script);
                AppendLine(inst, ok ? LogLevel.System : LogLevel.Error, ok
                    ? $"Executed {name} ({script.Length} chars)"
                    : $"Failed to send {name}: {_bridge.Error ?? "engine not reachable"}");
            }
        }

        List<Instance> RunTargets()
        {
            var live = _bridge.Instances.ToList();
            if (live.Count == 0) return live;
            if (S.RunTarget == "All Instances") return live;
            if (_activeTerminal is { Connected: true }) return new() { _activeTerminal.Instance };
            return new() { live[0] };
        }

        void FlashNoInstance()
        {
            var anim = new DoubleAnimation(1, 0.15, TimeSpan.FromMilliseconds(160)) { AutoReverse = true, RepeatBehavior = new RepeatBehavior(3) };
            StatusDot.BeginAnimation(OpacityProperty, anim);
            StatusInstance.BeginAnimation(OpacityProperty, anim);
            if (!S.StatusBar) MessageBox.Show(this, "No instance is connected.", "Run", MessageBoxButton.OK, MessageBoxImage.Information);
        }

        // ============================================================ instances / terminals
        async void OnInstanceConnected(Instance inst)
        {
            if (!S.MultiInstance)
                foreach (var other in _bridge.Instances.Where(i => i != inst).ToList()) await _bridge.CloseAsync(other);

            var session = _terminals.FirstOrDefault(t => t.Instance.Id == inst.Id);
            bool returning = session is not null;

            if (session is null)
            {
                session = new TerminalSession { Instance = inst };
                session.View = CollectionViewSource.GetDefaultView(session.Lines);
                session.View.Filter = o => o is TermLine l && Passes(l);
                BuildTerminalTab(session);
                _terminals.Add(session);
            }
            else
            {
                // Same engine, new process: keep the scrollback and revive the tab.
                session.Instance = inst;
                session.Connected = true;
            }

            if (_activeTerminal == null || !_activeTerminal.Connected || !S.KeepFocusOnDisconnected) SelectTerminal(session);
            AppendLine(inst, LogLevel.System, returning ? $"{inst.Name} reconnected" : $"{inst.Name} connected");

            await _bridge.SendConfigAsync(inst, new
            {
                decompilerMode = S.DecompilerMode, decompilerTimeout = S.DecompilerTimeout,
                saveInstanceMode = S.SaveInstanceMode, saveInstanceScripts = S.SaveInstanceScripts,
            });
            if (S.AutoExecuteOnConnect && Directory.Exists(AppPaths.AutoExec))
                foreach (var f in Directory.EnumerateFiles(AppPaths.AutoExec, "*", SearchOption.AllDirectories).OrderBy(f => f, StringComparer.OrdinalIgnoreCase))
                    if (await _bridge.ExecuteAsync(inst, SafeRead(f)))
                        AppendLine(inst, LogLevel.System, $"Auto-executed {System.IO.Path.GetFileName(f)}");
            UpdateInstanceStatus();
        }

        void OnInstanceDisconnected(Instance inst)
        {
            var session = _terminals.FirstOrDefault(t => t.Instance == inst);
            if (session != null)
            {
                session.Connected = false;
                AppendLine(inst, LogLevel.System, $"{inst.Name} disconnected");
                if (S.AutoCloseDisconnected) RemoveTerminal(session);
                else
                {
                    var dead = _terminals.Where(t => !t.Connected).ToList();
                    while (dead.Count > 20) { RemoveTerminal(dead[0]); dead.RemoveAt(0); }
                    if (_activeTerminal == session && !S.KeepFocusOnDisconnected)
                    {
                        var live = _terminals.FirstOrDefault(t => t.Connected);
                        if (live != null) SelectTerminal(live);
                    }
                }
            }
            UpdateInstanceStatus();
        }

        void BuildTerminalTab(TerminalSession s)
        {
            var label = new TextBlock { Text = s.Instance.Name, Margin = new Thickness(0, 0, 0, 1), VerticalAlignment = VerticalAlignment.Center };
            var close = new Button { Width = 16, Height = 16, Margin = new Thickness(6, 0, 0, 0), Content = new UiIcon { Kind = "x", Size = 11, StrokeThickness = 2 }, ToolTip = "Close terminal" };
            close.SetResourceReference(StyleProperty, "GhostButton");
            close.Click += async (_, _) => { if (s.Connected) await _bridge.CloseAsync(s.Instance); RemoveTerminal(s); };
            var sp = new StackPanel { Orientation = Orientation.Horizontal };
            sp.Children.Add(label); sp.Children.Add(close);
            var tab = new Border { Child = sp, Height = 22, Padding = new Thickness(8, 0, 4, 0), Margin = new Thickness(0, 0, 4, 0), CornerRadius = new CornerRadius(5), BorderThickness = new Thickness(1), Cursor = Cursors.Hand };
            tab.MouseLeftButtonUp += (_, _) => SelectTerminal(s);
            s.Tab = tab;
            TerminalTabs.Children.Add(tab);
        }

        void SelectTerminal(TerminalSession? s)
        {
            _activeTerminal = s;
            foreach (var t in _terminals.Append(s).Where(t => t != null).Distinct())
            {
                bool on = t == s;
                t!.Tab.SetResourceReference(Border.BorderBrushProperty, on ? "Border.Nav" : "Border.Alt");
                if (on) t.Tab.SetResourceReference(Border.BackgroundProperty, "Bg.Editor"); else t.Tab.Background = Brushes.Transparent;
                ((TextBlock)((StackPanel)t.Tab.Child).Children[0]).SetResourceReference(TextBlock.ForegroundProperty, on ? "Text.Primary" : "Text.Secondary");
            }
            TerminalOutput.Visibility = s == null ? Visibility.Collapsed : Visibility.Visible;
            TerminalEmpty.Visibility = s == null ? Visibility.Visible : Visibility.Collapsed;
            DisconnectButton.IsEnabled = s is { Connected: true };
            RebuildTerminal();
            RenderInstanceList();
        }

        // ------------------------------------------------------------ terminal rendering

        bool Passes(TermLine l) =>
            _levels.Contains(l.Level) &&
            (_terminalFilter.Length == 0 || l.Text.Contains(_terminalFilter, StringComparison.OrdinalIgnoreCase));

        void RebuildTerminal()
        {
            var s = _activeTerminal;
            if (s == null) { TerminalOutput.Reset(Array.Empty<(string, Brush)>(), _terminalFilter); return; }
            var rows = s.View.Cast<TermLine>().Select(l => (l.Display, l.Brush)).ToList();
            TerminalOutput.Reset(rows, _terminalFilter);
        }

        void RemoveTerminal(TerminalSession s)
        {
            _terminals.Remove(s);
            TerminalTabs.Children.Remove(s.Tab);
            if (_activeTerminal == s) SelectTerminal(_terminals.LastOrDefault(t => t.Connected) ?? _terminals.LastOrDefault());
            UpdateInstanceStatus();
        }

        void AppendLine(Instance inst, LogLevel level, string text)
        {
            // Match on identity, not on object reference: a reconnect hands the window
            // a fresh Instance for the same engine, and a reference match silently
            // dropped every message produced against the old handle.
            var s = _terminals.FirstOrDefault(t => t.Instance.Id == inst.Id);
            if (s == null) return;
            var line = new TermLine { Level = level, Text = text };
            s.Lines.Add(line);
            if (s.Lines.Count > 5000) s.Lines.RemoveAt(0);
            WriteLog(inst, line);
            if (s == _activeTerminal && Passes(line)) TerminalOutput.Append(line.Display, line.Brush);
        }

        void ScrollTerminalToEnd() => TerminalOutput.ScrollToEnd();

        /// <summary>Write to the terminal the operator is looking at, whatever instance a
        /// command was aimed at. Used for failures that happen before an instance is
        /// resolved, which otherwise failed silently.</summary>
        void Say(string text, LogLevel level = LogLevel.Error)
        {
            var s = _activeTerminal;
            if (s == null) return;
            AppendLine(s.Instance, level, text);
        }

        void WriteLog(Instance inst, TermLine line)
        {
            try
            {
                if (_log == null)
                {
                    _logPath = System.IO.Path.Combine(AppPaths.Logs, $"session-{DateTime.Now:yyyyMMdd-HHmmss}.log");
                    _log = new StreamWriter(_logPath, append: true) { AutoFlush = true };
                }
                _log.WriteLine($"{line.Time:O}\t{inst.Name}\t{line.Level}\t{line.Text.Replace("\n", "\\n")}");
                long budget = (long)S.TerminalLogStorage * 1024 * 1024;
                if (_log.BaseStream.Length > budget)
                {
                    // drop the oldest half, keeping whole lines
                    _log.Dispose(); _log = null;
                    var lines = File.ReadAllLines(_logPath!);
                    File.WriteAllLines(_logPath!, lines.Skip(lines.Length / 2));
                }
            }
            catch { }
        }

        void RefreshTerminalBrushes()
        {
            foreach (var t in _terminals) t.View.Refresh();
            RebuildTerminal();
        }

        void UpdateInstanceStatus()
        {
            var live = _bridge.Instances.Count;
            bool attached = live > 0;
            AttachText.Text = attached ? "Attached" : "Detached";
            AttachDot.SetResourceReference(Shape.FillProperty, attached ? "Success" : "Danger");
            AttachBadge.ToolTip = attached
                ? "Engine linked: 127.0.0.1:6969"
                : "No engine — press Launch";

            if (_bridge.Error != null)
            {
                StatusInstance.Text = "Engine unavailable";
                StatusDot.SetResourceReference(Shape.FillProperty, "Danger");
                StatusInstance.ToolTip = _bridge.Error;
            }
            else
            {
                StatusInstance.Text = live == 0 ? "No instance" : live == 1 ? _bridge.Instances.First().Name : $"{live} instances";
                StatusDot.SetResourceReference(Shape.FillProperty, live == 0 ? "Danger" : "Success");
                StatusInstance.ToolTip = "Engine on 127.0.0.1:6969";
            }
            DisconnectButton.IsEnabled = _activeTerminal is { Connected: true };
            HomePage.SetInstance(live == 0 ? null : _bridge.Instances.First().Name);
            RenderInstanceList();
        }

        void RenderInstanceList()
        {
            InstanceList.Items.Clear();
            var live = _terminals.Where(t => t.Connected).ToList();
            NoInstancesBox.Visibility = live.Count == 0 ? Visibility.Visible : Visibility.Collapsed;
            foreach (var t in live)
            {
                var dot = new Ellipse { Width = 7, Height = 7, VerticalAlignment = VerticalAlignment.Center };
                dot.SetResourceReference(Shape.FillProperty, "Success");
                var name = new TextBlock { Text = t.Instance.Name, Margin = new Thickness(8, 0, 0, 1), VerticalAlignment = VerticalAlignment.Center, FontSize = 12.5 };
                var sp = new StackPanel { Orientation = Orientation.Horizontal, Margin = new Thickness(8, 0, 0, 0) };
                sp.Children.Add(dot); sp.Children.Add(name);
                var b = new Button { Content = sp, Height = 28, HorizontalContentAlignment = HorizontalAlignment.Left };
                b.SetResourceReference(StyleProperty, "GhostButton");
                if (t == _activeTerminal) b.SetResourceReference(BackgroundProperty, "Bg.Selected");
                var session = t;
                b.Click += (_, _) => SelectTerminal(session);
                InstanceList.Items.Add(b);
            }
        }

        void TerminalSearch_TextChanged(object sender, TextChangedEventArgs e)
        {
            _terminalFilter = TerminalSearch.Text.Trim();
            RefreshTerminalBrushes();
        }

        void TerminalFilter_Click(object sender, RoutedEventArgs e)
        {
            var m = new ContextMenu { PlacementTarget = FilterButton, Placement = System.Windows.Controls.Primitives.PlacementMode.Bottom };
            foreach (var (lvl, name) in new[] { (LogLevel.Info, "Output"), (LogLevel.Warning, "Warnings"), (LogLevel.Error, "Errors"), (LogLevel.System, "System") })
            {
                var i = new MenuItem { Header = name, IsCheckable = true, IsChecked = _levels.Contains(lvl), StaysOpenOnClick = true };
                i.Click += (_, _) => { if (i.IsChecked) _levels.Add(lvl); else _levels.Remove(lvl); RefreshTerminalBrushes(); };
                m.Items.Add(i);
            }
            m.IsOpen = true;
        }

        void TerminalPopOut_Click(object sender, RoutedEventArgs e)
        {
            var session = _activeTerminal;
            if (session == null) return;

            var console = new volt.Core.ConsoleView
            {
                FontFamily = TerminalFont,
                FontSize = TerminalFontSize,
                Padding = new Thickness(9, 6, 9, 6),
                SelectionOpacity = 0.45,
                Background = Brushes.Transparent,
                BorderThickness = new Thickness(0),
            };
            console.SetResourceReference(RichTextBox.SelectionBrushProperty, "Bg.Selected");
            console.Reset(session.View.Cast<TermLine>().Select(l => (l.Display, l.Brush)).ToList(), _terminalFilter);

            // Same session, live: the pop-out keeps streaming while it is open, and
            // stops the moment it closes so a dead window does not hold the session.
            void Stream(object? _, NotifyCollectionChangedEventArgs a)
            {
                if (a.Action != NotifyCollectionChangedAction.Add) return;
                foreach (var item in a.NewItems?.Cast<TermLine>() ?? Enumerable.Empty<TermLine>())
                    if (Passes(item)) console.Append(item.Display, item.Brush);
            }
            session.Lines.CollectionChanged += Stream;

            var w = new Window
            {
                Title = $"Terminal — {session.Instance.Name}", Width = 760, Height = 420, Owner = this, Content = console, DataContext = this,
                WindowStartupLocation = WindowStartupLocation.CenterOwner, FontFamily = FontFamily,
            };
            w.Closed += (_, _) => session.Lines.CollectionChanged -= Stream;
            w.SetResourceReference(BackgroundProperty, "Bg.Base");
            w.SourceInitialized += (_, _) =>
            {
                int dark = ThemeManager.Current.IsDark ? 1 : 0;
                DwmSetWindowAttribute(new WindowInteropHelper(w).Handle, 20, ref dark, sizeof(int));
            };
            w.Show();
        }

        void TerminalClear_Click(object sender, RoutedEventArgs e) => ClearActiveTerminal();

        void TerminalClearRequested(object sender, EventArgs e) => ClearActiveTerminal();

        void ClearActiveTerminal()
        {
            _activeTerminal?.Lines.Clear();
            TerminalOutput.ClearLines();
        }

        void TerminalCopyAll_Click(object sender, RoutedEventArgs e)
        {
            if (!TerminalOutput.HasText) return;
            TerminalOutput.CopyAll();

            // No confirmation line: a console that narrates its own copy button puts a
            // line about copying into the very buffer being copied. The press is
            // acknowledged on the button instead.
            var flash = new DoubleAnimation(0.35, 1.0, TimeSpan.FromMilliseconds(280));
            CopyAllButton.BeginAnimation(OpacityProperty, flash);
        }

        async void TerminalDisconnect_Click(object sender, RoutedEventArgs e)
        {
            if (_activeTerminal is { Connected: true } t) await _bridge.CloseAsync(t.Instance);
        }

        bool _panelMaximized;

        // chevron-up maximizes the terminal panel, chevron-down restores it
        void TogglePanel_Click(object sender, RoutedEventArgs e)
        {
            _panelMaximized = !_panelMaximized;
            if (_panelMaximized)
            {
                S.PanelHeight = PanelRow.ActualHeight;
                PanelRow.Height = new GridLength(Math.Max(S.PanelHeight, MainArea.ActualHeight - 40 - 5 - 120));
            }
            else PanelRow.Height = new GridLength(Math.Max(80, S.PanelHeight));
            PanelChevron.Kind = _panelMaximized ? "chevron-down" : "chevron-up";
        }

        void ApplyPanelState()
        {
            PanelRow.Height = new GridLength(Math.Max(80, S.PanelHeight));
            PanelChevron.Kind = "chevron-up";
        }

        void PanelSplitter_DragCompleted(object sender, System.Windows.Controls.Primitives.DragCompletedEventArgs e)
        {
            _panelMaximized = false;
            PanelChevron.Kind = "chevron-up";
            S.PanelHeight = PanelRow.ActualHeight;
            S.Save();
        }

        // ============================================================ sidebar
        void CollapseSidebar_Click(object sender, RoutedEventArgs e) => ToggleSidebar();

        void ToggleSidebar()
        {
            if (!S.SidebarCollapsed) SaveLayout();
            S.SidebarCollapsed = !S.SidebarCollapsed;
            ApplySidebarLayout();
            S.Save();
        }

        void ApplySidebarLayout()
        {
            bool right = S.ActivityBarPosition == "Right";
            int sideIdx = right ? 2 : 0, mainIdx = right ? 0 : 2;
            Grid.SetColumn(Sidebar, sideIdx);
            Grid.SetColumn(MainArea, mainIdx);
            var side = Workbench.ColumnDefinitions[sideIdx];
            var main = Workbench.ColumnDefinitions[mainIdx];
            main.Width = new GridLength(1, GridUnitType.Star); main.MinWidth = 360; main.MaxWidth = double.PositiveInfinity;
            side.MinWidth = 0; side.MaxWidth = 520;
            if (S.SidebarCollapsed)
            {
                side.Width = new GridLength(0);
                SplitCol.Width = new GridLength(0);
                Sidebar.Visibility = Visibility.Collapsed;
                SideSplitter.Visibility = Visibility.Collapsed;
                ExpandSidebarButton.Visibility = Visibility.Visible;
            }
            else
            {
                side.Width = new GridLength(Math.Clamp(S.SidebarWidth, 180, 520));
                SplitCol.Width = new GridLength(6);
                Sidebar.Visibility = Visibility.Visible;
                SideSplitter.Visibility = Visibility.Visible;
                ExpandSidebarButton.Visibility = Visibility.Collapsed;
            }
            ((UiIcon)((Button)ExpandSidebarButton).Content).Kind = right ? "chevron-left" : "chevron-right";
        }

        void SideSplitter_DragCompleted(object sender, System.Windows.Controls.Primitives.DragCompletedEventArgs e) => SaveLayout();

        void Refresh_Click(object sender, RoutedEventArgs e)
        {
            ScriptsSection.Render();
            AutoExecSection.Render();
        }

        void Folders_Click(object sender, RoutedEventArgs e)
        {
            var m = new ContextMenu { PlacementTarget = FoldersButton, Placement = System.Windows.Controls.Primitives.PlacementMode.Bottom };
            foreach (var view in new[] { "Folders", "List" })
            {
                var i = new MenuItem { Header = view, IsCheckable = true, IsChecked = S.ExplorerView == view };
                i.Click += (_, _) =>
                {
                    S.ExplorerView = view; S.Save();
                    FoldersText.Text = view;
                    ScriptsSection.FlatView = AutoExecSection.FlatView = view == "List";
                    Refresh_Click(this, new RoutedEventArgs());
                };
                m.Items.Add(i);
            }
            m.Items.Add(new Separator());
            var o1 = new MenuItem { Header = "Open Scripts Folder" };
            o1.Click += (_, _) => Process.Start("explorer.exe", AppPaths.Scripts);
            var o2 = new MenuItem { Header = "Open Auto Execution Folder" };
            o2.Click += (_, _) => Process.Start("explorer.exe", AppPaths.AutoExec);
            m.Items.Add(o1); m.Items.Add(o2);
            m.IsOpen = true;
        }

        void ExplorerSearch_TextChanged(object sender, TextChangedEventArgs e)
        {
            ScriptsSection.Filter = AutoExecSection.Filter = ExplorerSearch.Text.Trim();
            Refresh_Click(this, new RoutedEventArgs());
        }

        void StatusSpaces_Click(object sender, MouseButtonEventArgs e)
        {
            var m = new ContextMenu { PlacementTarget = StatusSpaces, Placement = System.Windows.Controls.Primitives.PlacementMode.Top };
            foreach (var n in new[] { 2, 4, 8 })
            {
                var i = new MenuItem { Header = $"Spaces: {n}", IsCheckable = true, IsChecked = S.TabSize == n };
                i.Click += (_, _) => { S.TabSize = n; S.Save(); ApplySetting(nameof(S.TabSize)); };
                m.Items.Add(i);
            }
            m.IsOpen = true;
        }

        // ============================================================ keyboard
        void MainWindow_PreviewKeyDown(object sender, KeyEventArgs e)
        {
            if (Keyboard.Modifiers != ModifierKeys.Control) return;
            switch (e.Key)
            {
                case Key.N: NewUntitled(); e.Handled = true; break;
                case Key.S: _ = SaveActiveAsync(); e.Handled = true; break;
                case Key.W: if (_active is { IsHome: false }) _ = CloseTabAsync(_active); e.Handled = true; break;
                case Key.B: ToggleSidebar(); e.Handled = true; break;
            }
        }

        // ============================================================ settings
        double Zoom => Math.Pow(1.2, S.ZoomLevel);

        void ApplyAllSettings()
        {
            ApplySidebarLayout();
            ApplyPanelState();
            ApplySetting("*");
        }

        void ApplySetting(string name)
        {
            bool all = name == "*";
            if (all || name is nameof(AppSettings.FontSize) or nameof(AppSettings.FontFamily) or nameof(AppSettings.TabSize) or nameof(AppSettings.InsertSpaces)
                    or nameof(AppSettings.WordWrap) or nameof(AppSettings.RenderWhitespace) or nameof(AppSettings.MinimapEnabled)
                    or nameof(AppSettings.MinimapSide) or nameof(AppSettings.CursorStyle) or nameof(AppSettings.CursorBlinking))
            {
                SendOptions();
                StatusSpaces.Text = S.InsertSpaces ? $"Spaces: {S.TabSize}" : $"Tab Size: {S.TabSize}";
            }
            if (all && ThemeManager.Current.Name != S.Theme)
            {
                var t = ThemeManager.Themes.FirstOrDefault(x => x.Name == S.Theme) ?? ThemeManager.Themes[0];
                ThemeManager.Apply(t);
            }
            if (all || name == nameof(AppSettings.ZoomLevel))
            {
                Root.LayoutTransform = S.ZoomLevel == 0 ? Transform.Identity : new ScaleTransform(Zoom, Zoom);
                var chrome = WindowChrome.GetWindowChrome(this);
                if (chrome != null) chrome.CaptionHeight = 31 * Zoom;
                if (EditorView.CoreWebView2 != null) EditorView.ZoomFactor = Zoom;
            }
            if (all || name == nameof(AppSettings.PrivacyMode)) AccountPage.Refresh();
            if (all || name == nameof(AppSettings.StatusBar)) StatusBar.Visibility = S.StatusBar ? Visibility.Visible : Visibility.Collapsed;
            if (all || name == nameof(AppSettings.ActivityBarPosition)) ApplySidebarLayout();
            if (all || name == nameof(AppSettings.AlwaysOnTop)) Topmost = S.AlwaysOnTop;
            if (all || name is nameof(AppSettings.TerminalFontFamily) or nameof(AppSettings.TerminalFontSize))
            {
                PropertyChanged?.Invoke(this, new PropertyChangedEventArgs(nameof(TerminalFont)));
                PropertyChanged?.Invoke(this, new PropertyChangedEventArgs(nameof(TerminalFontSize)));
            }
            if (name == nameof(AppSettings.BridgePort) || (name == "*" && _bridge.Port != S.BridgePort))
            {
                _bridge.Start(S.BridgePort);
                UpdateInstanceStatus();
            }
        }
    }
}
