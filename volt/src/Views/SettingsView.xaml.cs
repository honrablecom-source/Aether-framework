using System.IO;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Input;
using System.Windows.Media;
using Microsoft.Win32;
using volt.Core;

namespace volt.Views
{
    public partial class SettingsView : UserControl
    {
        public event Action? BackRequested;
        /// <summary>Raised with the property name after any setting changes (already saved).</summary>
        public event Action<string>? SettingChanged;

        string _page = "Editor";
        string _filter = "";
        static AppSettings S => App.Settings;

        static readonly string[] MonoFonts = { "Cascadia Code", "Cascadia Mono", "Consolas", "Courier New", "Lucida Console", "JetBrains Mono", "Fira Code", "Source Code Pro" };

        public SettingsView()
        {
            InitializeComponent();
            ThemeManager.ThemeChanged += _ => { if (_page == "Appearance" && IsVisible) Dispatcher.BeginInvoke(Render); };
            Loaded += (_, _) => Render();
        }

        void Back_Click(object sender, RoutedEventArgs e) => BackRequested?.Invoke();

        /// <summary>Selects a page in the left navigation by its name ("Appearance", "Workbench", ...).</summary>
        public void Navigate(string page)
        {
            // logical tree: the page may still be collapsed (no visual tree yet)
            static IEnumerable<RadioButton> All(DependencyObject root)
            {
                foreach (var c in LogicalTreeHelper.GetChildren(root).OfType<DependencyObject>())
                {
                    if (c is RadioButton r) yield return r;
                    foreach (var x in All(c)) yield return x;
                }
            }
            void Go()
            {
                var target = All(this).FirstOrDefault(r => string.Equals(r.Tag as string, page, StringComparison.OrdinalIgnoreCase));
                if (target != null) target.IsChecked = true;
            }
            if (IsLoaded) Go(); else Loaded += (_, _) => Go();
        }

        void Nav_Checked(object sender, RoutedEventArgs e)
        {
            if (sender is RadioButton { Tag: string page })
            {
                _page = page;
                if (IsLoaded) Render();
            }
        }

        void SearchBox_TextChanged(object sender, TextChangedEventArgs e)
        {
            _filter = SearchBox.Text.Trim();
            Render();
        }

        void Reset_Click(object sender, RoutedEventArgs e)
        {
            if (MessageBox.Show(Window.GetWindow(this), "Reset all settings to their defaults?", "Reset Settings",
                    MessageBoxButton.YesNo, MessageBoxImage.Question) != MessageBoxResult.Yes) return;
            var fresh = new AppSettings
            {
                SidebarWidth = S.SidebarWidth, PanelHeight = S.PanelHeight,
                SidebarCollapsed = S.SidebarCollapsed, ExplorerView = S.ExplorerView, Recent = S.Recent,
            };
            foreach (var p in typeof(AppSettings).GetProperties()) p.SetValue(S, p.GetValue(fresh));
            S.Save();
            SettingChanged?.Invoke("*");
            Render();
        }

        void Changed(string name)
        {
            S.Save();
            SettingChanged?.Invoke(name);
        }

        // ---------------------------------------------------------------- pages

        public void Render()
        {
            ContentPanel.Children.Clear();
            var pages = string.IsNullOrEmpty(_filter)
                ? new[] { _page }
                : new[] { "Editor", "Appearance", "General", "Multi-Instance", "Decompiler", "Save Instance", "Workbench" };
            foreach (var p in pages)
                foreach (var card in Build(p))
                    if (card != null) ContentPanel.Children.Add(card);
            if (ContentPanel.Children.Count == 0)
                ContentPanel.Children.Add(Label("No settings match your search.", 12.5, "Text.Faint", new Thickness(4, 6, 0, 0)));
            ContentScroll.ScrollToTop();
        }

        // the reference leaves 3px more on the right while the page scrolls (room for the bar)
        void ContentScroll_ScrollChanged(object sender, ScrollChangedEventArgs e) =>
            ContentPanel.Margin = new Thickness(14, 14, ContentScroll.ScrollableHeight > 0 ? 21 : 18, 0);

        IEnumerable<FrameworkElement?> Build(string page) => page switch
        {
            "Editor" => EditorPage(),
            "Appearance" => AppearancePage(),
            "Client" => GeneralPage().Concat(MultiInstancePage()).Concat(DecompilerPage()).Concat(SaveInstancePage()),
            "General" => GeneralPage(),
            "Multi-Instance" => MultiInstancePage(),
            "Decompiler" => DecompilerPage(),
            "Save Instance" => SaveInstancePage(),
            "Workbench" => WorkbenchPage(),
            _ => Array.Empty<FrameworkElement?>(),
        };

        IEnumerable<FrameworkElement?> EditorPage()
        {
            yield return Card("Text Editor", "Configure font, size, and basic editor behavior",
                Row("Font Size", "Controls the font size in pixels", Number(S.FontSize, 6, 48, v => { S.FontSize = v; Changed(nameof(S.FontSize)); })),
                Row("Font Family", "Controls the font family", FontCombo(S.FontFamily, MonoFonts, v => { S.FontFamily = v; Changed(nameof(S.FontFamily)); }), fullWidth: true),
                Row("Tab Size", "The number of spaces a tab is equal to", Number(S.TabSize, 1, 12, v => { S.TabSize = v; Changed(nameof(S.TabSize)); })),
                Row("Insert Spaces", "Insert spaces when pressing Tab", Toggle(S.InsertSpaces, v => { S.InsertSpaces = v; Changed(nameof(S.InsertSpaces)); })),
                Row("Word Wrap", "Controls how lines should wrap", Combo(S.WordWrap, new[] { "Off", "On", "Word Wrap Column", "Bounded" }, v => { S.WordWrap = v; Changed(nameof(S.WordWrap)); })),
                Row("Render Whitespace", "Controls how whitespace characters are rendered", Combo(S.RenderWhitespace, new[] { "None", "Boundary", "Selection", "Trailing", "All" }, v => { S.RenderWhitespace = v; Changed(nameof(S.RenderWhitespace)); })));
            yield return Card("Minimap", "Controls the minimap that shows an overview of your file",
                Row("Enabled", "Controls whether the minimap is shown", Toggle(S.MinimapEnabled, v => { S.MinimapEnabled = v; Changed(nameof(S.MinimapEnabled)); })),
                Row("Side", "Controls the side where the minimap is shown", Combo(S.MinimapSide, new[] { "Right", "Left" }, v => { S.MinimapSide = v; Changed(nameof(S.MinimapSide)); })));
            yield return Card("Cursor & Selection", "Controls cursor appearance and behavior",
                Row("Cursor Style", "Controls the cursor style", Combo(S.CursorStyle, new[] { "Line", "Block", "Underline", "Line Thin", "Block Outline", "Underline Thin" }, v => { S.CursorStyle = v; Changed(nameof(S.CursorStyle)); })),
                Row("Cursor Blinking", "Controls the cursor animation style", Combo(S.CursorBlinking, new[] { "Blink", "Smooth", "Phase", "Expand", "Solid" }, v => { S.CursorBlinking = v; Changed(nameof(S.CursorBlinking)); })));
        }

        IEnumerable<FrameworkElement?> AppearancePage()
        {
            yield return ThemeCard();
            yield return Card("Window", "Configure window behavior and appearance",
                Row("Zoom Level", "Adjust the zoom level of the window. The original size is 0 and each increment above (e.g. 1) or below (e.g. -1) represents zooming 20% larger or smaller",
                    Number(S.ZoomLevel, -3, 5, v => { S.ZoomLevel = v; Changed(nameof(S.ZoomLevel)); })));
            yield return Card("Privacy", "Control how personal information is displayed",
                Row("Privacy Mode", "Blur identifying account details, including your email address, until you click to reveal them.",
                    Toggle(S.PrivacyMode, v => { S.PrivacyMode = v; Changed(nameof(S.PrivacyMode)); })));
            yield return Card("Interface", "Control visibility of interface elements",
                Row("Status Bar", "Controls the visibility of the status bar at the bottom of the workbench", Toggle(S.StatusBar, v => { S.StatusBar = v; Changed(nameof(S.StatusBar)); })),
                Row("Activity Bar Position", "Controls the position of the activity bar", Combo(S.ActivityBarPosition, new[] { "Left", "Right" }, v => { S.ActivityBarPosition = v; Changed(nameof(S.ActivityBarPosition)); })),
                Row("Always on Top", "Keep the window above other windows", Toggle(S.AlwaysOnTop, v => { S.AlwaysOnTop = v; Changed(nameof(S.AlwaysOnTop)); })));
        }

        IEnumerable<FrameworkElement?> GeneralPage()
        {
            yield return Card("General", "Configure how instances connect to the workbench",
                Row("Bridge Port", "Local port instances connect to at ws://localhost:<port>", Number(S.BridgePort, 1024, 65535, v => { S.BridgePort = v; Changed(nameof(S.BridgePort)); }, 92)),
                Row("Auto Execute On Connect", "Run every file in Auto Execution when an instance connects", Toggle(S.AutoExecuteOnConnect, v => { S.AutoExecuteOnConnect = v; Changed(nameof(S.AutoExecuteOnConnect)); })));
        }

        IEnumerable<FrameworkElement?> MultiInstancePage()
        {
            yield return Card("Multi-Instance", "Control how several connected instances are handled",
                Row("Allow Multiple Instances", "Accept more than one instance at a time. When off, a new connection replaces the old one", Toggle(S.MultiInstance, v => { S.MultiInstance = v; Changed(nameof(S.MultiInstance)); })),
                Row("Run Target", "Which instances receive the script when you press Run", Combo(S.RunTarget, new[] { "Selected Terminal", "All Instances" }, v => { S.RunTarget = v; Changed(nameof(S.RunTarget)); })));
        }

        IEnumerable<FrameworkElement?> DecompilerPage()
        {
            yield return Card("Decompiler", "Options sent to connected instances for decompiling scripts",
                Row("Mode", "Decompiler output style", Combo(S.DecompilerMode, new[] { "Default", "Fast", "Accurate" }, v => { S.DecompilerMode = v; Changed(nameof(S.DecompilerMode)); })),
                Row("Timeout", "Seconds before a decompile request is abandoned", Number(S.DecompilerTimeout, 1, 120, v => { S.DecompilerTimeout = v; Changed(nameof(S.DecompilerTimeout)); })));
        }

        IEnumerable<FrameworkElement?> SaveInstancePage()
        {
            yield return Card("Save Instance", "Options sent to connected instances when saving an instance",
                Row("Mode", "What is written to the saved file", Combo(S.SaveInstanceMode, new[] { "Full", "Scripts Only", "No Scripts" }, v => { S.SaveInstanceMode = v; Changed(nameof(S.SaveInstanceMode)); })),
                Row("Include Scripts", "Decompile scripts into the saved file", Toggle(S.SaveInstanceScripts, v => { S.SaveInstanceScripts = v; Changed(nameof(S.SaveInstanceScripts)); })));
        }

        IEnumerable<FrameworkElement?> WorkbenchPage()
        {
            yield return Card("Startup", "Configure what happens when Volt Lua Editor starts",
                Row("Startup Editor", "Controls which editor is shown at startup", Combo(S.StartupEditor, new[] { "Home", "New File", "Last Session" }, v => { S.StartupEditor = v; Changed(nameof(S.StartupEditor)); })),
                Row("Uninstall Volt Files On Close", "Automatically remove Volt files from the game when the desktop app closes, then restore them on the next app launch before normal install and update checks run.",
                    Toggle(S.UninstallFilesOnClose, v => { S.UninstallFilesOnClose = v; Changed(nameof(S.UninstallFilesOnClose)); })),
                Row("Auto-Update Volt Files", "Automatically run the same update check as Home's Check Updates action during startup. When cached Volt files are restored first, they are updated automatically too.",
                    Toggle(S.AutoUpdateFiles, v => { S.AutoUpdateFiles = v; Changed(nameof(S.AutoUpdateFiles)); })));
            yield return Card("Terminal Behavior", "Configure terminal output and behavior inside the Workbench",
                Row("Font Size", "Controls the terminal output font size in pixels", Number(S.TerminalFontSize, 8, 32, v => { S.TerminalFontSize = v; Changed(nameof(S.TerminalFontSize)); })),
                Row("Font Family", "Controls the terminal output font family",
                    FontCombo(S.TerminalFontFamily, new[] { "System Monospace" }.Concat(MonoFonts).ToArray(), v => { S.TerminalFontFamily = v; Changed(nameof(S.TerminalFontFamily)); }), fullWidth: true),
                Row("Auto-Close Disconnected Terminals", "Automatically close terminals when their instance disconnects. Otherwise, keep up to 20 disconnected terminals for reviewing logs, including the selected terminal.",
                    Toggle(S.AutoCloseDisconnected, v => { S.AutoCloseDisconnected = v; Changed(nameof(S.AutoCloseDisconnected)); })),
                Row("Keep Focus on Disconnected Terminals", "Keep the disconnected terminal selected instead of switching to a connected one. Useful for reading logs after disconnection.",
                    Toggle(S.KeepFocusOnDisconnected, v => { S.KeepFocusOnDisconnected = v; Changed(nameof(S.KeepFocusOnDisconnected)); })),
                Row("Terminal Log Storage", "Keeps complete output in a current-session disk log. When the budget is reached, the oldest complete messages rotate out; message content is never truncated.",
                    Number(S.TerminalLogStorage, 16, 8192, v => { S.TerminalLogStorage = v; Changed(nameof(S.TerminalLogStorage)); })));
        }

        // ---------------------------------------------------------------- theme card

        FrameworkElement? ThemeCard()
        {
            const string search = "theme active theme details name mode dark light open editor duplicate export import delete";
            if (!Matches("Theme " + search)) return null;
            var theme = ThemeManager.Current;

            var outer = new Border();
            outer.SetResourceReference(StyleProperty, "Card");
            outer.Margin = new Thickness(0, 0, 0, 14);
            var root = new StackPanel();
            outer.Child = root;

            // header
            var head = new Grid { Margin = new Thickness(15, 10, 14, 12) };
            var hs = new StackPanel();
            hs.Children.Add(Label("Theme", 12, "Text.Primary", default, true));
            hs.Children.Add(Label("Choose, manage, and customize the full UI + Monaco theme from one place.", 11, "Text.Secondary", new Thickness(0, 3, 0, 0)));
            hs.Children.Add(Label("Use the editor for background media, logo colors, app colors, and Monaco editor colors.", 11, "Text.Faint", new Thickness(0, 8, 0, 0)));
            head.Children.Add(hs);
            var open = IconTextButton("brush", "Open Editor", "BadgeButton", OpenThemeEditor);
            open.Height = 28; open.Width = 102; open.Padding = new Thickness(0); open.HorizontalAlignment = HorizontalAlignment.Right; open.VerticalAlignment = VerticalAlignment.Top; open.Margin = new Thickness(0, 0, 0, 0);
            ((TextBlock)((StackPanel)open.Content).Children[1]).FontSize = 11.5;
            ((TextBlock)((StackPanel)open.Content).Children[1]).FontWeight = FontWeights.SemiBold;
            head.Children.Add(open);
            root.Children.Add(head);
            root.Children.Add(Line());

            // active theme
            var active = new StackPanel { Margin = new Thickness(15, 17, 14, 9) };
            active.Children.Add(Label("Active Theme", 12.5, "Text.Primary", default, true));
            active.Children.Add(Label("Choose the active theme. Editing a packaged theme automatically creates a custom copy.", 11, "Text.Secondary", new Thickness(0, 0, 0, 7)));
            var line = new DockPanel { LastChildFill = true };
            var combo = Combo(theme.Name, ThemeManager.Themes.Select(t => t.Name).ToArray(), v =>
            {
                var t = ThemeManager.Themes.FirstOrDefault(x => x.Name == v);
                if (t == null) return;
                ThemeManager.Apply(t);
                S.Theme = t.Name; Changed(nameof(S.Theme));
            });
            combo.HorizontalAlignment = HorizontalAlignment.Left;
            combo.Width = double.NaN; combo.MaxWidth = 480; combo.MinWidth = 160;
            combo.Height = 28; combo.FontSize = 12;
            var buttons = new StackPanel { Orientation = Orientation.Horizontal, VerticalAlignment = VerticalAlignment.Top, Margin = new Thickness(12, 0, 0, 0) };
            DockPanel.SetDock(buttons, Dock.Right);
            buttons.Children.Add(SmallButton("plus", "Duplicate", "OutlineButton", () =>
            {
                var copy = ThemeManager.Duplicate(ThemeManager.Current);
                ThemeManager.Apply(copy); S.Theme = copy.Name; Changed(nameof(S.Theme));
            }));
            buttons.Children.Add(SmallButton("download", "Export", "OutlineButton", ExportTheme));
            buttons.Children.Add(SmallButton("upload", "Import", "OutlineButton", ImportTheme));
            var del = SmallButton("trash", "Delete", "DangerOutlineButton", () =>
            {
                var t = ThemeManager.Current;
                if (MessageBox.Show(Window.GetWindow(this), $"Delete the theme \"{t.Name}\"?", "Delete Theme", MessageBoxButton.YesNo, MessageBoxImage.Question) != MessageBoxResult.Yes) return;
                ThemeManager.Delete(t);
                var fallback = ThemeManager.Themes.First(x => x.IsDark == t.IsDark);
                ThemeManager.Apply(fallback); S.Theme = fallback.Name; Changed(nameof(S.Theme));
            });
            del.IsEnabled = !theme.Packaged;
            buttons.Children.Add(del);
            line.Children.Add(buttons);
            line.Children.Add(combo);
            line.SizeChanged += (_, _) => combo.Width = Math.Clamp(line.ActualWidth - buttons.ActualWidth - 12, 160, 480);
            active.Children.Add(line);
            root.Children.Add(active);
            root.Children.Add(Line());

            // details
            var details = new StackPanel { Margin = new Thickness(15, 10, 14, 15) };
            details.Children.Add(Label("Theme Details", 12.5, "Text.Primary", default, true));
            details.Children.Add(Label("Rename custom copies and choose the light/dark base.", 11, "Text.Secondary", new Thickness(0, 0, 0, 8)));
            var dg = new Grid();
            dg.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });
            dg.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(8) });
            dg.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(144) });
            var nameCol = new StackPanel();
            nameCol.Children.Add(Label("Name", 11.5, "Text.Secondary", new Thickness(0, 0, 0, 4)));
            var nameBox = new TextBox { Text = theme.Name, FontSize = 11, Margin = new Thickness(7, 0, 9, 0) };
            nameBox.SetResourceReference(StyleProperty, "BareTextBox");
            void CommitName()
            {
                var n = nameBox.Text.Trim();
                var cur = ThemeManager.Current;
                if (n.Length == 0 || n == cur.Name) { nameBox.Text = cur.Name; return; }
                if (ThemeManager.Themes.Any(t => t.Name == n)) { nameBox.Text = cur.Name; return; }
                var target = cur.Packaged ? ThemeManager.Duplicate(cur) : cur;
                ThemeManager.Rename(target, n);
                ThemeManager.Apply(target); S.Theme = target.Name; Changed(nameof(S.Theme));
            }
            nameBox.KeyDown += (_, e) => { if (e.Key == Key.Enter) CommitName(); };
            nameBox.LostKeyboardFocus += (_, _) => CommitName();
            var nameBorder = new Border { Height = 27, Child = nameBox, CornerRadius = new CornerRadius(6) };
            nameBorder.SetResourceReference(StyleProperty, "FieldBorder");
            nameBorder.SetResourceReference(Border.BackgroundProperty, "Bg.Base");
            nameCol.Children.Add(nameBorder);
            dg.Children.Add(nameCol);
            var modeCol = new StackPanel();
            Grid.SetColumn(modeCol, 2);
            modeCol.Children.Add(Label("Mode", 11.5, "Text.Secondary", new Thickness(0, 0, 0, 4)));
            var seg = new Segmented(new[] { "Dark", "Light" }, theme.IsDark ? "Dark" : "Light");
            seg.Selected += mode => SetMode(mode == "Dark");
            modeCol.Children.Add(seg);
            dg.Children.Add(modeCol);
            details.Children.Add(dg);
            root.Children.Add(details);
            return outer;
        }

        void SetMode(bool dark)
        {
            var cur = ThemeManager.Current;
            if (cur.IsDark == dark) return;
            ThemeDefinition target;
            if (cur.Packaged)
                target = ThemeManager.Themes.First(t => t.Packaged && t.IsDark == dark);
            else
            {
                if (MessageBox.Show(Window.GetWindow(this), $"Switch \"{cur.Name}\" to the {(dark ? "dark" : "light")} base? Its colors will be replaced.",
                        "Theme Mode", MessageBoxButton.YesNo, MessageBoxImage.Question) != MessageBoxResult.Yes) { Render(); return; }
                var b = dark ? ThemeManager.Dark() : ThemeManager.Light();
                cur.IsDark = dark; cur.Colors = b.Colors; cur.Editor = b.Editor;
                ThemeManager.Save(cur);
                target = cur;
            }
            ThemeManager.Apply(target);
            S.Theme = target.Name; Changed(nameof(S.Theme));
        }

        void ExportTheme()
        {
            var t = ThemeManager.Current;
            var dlg = new SaveFileDialog { Filter = "Theme (*.json)|*.json", FileName = t.Name + ".json" };
            if (dlg.ShowDialog(Window.GetWindow(this)) == true) File.WriteAllText(dlg.FileName, ThemeManager.Export(t));
        }

        void ImportTheme()
        {
            var dlg = new OpenFileDialog { Filter = "Theme (*.json)|*.json" };
            if (dlg.ShowDialog(Window.GetWindow(this)) != true) return;
            try
            {
                var t = ThemeManager.Import(File.ReadAllText(dlg.FileName));
                ThemeManager.Apply(t); S.Theme = t.Name; Changed(nameof(S.Theme));
            }
            catch (Exception ex) { MessageBox.Show(Window.GetWindow(this), ex.Message, "Import Theme", MessageBoxButton.OK, MessageBoxImage.Warning); }
        }

        void OpenThemeEditor()
        {
            var cur = ThemeManager.Current;
            if (cur.Packaged)
            {
                cur = ThemeManager.Duplicate(cur);
                ThemeManager.Apply(cur); S.Theme = cur.Name; Changed(nameof(S.Theme));
            }
            new ThemeEditorWindow(cur) { Owner = Window.GetWindow(this) }.Show();
        }

        // ---------------------------------------------------------------- builders

        bool Matches(string text) => string.IsNullOrEmpty(_filter) || text.Contains(_filter, StringComparison.OrdinalIgnoreCase);

        sealed record RowSpec(string Search, FrameworkElement Element);

        FrameworkElement? Card(string title, string desc, params RowSpec[] rows)
        {
            var visible = Matches(title + " " + desc) ? rows : rows.Where(r => Matches(r.Search)).ToArray();
            if (visible.Length == 0) return null;

            var card = new Border { Margin = new Thickness(0, 0, 0, 14) };
            card.SetResourceReference(StyleProperty, "Card");
            var sp = new StackPanel();
            var head = new StackPanel { Height = 57, Margin = new Thickness(15, 0, 14, 0) };
            var inner = new StackPanel { VerticalAlignment = VerticalAlignment.Top, Margin = new Thickness(0, 10, 0, 0) };
            inner.Children.Add(Label(title, 12, "Text.Primary", default, true));
            inner.Children.Add(Label(desc, 11, "Text.Secondary", new Thickness(0, 3, 0, 0)));
            head.Children.Add(inner);
            sp.Children.Add(head);
            sp.Children.Add(Line());
            var body = new StackPanel { Margin = new Thickness(0, 8, 0, 8) };
            for (int i = 0; i < visible.Length; i++)
            {
                if (i > 0) body.Children.Add(Line());
                body.Children.Add(visible[i].Element);
            }
            sp.Children.Add(body);
            card.Child = sp;
            return card;
        }

        RowSpec Row(string title, string desc, FrameworkElement control, bool fullWidth = false)
        {
            var text = new StackPanel { VerticalAlignment = VerticalAlignment.Center };
            text.Children.Add(Label(title, 12.5, "Text.Primary", default, true));
            text.Children.Add(Label(desc, 11, "Text.Secondary", new Thickness(0, 2, 0, 0)));
            FrameworkElement el;
            if (fullWidth)
            {
                control.Margin = new Thickness(0, 9, 0, 1);
                text.Children.Add(control);
                el = new Border { Padding = new Thickness(15, 8, 14, 8), Child = text };
            }
            else
            {
                var g = new Grid { MinHeight = 51, Margin = new Thickness(15, 0, 14, 0) };
                g.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });
                g.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
                text.Margin = new Thickness(0, 8, 24, 8);
                g.Children.Add(text);
                Grid.SetColumn(control, 1);
                control.VerticalAlignment = VerticalAlignment.Center;
                g.Children.Add(control);
                el = g;
            }
            return new RowSpec(title + " " + desc, el);
        }

        static TextBlock Label(string text, double size, string brush, Thickness margin, bool semibold = false)
        {
            var t = new TextBlock { Text = text, FontSize = size, Margin = margin, TextWrapping = TextWrapping.Wrap };
            if (semibold) t.FontWeight = FontWeights.SemiBold;
            t.SetResourceReference(TextBlock.ForegroundProperty, brush);
            return t;
        }

        static Border Line()
        {
            var b = new Border { Height = 1 };
            b.SetResourceReference(Border.BackgroundProperty, "Border");
            return b;
        }

        static FrameworkElement Number(int value, int min, int max, Action<int> set, double width = 84)
        {
            var n = new NumberBox(value, min, max) { Width = width };
            n.ValueChanged += set;
            return n;
        }

        static FrameworkElement Toggle(bool value, Action<bool> set)
        {
            var c = new CheckBox { IsChecked = value, HorizontalAlignment = HorizontalAlignment.Right };
            c.SetResourceReference(StyleProperty, "ToggleSwitch");
            c.Checked += (_, _) => set(true);
            c.Unchecked += (_, _) => set(false);
            return c;
        }

        static ComboBox Combo(string value, string[] options, Action<string> set)
        {
            var c = new ComboBox { HorizontalAlignment = HorizontalAlignment.Right };
            c.SetResourceReference(StyleProperty, "Combo");
            foreach (var o in options) c.Items.Add(o);
            c.SelectedItem = options.Contains(value) ? value : options[0];
            c.SelectionChanged += (_, _) => { if (c.SelectedItem is string s) set(s); };
            return c;
        }

        static ComboBox FontCombo(string value, string[] options, Action<string> set)
        {
            var installed = new HashSet<string>(Fonts.SystemFontFamilies.Select(f => f.Source), StringComparer.OrdinalIgnoreCase);
            var list = options.Where(o => o == "System Monospace" || installed.Contains(o) || o == value).ToArray();
            var c = Combo(value, list, set);
            c.HorizontalAlignment = HorizontalAlignment.Stretch;
            c.Padding = new Thickness(11, 0, 34, 0);
            var t = new DataTemplate();
            var f = new FrameworkElementFactory(typeof(TextBlock));
            f.SetBinding(TextBlock.TextProperty, new System.Windows.Data.Binding());
            f.SetBinding(TextBlock.FontFamilyProperty, new System.Windows.Data.Binding { Converter = FontNameConverter.Instance });
            f.SetValue(TextBlock.FontWeightProperty, FontWeights.SemiBold);
            t.VisualTree = f;
            c.ItemTemplate = t;
            return c;
        }

        static Button SmallButton(string icon, string text, string style, Action click)
        {
            var b = IconTextButton(icon, text, style, click);
            b.Width = 88; b.Height = 25; b.Margin = new Thickness(6, 0, 0, 0); b.Padding = new Thickness(0);
            ((TextBlock)((StackPanel)b.Content).Children[1]).FontSize = 11;
            return b;
        }

        static Button IconTextButton(string icon, string text, string style, Action click)
        {
            var sp = new StackPanel { Orientation = Orientation.Horizontal };
            sp.Children.Add(new Icon { Kind = icon, Size = 13, StrokeThickness = 1.7, VerticalAlignment = VerticalAlignment.Center });
            sp.Children.Add(new TextBlock { Text = text, FontSize = 12.5, Margin = new Thickness(7, 0, 0, 1), VerticalAlignment = VerticalAlignment.Center });
            var b = new Button { Content = sp };
            b.SetResourceReference(StyleProperty, style);
            b.Click += (_, _) => click();
            return b;
        }
    }

    sealed class FontNameConverter : System.Windows.Data.IValueConverter
    {
        public static readonly FontNameConverter Instance = new();
        public object Convert(object value, Type t, object p, System.Globalization.CultureInfo c) =>
            new FontFamily(value as string == "System Monospace" ? "Consolas" : (value as string ?? "Consolas"));
        public object ConvertBack(object value, Type t, object p, System.Globalization.CultureInfo c) => System.Windows.Data.Binding.DoNothing;
    }
}
