using System.Diagnostics;
using System.IO;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Media;
using System.Windows.Shapes;
using Microsoft.Win32;
using volt.Core;

namespace volt.Views
{
    /// <summary>
    /// Home tab: the "Getting started" checklist (game installation, Volt files, instance connection).
    /// </summary>
    public sealed class HomeView : Grid
    {
        enum StepState { Pending, Error, Done }

        readonly TextBlock _badge = new();
        readonly StackPanel _steps = new() { Margin = new Thickness(0, 19, 0, 0) };
        string? _playerExe;
        string? _instanceName;

        public HomeView()
        {
            SetResourceReference(BackgroundProperty, "Bg.Editor");

            var block = new StackPanel { MaxWidth = 720, Margin = new Thickness(24, 0, 24, 0), VerticalAlignment = VerticalAlignment.Center };

            // ---- header: "Getting started  [0 of 3]"  ............  [Choose Roblox Folder]
            var head = new Grid();
            var left = new StackPanel();
            var titleRow = new StackPanel { Orientation = Orientation.Horizontal };
            titleRow.Children.Add(Text("Getting started", 18, FontWeights.SemiBold, "Text.Primary"));
            _badge.FontFamily = new FontFamily("Cascadia Mono, Consolas");
            _badge.FontSize = 10;
            _badge.VerticalAlignment = VerticalAlignment.Center;
            _badge.SetResourceReference(TextBlock.ForegroundProperty, "Text.Faint");
            var badge = new Border { Child = _badge, Height = 21, Padding = new Thickness(8, 0, 8, 0), Margin = new Thickness(7, 1, 0, 0), CornerRadius = new CornerRadius(4), BorderThickness = new Thickness(1), VerticalAlignment = VerticalAlignment.Center };
            badge.SetResourceReference(Border.BackgroundProperty, "Bg.Base");
            badge.SetResourceReference(Border.BorderBrushProperty, "Border.Alt");
            titleRow.Children.Add(badge);
            left.Children.Add(titleRow);
            var sub = Text("Set up Volt and connect your first instance.", 12, FontWeights.Normal, "Text.Secondary");
            sub.Margin = new Thickness(0, 1, 0, 0);
            left.Children.Add(sub);
            head.Children.Add(left);

            var choose = IconButton("folder", "Choose Roblox Folder", "RunButton", 28, new Thickness(10, 0, 9, 0), ChooseFolder);
            choose.HorizontalAlignment = HorizontalAlignment.Right;
            choose.VerticalAlignment = VerticalAlignment.Top;
            choose.Margin = new Thickness(0, 2, 0, 0);
            head.Children.Add(choose);
            block.Children.Add(head);

            block.Children.Add(_steps);
            Children.Add(block);

            IsVisibleChanged += (_, _) => { if (IsVisible) Refresh(); };
            Refresh();
        }

        /// <summary>Called by the main window whenever instances connect or disconnect.</summary>
        public void SetInstance(string? name)
        {
            _instanceName = name;
            Render();
        }

        public void Refresh()
        {
            _playerExe = RobloxLocator.FindPlayer(App.Settings.RobloxFolder) ?? RobloxLocator.AutoDetect();
            Render();
        }

        void Render()
        {
            bool game = _playerExe != null;
            bool connected = _instanceName != null;
            int done = (game ? 1 : 0) + (connected ? 1 : 0);
            _badge.Text = $"{done} of 3";

            _steps.Children.Clear();

            // 1. Game installation
            var row = new Grid();
            row.ColumnDefinitions.Add(new ColumnDefinition());
            row.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
            row.Children.Add(PathBox(game));
            var actions = new StackPanel { Orientation = Orientation.Horizontal, Margin = new Thickness(8, 0, 0, 0), VerticalAlignment = VerticalAlignment.Center };
            Grid.SetColumn(actions, 1);
            actions.Children.Add(IconButton("folder", "Browse", "OutlineButton", 25, new Thickness(10, 0, 10, 0), ChooseFolder));
            if (!game)
            {
                var install = IconButton("download", "Install", "OutlineButton", 25, new Thickness(9, 0, 10, 0), InstallGame);
                install.Margin = new Thickness(6, 0, 0, 0);
                actions.Children.Add(install);
            }
            row.Children.Add(actions);
            _steps.Children.Add(Step(game ? StepState.Done : StepState.Error, "Game installation", null, row, height: 66, line: "Step.Line"));

            // The engine's offsets are compiled for one client build. Say which build is
            // running instead of letting a mismatched one look like a healthy install.
            var build = UpdateCheck.Current();
            if (!build.NewestIsPinned || !build.PinnedInstalled)
            {
                var warning = Text(build.Describe(), 12, FontWeights.Normal, "Danger");
                warning.Margin = new Thickness(2, 0, 0, 6);
                warning.TextWrapping = TextWrapping.Wrap;
                _steps.Children.Add(warning);
            }

            // 2. Volt files
            var filesText = Text(game ? "No Volt files package is bundled with this build." : "Install the game first.", 12, FontWeights.Normal, "Text.Secondary");
            _steps.Children.Add(Step(StepState.Pending, "Volt files", null, filesText, height: 60, line: "Step.LineDim"));

            // 3. Instance connection
            _steps.Children.Add(Step(connected ? StepState.Done : StepState.Pending, "Instance connection",
                connected ? $"Connected to {_instanceName}." : "Launch the game to establish a connection.", null, height: double.NaN, line: null));
        }

        FrameworkElement PathBox(bool found)
        {
            var g = new Grid();
            var icon = new Icon { Kind = "folder", Size = 13, StrokeThickness = 1.7, Margin = new Thickness(9, 0, 0, 0), HorizontalAlignment = HorizontalAlignment.Left, VerticalAlignment = VerticalAlignment.Center };
            icon.SetResourceReference(Icon.ForegroundProperty, "Text.Muted");
            g.Children.Add(icon);
            var text = Text(found ? AppPaths.Display(System.IO.Path.GetDirectoryName(_playerExe!)!) : "Game not found. Install it or choose an existing installation.",
                12, FontWeights.Normal, found ? "Text.Secondary" : "Danger");
            text.Margin = new Thickness(28, 0, 8, 1);
            text.VerticalAlignment = VerticalAlignment.Center;
            text.TextTrimming = TextTrimming.CharacterEllipsis;
            if (found) text.ToolTip = AppPaths.Display(_playerExe!);
            g.Children.Add(text);
            var box = new Border { Height = 28, CornerRadius = new CornerRadius(4), BorderThickness = new Thickness(1), Child = g, SnapsToDevicePixels = true };
            box.SetResourceReference(Border.BackgroundProperty, "Bg.Field");
            box.SetResourceReference(Border.BorderBrushProperty, found ? "Border.Alt" : "Danger.Border");
            return box;
        }

        FrameworkElement Step(StepState state, string title, string? subtitle, FrameworkElement? content, double height, string? line)
        {
            var g = new Grid { Height = height };
            g.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(37) });
            g.ColumnDefinitions.Add(new ColumnDefinition());

            // circle
            var circle = new Border { Width = 21, Height = 21, CornerRadius = new CornerRadius(10.5), Margin = new Thickness(4, 0, 0, 0), HorizontalAlignment = HorizontalAlignment.Left, VerticalAlignment = VerticalAlignment.Top, SnapsToDevicePixels = true };
            switch (state)
            {
                case StepState.Error:
                    circle.BorderThickness = new Thickness(1);
                    circle.SetResourceReference(Border.BorderBrushProperty, "Danger.Border");
                    circle.SetResourceReference(Border.BackgroundProperty, "Danger.Soft");
                    var warn = new Icon { Kind = "alert-triangle", Size = 11, StrokeThickness = 2.2, Opacity = 0.8, HorizontalAlignment = HorizontalAlignment.Center, VerticalAlignment = VerticalAlignment.Center, Margin = new Thickness(0, 0, 0, 1) };
                    warn.SetResourceReference(Icon.ForegroundProperty, "Danger");
                    circle.Child = warn;
                    break;
                case StepState.Done:
                    circle.BorderThickness = new Thickness(1);
                    circle.SetResourceReference(Border.BorderBrushProperty, "Success");
                    var ok = new Icon { Kind = "check", Size = 11, StrokeThickness = 2.6, HorizontalAlignment = HorizontalAlignment.Center, VerticalAlignment = VerticalAlignment.Center };
                    ok.SetResourceReference(Icon.ForegroundProperty, "Success");
                    circle.Child = ok;
                    break;
                default:
                    circle.BorderThickness = new Thickness(2);
                    circle.SetResourceReference(Border.BorderBrushProperty, "Step.Ring");
                    break;
            }
            g.Children.Add(circle);

            // dotted connector down to the next circle
            if (line != null)
            {
                var dots = new Rectangle { Width = 2, Margin = new Thickness(13, 25, 0, 1), HorizontalAlignment = HorizontalAlignment.Left };
                var drawing = new GeometryDrawing { Geometry = new RectangleGeometry(new Rect(0, 0, 2, 2)) };
                drawing.Brush = (Brush)FindResource(line);
                dots.Fill = new DrawingBrush(drawing) { TileMode = TileMode.Tile, Viewport = new Rect(0, 0, 2, 4), ViewportUnits = BrushMappingMode.Absolute, Viewbox = new Rect(0, 0, 2, 4), ViewboxUnits = BrushMappingMode.Absolute, Stretch = Stretch.None };
                g.Children.Add(dots);
            }

            // text column
            var body = new Grid();
            Grid.SetColumn(body, 1);
            var stack = new StackPanel { VerticalAlignment = VerticalAlignment.Top, Margin = new Thickness(0, -2, 0, 0) };
            stack.Children.Add(Text(title, 13, FontWeights.SemiBold, state == StepState.Pending ? "Text.Faint" : "Text.Primary"));
            if (subtitle != null)
            {
                var s = Text(subtitle, 12, FontWeights.Normal, "Text.Faint");
                s.Margin = new Thickness(0, 3, 0, 0);
                stack.Children.Add(s);
            }
            body.Children.Add(stack);
            if (content != null)
            {
                content.Margin = new Thickness(0, 22, 0, 0);
                content.VerticalAlignment = VerticalAlignment.Top;
                body.Children.Add(content);
            }
            g.Children.Add(body);
            return g;
        }

        void ChooseFolder()
        {
            var dlg = new OpenFolderDialog { Title = "Choose your Roblox folder", InitialDirectory = RobloxLocator.KnownRoots().FirstOrDefault(Directory.Exists) ?? "" };
            if (dlg.ShowDialog(Window.GetWindow(this)) != true) return;
            if (RobloxLocator.FindPlayer(dlg.FolderName) == null)
            {
                MessageBox.Show(Window.GetWindow(this), $"RobloxPlayerBeta.exe wasn't found in \"{dlg.FolderName}\" or its Versions folder.",
                    "Choose Roblox Folder", MessageBoxButton.OK, MessageBoxImage.Warning);
                return;
            }
            App.Settings.RobloxFolder = dlg.FolderName;
            App.Settings.Save();
            Refresh();
        }

        static void InstallGame()
        {
            try { Process.Start(new ProcessStartInfo("https://www.roblox.com/download") { UseShellExecute = true }); }
            catch { }
        }

        static TextBlock Text(string s, double size, FontWeight weight, string brush)
        {
            var t = new TextBlock { Text = s, FontSize = size, FontWeight = weight };
            t.SetResourceReference(TextBlock.ForegroundProperty, brush);
            return t;
        }

        static Button IconButton(string icon, string label, string style, double height, Thickness padding, Action click)
        {
            var sp = new StackPanel { Orientation = Orientation.Horizontal };
            sp.Children.Add(new Icon { Kind = icon, Size = 13, StrokeThickness = 1.7, VerticalAlignment = VerticalAlignment.Center });
            sp.Children.Add(new TextBlock { Text = label, FontSize = 12, FontWeight = FontWeights.SemiBold, Margin = new Thickness(6, 0, 0, 1), VerticalAlignment = VerticalAlignment.Center });
            var b = new Button { Content = sp, Height = height, Padding = padding };
            b.SetResourceReference(StyleProperty, style);
            b.Click += (_, _) => click();
            return b;
        }
    }
}
