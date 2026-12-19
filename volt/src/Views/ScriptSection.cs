using System.Diagnostics;
using System.IO;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Input;
using System.Windows.Media;
using volt.Core;

namespace volt.Views
{
    /// <summary>
    /// One collapsible explorer section ("Scripts", "Auto Execution") backed by a folder on disk.
    /// Shows the empty-state box from the reference until the folder has files.
    /// </summary>
    public sealed class ScriptSection : StackPanel
    {
        public static readonly DependencyProperty TitleProperty = DependencyProperty.Register(nameof(Title), typeof(string), typeof(ScriptSection),
            new PropertyMetadata("", (d, _) => ((ScriptSection)d)._title.Text = (string)d.GetValue(TitleProperty)));
        public static readonly DependencyProperty EmptyTextProperty = DependencyProperty.Register(nameof(EmptyText), typeof(string), typeof(ScriptSection),
            new PropertyMetadata("", (d, _) => ((ScriptSection)d)._emptyText.Text = (string)d.GetValue(EmptyTextProperty)));

        public string Title { get => (string)GetValue(TitleProperty); set => SetValue(TitleProperty, value); }
        public string EmptyText { get => (string)GetValue(EmptyTextProperty); set => SetValue(EmptyTextProperty, value); }

        public string RootPath { get; set; } = "";
        public bool FlatView { get; set; }
        public string Filter { get; set; } = "";

        public event Action<string>? OpenRequested;
        public event Action<string>? RunRequested;
        public event Action<string, string>? Renamed;
        public event Action<string>? Deleted;

        readonly TextBlock _title = new();
        readonly TextBlock _emptyText = new();
        readonly Icon _chevron;
        readonly Border _emptyBox;
        readonly StackPanel _rows = new();
        readonly HashSet<string> _expanded = new(StringComparer.OrdinalIgnoreCase);
        FileSystemWatcher? _watcher;
        bool _collapsed;
        string? _renaming;
        string? _selected;

        public ScriptSection()
        {
            // header: chevron + title ............ + [folder+]
            var header = new Grid { Height = 35, Background = Brushes.Transparent, Cursor = Cursors.Hand };
            _chevron = new Icon { Kind = "chevron-down", Size = 15, StrokeThickness = 1.4, Margin = new Thickness(14, 0, 0, 0), VerticalAlignment = VerticalAlignment.Center, HorizontalAlignment = HorizontalAlignment.Left };
            _chevron.SetResourceReference(Icon.ForegroundProperty, "Text.Muted");
            _title.Margin = new Thickness(31, 0, 0, 1);
            _title.VerticalAlignment = VerticalAlignment.Center;
            _title.FontSize = 12.5;
            _title.FontWeight = FontWeights.SemiBold;
            _title.SetResourceReference(TextBlock.ForegroundProperty, "Text.Primary");
            var actions = new StackPanel { Orientation = Orientation.Horizontal, HorizontalAlignment = HorizontalAlignment.Right, Margin = new Thickness(0, 0, 10, 0), VerticalAlignment = VerticalAlignment.Center };
            actions.Children.Add(IconButton("plus", 13, "New file", () => NewFile(RootPath)));
            actions.Children.Add(IconButton("folder-plus", 14, "New folder", () => NewFolder(RootPath)));
            header.Children.Add(_chevron);
            header.Children.Add(_title);
            header.Children.Add(actions);
            header.MouseLeftButtonUp += (_, e) =>
            {
                if (e.OriginalSource is DependencyObject d && FindButton(d) != null) return;
                _collapsed = !_collapsed;
                _chevron.Kind = _collapsed ? "chevron-right" : "chevron-down";
                Render();
            };
            Children.Add(header);

            // empty-state box: "No scripts           + File   [+] Folder"
            var box = new Grid();
            box.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });
            box.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
            _emptyText.Margin = new Thickness(7, 0, 6, 1);
            _emptyText.VerticalAlignment = VerticalAlignment.Center;
            _emptyText.TextTrimming = TextTrimming.CharacterEllipsis;
            _emptyText.FontSize = 11;
            _emptyText.SetResourceReference(TextBlock.ForegroundProperty, "Text.Disabled");
            var btns = new StackPanel { Orientation = Orientation.Horizontal, Margin = new Thickness(0, 0, 9, 0) };
            Grid.SetColumn(btns, 1);
            btns.Children.Add(LabelButton("plus", 13, "File", () => NewFile(RootPath)));
            btns.Children.Add(LabelButton("folder-plus", 13, "Folder", () => NewFolder(RootPath), new Thickness(8, 0, 0, 0)));
            box.Children.Add(_emptyText);
            box.Children.Add(btns);
            _emptyBox = new Border { Height = 32, Margin = new Thickness(9, 0, 9, 0), CornerRadius = new CornerRadius(6), BorderThickness = new Thickness(1), Child = box, SnapsToDevicePixels = true };
            _emptyBox.SetResourceReference(Border.BorderBrushProperty, "Border");
            Children.Add(_emptyBox);
            Children.Add(_rows);
        }

        static Button? FindButton(DependencyObject? d)
        {
            while (d != null && d is not ScriptSection) { if (d is Button b) return b; d = VisualTreeHelper.GetParent(d); }
            return null;
        }

        Button IconButton(string kind, double size, string tip, Action click)
        {
            var b = new Button { Width = 22, Height = 22, ToolTip = tip, Content = new Icon { Kind = kind, Size = size, StrokeThickness = 1.5 } };
            b.SetResourceReference(StyleProperty, "GhostButton");
            b.SetResourceReference(Control.ForegroundProperty, "Text.Muted");
            b.Click += (_, _) => click();
            return b;
        }

        Button LabelButton(string kind, double size, string text, Action click, Thickness margin = default)
        {
            var sp = new StackPanel { Orientation = Orientation.Horizontal };
            sp.Children.Add(new Icon { Kind = kind, Size = size, StrokeThickness = 1.6, VerticalAlignment = VerticalAlignment.Center });
            sp.Children.Add(new TextBlock { Text = text, FontSize = 12.5, FontWeight = FontWeights.SemiBold, Margin = new Thickness(4, 0, 0, 1), VerticalAlignment = VerticalAlignment.Center });
            var b = new Button { Content = sp, Height = 22, Padding = new Thickness(2, 0, 2, 0), Margin = margin };
            b.SetResourceReference(StyleProperty, "TextButton");
            b.Click += (_, _) => click();
            return b;
        }

        public void Watch()
        {
            Directory.CreateDirectory(RootPath);
            _watcher?.Dispose();
            _watcher = new FileSystemWatcher(RootPath) { IncludeSubdirectories = true, EnableRaisingEvents = true };
            // don't rebuild the rows while an inline rename box is open, or it would lose focus and commit
            void Refresh() => Dispatcher.BeginInvoke(() => { if (_renaming == null) Render(); });
            _watcher.Created += (_, _) => Refresh();
            _watcher.Deleted += (_, _) => Refresh();
            _watcher.Renamed += (_, _) => Refresh();
            Render();
        }

        public void Render()
        {
            _rows.Children.Clear();
            bool any = Directory.Exists(RootPath) && Directory.EnumerateFileSystemEntries(RootPath).Any();
            _emptyBox.Visibility = !_collapsed && !any ? Visibility.Visible : Visibility.Collapsed;
            if (_collapsed || !any) return;

            if (!string.IsNullOrWhiteSpace(Filter) || FlatView)
            {
                var files = Directory.EnumerateFiles(RootPath, "*", SearchOption.AllDirectories)
                    .Where(f => string.IsNullOrWhiteSpace(Filter) || Path.GetFileName(f).Contains(Filter, StringComparison.OrdinalIgnoreCase))
                    .OrderBy(f => Path.GetFileName(f), StringComparer.OrdinalIgnoreCase);
                foreach (var f in files) _rows.Children.Add(Row(f, false, 0));
                if (_rows.Children.Count == 0)
                    _rows.Children.Add(new TextBlock { Text = "No matches", Margin = new Thickness(14, 4, 0, 4), Foreground = (Brush)FindResource("Text.Faint") });
                return;
            }
            AddDir(RootPath, 0);
        }

        void AddDir(string dir, int depth)
        {
            IEnumerable<string> dirs, files;
            try
            {
                dirs = Directory.GetDirectories(dir).OrderBy(d => d, StringComparer.OrdinalIgnoreCase);
                files = Directory.GetFiles(dir).OrderBy(f => f, StringComparer.OrdinalIgnoreCase);
            }
            catch { return; }
            foreach (var d in dirs)
            {
                _rows.Children.Add(Row(d, true, depth));
                if (_expanded.Contains(d)) AddDir(d, depth + 1);
            }
            foreach (var f in files) _rows.Children.Add(Row(f, false, depth));
        }

        FrameworkElement Row(string path, bool isDir, int depth)
        {
            var grid = new Grid { Margin = new Thickness(10 + depth * 14, 0, 6, 0) };
            grid.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(18) });
            grid.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(20) });
            grid.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });

            if (isDir)
            {
                var chev = new Icon { Kind = _expanded.Contains(path) ? "chevron-down" : "chevron-right", Size = 14, StrokeThickness = 1.5, VerticalAlignment = VerticalAlignment.Center };
                chev.SetResourceReference(Icon.ForegroundProperty, "Text.Muted");
                grid.Children.Add(chev);
            }
            var icon = new Icon { Kind = isDir ? (_expanded.Contains(path) ? "folder-open" : "folder") : "square-code", Size = 14, StrokeThickness = 1.6, VerticalAlignment = VerticalAlignment.Center };
            icon.SetResourceReference(Icon.ForegroundProperty, "Text.Secondary");
            Grid.SetColumn(icon, 1);
            grid.Children.Add(icon);

            FrameworkElement label;
            if (_renaming == path)
            {
                var tb = new TextBox { Text = Path.GetFileName(path), FontSize = 12.5, Margin = new Thickness(0, 2, 4, 2), Padding = new Thickness(3, 0, 3, 0) };
                tb.SetResourceReference(StyleProperty, "BareTextBox");
                var bd = new Border { Child = tb, BorderThickness = new Thickness(1), CornerRadius = new CornerRadius(3) };
                bd.SetResourceReference(Border.BorderBrushProperty, "Border.Nav");
                bd.SetResourceReference(Border.BackgroundProperty, "Bg.Editor");
                bool done = false;
                void Commit(bool apply)
                {
                    if (done) return; done = true;
                    _renaming = null;
                    if (apply) RenameTo(path, tb.Text.Trim());
                    Render();
                }
                tb.KeyDown += (_, e) => { if (e.Key == Key.Enter) Commit(true); else if (e.Key == Key.Escape) Commit(false); };
                tb.LostKeyboardFocus += (_, _) => Commit(true);
                tb.Loaded += (_, _) =>
                {
                    tb.Focus();
                    var name = tb.Text;
                    int dot = isDir ? -1 : name.LastIndexOf('.');
                    tb.Select(0, dot > 0 ? dot : name.Length);
                };
                label = bd;
            }
            else
            {
                label = new TextBlock { Text = Path.GetFileName(path), FontSize = 12.5, VerticalAlignment = VerticalAlignment.Center, TextTrimming = TextTrimming.CharacterEllipsis, Margin = new Thickness(2, 0, 0, 1) };
                label.SetResourceReference(TextBlock.ForegroundProperty, "Text.Primary");
            }
            Grid.SetColumn(label, 2);
            grid.Children.Add(label);

            var row = new Border { Height = 26, Margin = new Thickness(5, 0, 5, 0), CornerRadius = new CornerRadius(5), Child = grid, Background = Brushes.Transparent, ToolTip = AppPaths.Display(path) };
            if (string.Equals(_selected, path, StringComparison.OrdinalIgnoreCase)) row.SetResourceReference(Border.BackgroundProperty, "Bg.Selected");
            row.MouseEnter += (_, _) => { if (!string.Equals(_selected, path, StringComparison.OrdinalIgnoreCase)) row.SetResourceReference(Border.BackgroundProperty, "Bg.Hover"); };
            row.MouseLeave += (_, _) => { if (!string.Equals(_selected, path, StringComparison.OrdinalIgnoreCase)) row.Background = Brushes.Transparent; };
            row.MouseLeftButtonUp += (_, e) =>
            {
                if (_renaming == path) return;
                _selected = path;
                if (isDir)
                {
                    if (!_expanded.Remove(path)) _expanded.Add(path);
                    Render();
                }
                else
                {
                    Render();
                    OpenRequested?.Invoke(path);
                }
            };
            row.ContextMenu = BuildMenu(path, isDir);
            return row;
        }

        ContextMenu BuildMenu(string path, bool isDir)
        {
            var m = new ContextMenu();
            MenuItem Item(string header, Action a) { var i = new MenuItem { Header = header }; i.Click += (_, _) => a(); m.Items.Add(i); return i; }
            if (isDir)
            {
                Item("New File", () => { _expanded.Add(path); NewFile(path); });
                Item("New Folder", () => { _expanded.Add(path); NewFolder(path); });
            }
            else
            {
                Item("Open", () => OpenRequested?.Invoke(path));
                Item("Run", () => RunRequested?.Invoke(path));
            }
            m.Items.Add(new Separator());
            Item("Rename", () => { _renaming = path; Render(); });
            Item("Delete", () => Delete(path, isDir));
            m.Items.Add(new Separator());
            Item("Reveal in File Explorer", () => Process.Start("explorer.exe", $"/select,\"{path}\""));
            return m;
        }

        public void NewFile(string dir)
        {
            Directory.CreateDirectory(dir);
            string name = "Script.lua";
            for (int i = 1; File.Exists(Path.Combine(dir, name)); i++) name = $"Script {i}.lua";
            var path = Path.Combine(dir, name);
            File.WriteAllText(path, "");
            _collapsed = false;
            _chevron.Kind = "chevron-down";
            _renaming = path;
            Render();
        }

        public void NewFolder(string dir)
        {
            string name = "New Folder";
            for (int i = 1; Directory.Exists(Path.Combine(dir, name)); i++) name = $"New Folder {i}";
            var path = Path.Combine(dir, name);
            Directory.CreateDirectory(path);
            _collapsed = false;
            _chevron.Kind = "chevron-down";
            _renaming = path;
            Render();
        }

        void RenameTo(string path, string newName)
        {
            if (string.IsNullOrWhiteSpace(newName) || newName == Path.GetFileName(path) || newName.IndexOfAny(Path.GetInvalidFileNameChars()) >= 0) return;
            var target = Path.Combine(Path.GetDirectoryName(path)!, newName);
            try
            {
                if (Directory.Exists(path)) Directory.Move(path, target); else File.Move(path, target);
                if (_expanded.Remove(path)) _expanded.Add(target);
                if (string.Equals(_selected, path, StringComparison.OrdinalIgnoreCase)) _selected = target;
                Renamed?.Invoke(path, target);
            }
            catch (Exception ex) { MessageBox.Show(Window.GetWindow(this), ex.Message, "Rename", MessageBoxButton.OK, MessageBoxImage.Warning); }
        }

        void Delete(string path, bool isDir)
        {
            var what = isDir ? "folder" : "file";
            if (MessageBox.Show(Window.GetWindow(this), $"Delete the {what} \"{Path.GetFileName(path)}\"?", "Delete",
                    MessageBoxButton.YesNo, MessageBoxImage.Question) != MessageBoxResult.Yes) return;
            try
            {
                if (isDir) Directory.Delete(path, true); else File.Delete(path);
                Deleted?.Invoke(path);
            }
            catch (Exception ex) { MessageBox.Show(Window.GetWindow(this), ex.Message, "Delete", MessageBoxButton.OK, MessageBoxImage.Warning); }
            Render();
        }
    }
}
