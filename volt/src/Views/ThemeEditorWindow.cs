using System.Windows;
using System.Windows.Controls;
using System.Windows.Input;
using System.Windows.Media;
using System.Windows.Shell;
using volt.Core;

namespace volt.Views
{
    /// <summary>Colour editor for a custom theme: logo, app and Monaco colours, applied live.</summary>
    public sealed class ThemeEditorWindow : Window
    {
        readonly ThemeDefinition _theme;

        public ThemeEditorWindow(ThemeDefinition theme)
        {
            _theme = theme;
            Title = "Theme Editor";
            Width = 620; Height = 720; MinWidth = 480; MinHeight = 360;
            WindowStyle = WindowStyle.None;
            ResizeMode = ResizeMode.CanResize;
            WindowStartupLocation = WindowStartupLocation.CenterOwner;
            UseLayoutRounding = true;
            TextOptions.SetTextFormattingMode(this, TextFormattingMode.Display);
            FontFamily = new FontFamily("Segoe UI");
            FontSize = 12;
            SetResourceReference(BackgroundProperty, "Bg.Deep");
            SetResourceReference(ForegroundProperty, "Text.Primary");
            WindowChrome.SetWindowChrome(this, new WindowChrome { CaptionHeight = 38, ResizeBorderThickness = new Thickness(6), GlassFrameThickness = new Thickness(0, 0, 0, 1), UseAeroCaptionButtons = false });

            var root = new Grid();
            root.RowDefinitions.Add(new RowDefinition { Height = new GridLength(38) });
            root.RowDefinitions.Add(new RowDefinition { Height = new GridLength(1) });
            root.RowDefinitions.Add(new RowDefinition());

            var head = new Grid();
            head.SetResourceReference(Panel.BackgroundProperty, "Bg.Title");
            var title = new TextBlock { Text = $"Theme Editor — {theme.Name}", Margin = new Thickness(14, 0, 0, 1), VerticalAlignment = VerticalAlignment.Center, FontWeight = FontWeights.SemiBold, FontSize = 13 };
            head.Children.Add(title);
            var close = new Button { Content = "", HorizontalAlignment = HorizontalAlignment.Right };
            close.SetResourceReference(StyleProperty, "CloseCaptionButton");
            close.Click += (_, _) => Close();
            head.Children.Add(close);
            root.Children.Add(head);
            var line = new Border();
            line.SetResourceReference(Border.BackgroundProperty, "Border.Alt");
            Grid.SetRow(line, 1);
            root.Children.Add(line);

            var list = new StackPanel { Margin = new Thickness(14, 10, 16, 14) };
            Section(list, "Logo", theme.Colors, k => k.StartsWith("Logo."));
            Section(list, "App", theme.Colors, k => !k.StartsWith("Logo."));
            Section(list, "Editor", theme.Editor, k => !k.StartsWith("token."));
            Section(list, "Syntax", theme.Editor, k => k.StartsWith("token."));
            var scroll = new ScrollViewer { Content = list, VerticalScrollBarVisibility = ScrollBarVisibility.Auto };
            scroll.SetResourceReference(StyleProperty, "OverlayScroll");
            Grid.SetRow(scroll, 2);
            root.Children.Add(scroll);
            Content = root;
        }

        void Section(Panel host, string name, Dictionary<string, string> colors, Func<string, bool> filter)
        {
            var h = new TextBlock { Text = name, FontWeight = FontWeights.SemiBold, FontSize = 13, Margin = new Thickness(2, 12, 0, 6) };
            h.SetResourceReference(TextBlock.ForegroundProperty, "Text.Primary");
            host.Children.Add(h);
            var card = new Border();
            card.SetResourceReference(StyleProperty, "Card");
            var sp = new StackPanel { Margin = new Thickness(0, 4, 0, 4) };
            foreach (var key in colors.Keys.Where(filter).OrderBy(k => k).ToList())
                sp.Children.Add(ColorRow(colors, key));
            card.Child = sp;
            host.Children.Add(card);
        }

        FrameworkElement ColorRow(Dictionary<string, string> colors, string key)
        {
            var g = new Grid { Height = 34, Margin = new Thickness(12, 0, 10, 0) };
            g.ColumnDefinitions.Add(new ColumnDefinition());
            g.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(110) });
            g.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(30) });
            var label = new TextBlock { Text = key, VerticalAlignment = VerticalAlignment.Center };
            label.SetResourceReference(TextBlock.ForegroundProperty, "Text.Secondary");
            g.Children.Add(label);

            var swatch = new Border { Width = 20, Height = 20, CornerRadius = new CornerRadius(4), BorderThickness = new Thickness(1), HorizontalAlignment = HorizontalAlignment.Right };
            swatch.SetResourceReference(Border.BorderBrushProperty, "Border.Strong");
            swatch.Background = new SolidColorBrush(ThemeManager.ParseColor(colors[key]));
            Grid.SetColumn(swatch, 2);

            var box = new TextBox { Text = colors[key], FontFamily = new FontFamily("Cascadia Code, Consolas"), Margin = new Thickness(8, 0, 8, 0) };
            box.SetResourceReference(StyleProperty, "BareTextBox");
            var field = new Border { Height = 26, Child = box };
            field.SetResourceReference(StyleProperty, "FieldBorder");
            Grid.SetColumn(field, 1);
            box.TextChanged += (_, _) =>
            {
                var t = box.Text.Trim();
                if (!System.Text.RegularExpressions.Regex.IsMatch(t, "^#([0-9a-fA-F]{6}|[0-9a-fA-F]{8})$")) return;
                colors[key] = t.ToUpperInvariant();
                swatch.Background = new SolidColorBrush(ThemeManager.ParseColor(t));
                ThemeManager.Apply(_theme);
                ThemeManager.Save(_theme);
            };
            g.Children.Add(field);
            g.Children.Add(swatch);
            return g;
        }

        protected override void OnKeyDown(KeyEventArgs e)
        {
            if (e.Key == Key.Escape) Close();
            base.OnKeyDown(e);
        }
    }
}
