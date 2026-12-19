using System.Globalization;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Controls.Primitives;
using System.Windows.Input;
using System.Windows.Media;
using volt.Core;

namespace volt.Views
{
    /// <summary>Numeric field with the stacked up/down spinner from the reference (84 x 32).</summary>
    public sealed class NumberBox : Border
    {
        readonly TextBox _text;
        int _value;
        public int Min { get; init; } = int.MinValue;
        public int Max { get; init; } = int.MaxValue;
        public event Action<int>? ValueChanged;

        public int Value
        {
            get => _value;
            set
            {
                var v = Math.Clamp(value, Min, Max);
                _text.Text = v.ToString(CultureInfo.InvariantCulture);
                if (v == _value) return;
                _value = v;
                ValueChanged?.Invoke(v);
            }
        }

        public NumberBox(int value, int min, int max)
        {
            Min = min; Max = max; _value = Math.Clamp(value, min, max);
            Width = 84; Height = 32;
            CornerRadius = new CornerRadius(6);
            BorderThickness = new Thickness(1);
            SnapsToDevicePixels = true;
            HorizontalAlignment = HorizontalAlignment.Right;
            VerticalAlignment = VerticalAlignment.Center;
            SetResourceReference(BackgroundProperty, "Bg.Input");
            SetResourceReference(BorderBrushProperty, "Border.Alt");

            var g = new Grid();
            g.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });
            g.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1) });
            g.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(20) });

            _text = new TextBox
            {
                Text = _value.ToString(CultureInfo.InvariantCulture),
                TextAlignment = TextAlignment.Right,
                FontFamily = new FontFamily("Cascadia Code, Consolas"),
                FontSize = 12,
                Margin = new Thickness(6, 0, 10, 0),
            };
            _text.SetResourceReference(StyleProperty, "BareTextBox");
            _text.PreviewTextInput += (_, e) => e.Handled = !e.Text.All(c => char.IsDigit(c) || c == '-');
            _text.LostKeyboardFocus += (_, _) => Commit();
            _text.KeyDown += (_, e) =>
            {
                if (e.Key == Key.Enter) Commit();
                else if (e.Key == Key.Up) Value = _value + 1;
                else if (e.Key == Key.Down) Value = _value - 1;
            };
            _text.MouseWheel += (_, e) => { if (_text.IsKeyboardFocused) Value = _value + Math.Sign(e.Delta); };
            g.Children.Add(_text);

            var divider = new Border();
            divider.SetResourceReference(BackgroundProperty, "Border.Alt");
            Grid.SetColumn(divider, 1);
            g.Children.Add(divider);

            var spin = new Grid();
            spin.RowDefinitions.Add(new RowDefinition());
            spin.RowDefinitions.Add(new RowDefinition { Height = new GridLength(1) });
            spin.RowDefinitions.Add(new RowDefinition());
            var up = Spin("chevron-up", () => Value = _value + 1);
            var line = new Border();
            line.SetResourceReference(BackgroundProperty, "Border.Alt");
            Grid.SetRow(line, 1);
            var down = Spin("chevron-down", () => Value = _value - 1);
            Grid.SetRow(down, 2);
            spin.Children.Add(up); spin.Children.Add(line); spin.Children.Add(down);
            Grid.SetColumn(spin, 2);
            g.Children.Add(spin);
            Child = g;
        }

        void Commit()
        {
            if (int.TryParse(_text.Text, NumberStyles.Integer, CultureInfo.InvariantCulture, out var v)) Value = v;
            else _text.Text = _value.ToString(CultureInfo.InvariantCulture);
        }

        static RepeatButton Spin(string kind, Action click)
        {
            var icon = new Icon { Kind = kind, Size = 11, StrokeThickness = 2 };
            icon.SetResourceReference(Icon.ForegroundProperty, "Text.Secondary");
            var b = new RepeatButton { Content = icon, Focusable = false, Cursor = Cursors.Hand, Delay = 400, Interval = 60 };
            var t = new ControlTemplate(typeof(RepeatButton));
            var bd = new FrameworkElementFactory(typeof(Border));
            bd.SetValue(Border.BackgroundProperty, Brushes.Transparent);
            var cp = new FrameworkElementFactory(typeof(ContentPresenter));
            cp.SetValue(HorizontalAlignmentProperty, HorizontalAlignment.Center);
            cp.SetValue(VerticalAlignmentProperty, VerticalAlignment.Center);
            bd.AppendChild(cp);
            t.VisualTree = bd;
            b.Template = t;
            b.Click += (_, _) => click();
            return b;
        }
    }

    /// <summary>Two-or-more option switch (Dark | Light).</summary>
    public sealed class Segmented : Border
    {
        readonly List<Border> _parts = new();
        public event Action<string>? Selected;
        public string Value { get; private set; }

        public Segmented(string[] options, string value)
        {
            Value = value;
            Height = 28;
            CornerRadius = new CornerRadius(6);
            BorderThickness = new Thickness(1);
            Padding = new Thickness(2);
            SnapsToDevicePixels = true;
            SetResourceReference(BorderBrushProperty, "Border.Alt");
            SetResourceReference(BackgroundProperty, "Bg.Base");
            var g = new UniformGrid { Rows = 1 };
            foreach (var o in options)
            {
                var tb = new TextBlock { Text = o, HorizontalAlignment = HorizontalAlignment.Center, VerticalAlignment = VerticalAlignment.Center, FontSize = 11.5, Margin = new Thickness(0, 0, 0, 1) };
                tb.SetResourceReference(TextBlock.ForegroundProperty, "Text.Primary");
                var part = new Border { Child = tb, CornerRadius = new CornerRadius(4), Background = Brushes.Transparent, Cursor = Cursors.Hand, Tag = o };
                part.MouseLeftButtonUp += (_, _) => Select(o, true);
                _parts.Add(part);
                g.Children.Add(part);
            }
            Child = g;
            Select(value, false);
        }

        public void Select(string option, bool raise)
        {
            Value = option;
            foreach (var p in _parts)
            {
                if ((string)p.Tag == option) p.SetResourceReference(BackgroundProperty, "Bg.Selected");
                else p.Background = Brushes.Transparent;
            }
            if (raise) Selected?.Invoke(option);
        }
    }
}
