using System.Globalization;
using System.Windows;
using System.Windows.Documents;
using System.Windows.Media;

namespace volt.Core
{
    /// <summary>
    /// Stroke icon drawn from a 24x24 outline path (Lucide-style), coloured by the inherited Foreground.
    /// </summary>
    public sealed class Icon : FrameworkElement
    {
        public static readonly DependencyProperty KindProperty = DependencyProperty.Register(
            nameof(Kind), typeof(string), typeof(Icon),
            new FrameworkPropertyMetadata("", FrameworkPropertyMetadataOptions.AffectsRender));

        public static readonly DependencyProperty ForegroundProperty = TextElement.ForegroundProperty.AddOwner(
            typeof(Icon), new FrameworkPropertyMetadata(Brushes.Gray,
                FrameworkPropertyMetadataOptions.Inherits | FrameworkPropertyMetadataOptions.AffectsRender));

        public static readonly DependencyProperty StrokeThicknessProperty = DependencyProperty.Register(
            nameof(StrokeThickness), typeof(double), typeof(Icon),
            new FrameworkPropertyMetadata(2.0, FrameworkPropertyMetadataOptions.AffectsRender));

        public static readonly DependencyProperty SizeProperty = DependencyProperty.Register(
            nameof(Size), typeof(double), typeof(Icon),
            new FrameworkPropertyMetadata(16.0, FrameworkPropertyMetadataOptions.AffectsMeasure | FrameworkPropertyMetadataOptions.AffectsRender));

        public string Kind { get => (string)GetValue(KindProperty); set => SetValue(KindProperty, value); }
        public Brush Foreground { get => (Brush)GetValue(ForegroundProperty); set => SetValue(ForegroundProperty, value); }
        public double StrokeThickness { get => (double)GetValue(StrokeThicknessProperty); set => SetValue(StrokeThicknessProperty, value); }
        public double Size { get => (double)GetValue(SizeProperty); set => SetValue(SizeProperty, value); }

        protected override Size MeasureOverride(Size availableSize) => new(Size, Size);

        protected override void OnRender(DrawingContext dc)
        {
            if (!Icons.TryGet(Kind, out var stroke, out var fill)) return;
            double s = Size / 24.0;
            dc.PushTransform(new ScaleTransform(s, s));
            if (fill != null) dc.DrawGeometry(Foreground, null, fill);
            if (stroke != null)
            {
                var pen = new Pen(Foreground, StrokeThickness) { StartLineCap = PenLineCap.Round, EndLineCap = PenLineCap.Round, LineJoin = PenLineJoin.Round };
                dc.DrawGeometry(null, pen, stroke);
            }
            dc.Pop();
        }
    }

    public static class Icons
    {
        static string C(double cx, double cy, double r) =>
            string.Create(CultureInfo.InvariantCulture, $"M{cx - r},{cy} a{r},{r} 0 1 0 {2 * r},0 a{r},{r} 0 1 0 {-2 * r},0 ");
        static string R(double x, double y, double w, double h, double rx) =>
            string.Create(CultureInfo.InvariantCulture,
                $"M{x + rx},{y} h{w - 2 * rx} a{rx},{rx} 0 0 1 {rx},{rx} v{h - 2 * rx} a{rx},{rx} 0 0 1 {-rx},{rx} h{-(w - 2 * rx)} a{rx},{rx} 0 0 1 {-rx},{-rx} v{-(h - 2 * rx)} a{rx},{rx} 0 0 1 {rx},{-rx} Z ");

        static readonly Dictionary<string, string> Stroke = new()
        {
            ["home"] = "M15 21v-8a1 1 0 0 0-1-1h-4a1 1 0 0 0-1 1v8 M3 10a2 2 0 0 1 .709-1.528l7-5.999a2 2 0 0 1 2.582 0l7 5.999A2 2 0 0 1 21 10v9a2 2 0 0 1-2 2H5a2 2 0 0 1-2-2z",
            ["users"] = C(12, 7.5, 3) + C(5.5, 10, 2.2) + C(18.5, 10, 2.2) + "M6.5 20.5v-1.2a3.3 3.3 0 0 1 3.3-3.3h4.4a3.3 3.3 0 0 1 3.3 3.3v1.2 M2 18.5v-.6a2.6 2.6 0 0 1 2.6-2.6h1.2 M22 18.5v-.6a2.6 2.6 0 0 0-2.6-2.6h-1.2",
            ["user-circle"] = C(12, 12, 10) + C(12, 10, 3) + "M7 20.662V19a2 2 0 0 1 2-2h6a2 2 0 0 1 2 2v1.662",
            ["settings"] = "M12.22 2h-.44a2 2 0 0 0-2 2v.18a2 2 0 0 1-1 1.73l-.43.25a2 2 0 0 1-2 0l-.15-.08a2 2 0 0 0-2.73.73l-.22.38a2 2 0 0 0 .73 2.73l.15.1a2 2 0 0 1 1 1.72v.51a2 2 0 0 1-1 1.74l-.15.09a2 2 0 0 0-.73 2.73l.22.38a2 2 0 0 0 2.73.73l.15-.08a2 2 0 0 1 2 0l.43.25a2 2 0 0 1 1 1.73V20a2 2 0 0 0 2 2h.44a2 2 0 0 0 2-2v-.18a2 2 0 0 1 1-1.73l.43-.25a2 2 0 0 1 2 0l.15.08a2 2 0 0 0 2.73-.73l.22-.39a2 2 0 0 0-.73-2.73l-.15-.08a2 2 0 0 1-1-1.74v-.5a2 2 0 0 1 1-1.74l.15-.09a2 2 0 0 0 .73-2.73l-.22-.38a2 2 0 0 0-2.73-.73l-.15.08a2 2 0 0 1-2 0l-.43-.25a2 2 0 0 1-1-1.73V4a2 2 0 0 0-2-2z " + C(12, 12, 3),
            ["aperture"] = C(12, 12, 10) + "M14.31 8l5.74 9.94 M9.69 8h11.48 M7.38 12l5.74-9.94 M9.69 16L3.95 6.06 M14.31 16H2.83 M16.62 12l-5.74 9.94",
            ["chevron-left"] = "M15 18l-6-6 6-6",
            ["chevron-right"] = "M9 18l6-6-6-6",
            ["chevron-down"] = "M6 9l6 6 6-6",
            ["chevron-up"] = "M18 15l-6-6-6 6",
            ["refresh"] = "M3 12a9 9 0 0 1 9-9 9.75 9.75 0 0 1 6.74 2.74L21 8 M21 3v5h-5 M21 12a9 9 0 0 1-9 9 9.75 9.75 0 0 1-6.74-2.74L3 16 M8 16H3v5",
            ["folder-open"] = "M6 14l1.5-2.9A2 2 0 0 1 9.24 10H20a2 2 0 0 1 1.94 2.5l-1.54 6a2 2 0 0 1-1.95 1.5H4a2 2 0 0 1-2-2V5a2 2 0 0 1 2-2h3.9a2 2 0 0 1 1.69.9l.81 1.2a2 2 0 0 0 1.67.9H18a2 2 0 0 1 2 2v2",
            ["folder"] = "M20 20a2 2 0 0 0 2-2V8a2 2 0 0 0-2-2h-7.9a2 2 0 0 1-1.69-.9L9.6 3.9A2 2 0 0 0 7.93 3H4a2 2 0 0 0-2 2v13a2 2 0 0 0 2 2Z",
            ["folder-plus"] = "M12 10v6 M9 13h6 M20 20a2 2 0 0 0 2-2V8a2 2 0 0 0-2-2h-7.9a2 2 0 0 1-1.69-.9L9.6 3.9A2 2 0 0 0 7.93 3H4a2 2 0 0 0-2 2v13a2 2 0 0 0 2 2Z",
            ["search"] = C(11, 11, 8) + "M21 21l-4.34-4.34",
            ["plus"] = "M5 12h14 M12 5v14",
            ["square-code"] = "M10 9l-3 3 3 3 M14 15l3-3-3-3 " + R(3, 3, 18, 18, 2),
            ["file"] = "M15 2H6a2 2 0 0 0-2 2v16a2 2 0 0 0 2 2h12a2 2 0 0 0 2-2V7Z M14 2v4a2 2 0 0 0 2 2h4",
            ["pin"] = "M12 17v5 M9 10.76a2 2 0 0 1-1.11 1.79l-1.78.9A2 2 0 0 0 5 15.24V16a1 1 0 0 0 1 1h12a1 1 0 0 0 1-1v-.76a2 2 0 0 0-1.11-1.79l-1.78-.9A2 2 0 0 1 15 10.76V7a1 1 0 0 1 1-1 2 2 0 0 0 0-4H8a2 2 0 0 0 0 4 1 1 0 0 1 1 1z",
            ["filter"] = "M10 20a1 1 0 0 0 .553.895l2 1A1 1 0 0 0 14 21v-7a2 2 0 0 1 .517-1.341L21.74 4.67A1 1 0 0 0 21 3H3a1 1 0 0 0-.742 1.67l7.225 7.989A2 2 0 0 1 10 14z",
            ["external"] = "M15 3h6v6 M10 14L21 3 M18 13v6a2 2 0 0 1-2 2H5a2 2 0 0 1-2-2V8a2 2 0 0 1 2-2h6",
            ["trash"] = "M3 6h18 M19 6v14c0 1-1 2-2 2H7c-1 0-2-1-2-2V6 M8 6V4c0-1 1-2 2-2h4c1 0 2 1 2 2v2 M10 11v6 M14 11v6",
            ["ban"] = C(12, 12, 10) + "M4.9 4.9l14.2 14.2",
            ["code"] = "M18 16l4-4-4-4 M6 8l-4 4 4 4 M14.5 4l-5 16",
            ["x"] = "M18 6L6 18 M6 6l12 12",
            ["ticket"] = "M2 9a3 3 0 0 1 0 6v2a2 2 0 0 0 2 2h16a2 2 0 0 0 2-2v-2a3 3 0 0 1 0-6V7a2 2 0 0 0-2-2H4a2 2 0 0 0-2 2Z M13 5v2 M13 17v2 M13 11v2",
            ["key"] = "M2.586 17.414A2 2 0 0 0 2 18.828V21a1 1 0 0 0 1 1h3a1 1 0 0 0 1-1v-1a1 1 0 0 1 1-1h1a1 1 0 0 0 1-1v-1a1 1 0 0 1 1-1h.172a2 2 0 0 0 1.414-.586l.814-.814a6.5 6.5 0 1 0-4-4z " + C(16.5, 7.5, .5),
            ["calendar"] = "M8 2v4 M16 2v4 " + R(3, 4, 18, 18, 2) + "M3 10h18",
            ["clock"] = C(12, 12, 10) + "M12 6v6l4 2",
            ["shield-check"] = "M20 13c0 5-3.5 7.5-7.66 8.95a1 1 0 0 1-.67-.01C7.5 20.5 4 18 4 13V6a1 1 0 0 1 1-1c2 0 4.5-1.2 6.24-2.72a1.17 1.17 0 0 1 1.52 0C14.51 3.81 17 5 19 5a1 1 0 0 1 1 1z M9 12l2 2 4-4",
            ["log-out"] = "M16 17l5-5-5-5 M21 12H9 M9 21H5a2 2 0 0 1-2-2V5a2 2 0 0 1 2-2h4",
            ["file-text"] = "M15 2H6a2 2 0 0 0-2 2v16a2 2 0 0 0 2 2h12a2 2 0 0 0 2-2V7Z M14 2v4a2 2 0 0 0 2 2h4 M10 9H8 M16 13H8 M16 17H8",
            ["eye"] = "M2.062 12.348a1 1 0 0 1 0-.696 10.75 10.75 0 0 1 19.876 0 1 1 0 0 1 0 .696 10.75 10.75 0 0 1-19.876 0 " + C(12, 12, 3),
            ["undo"] = "M9 14L4 9l5-5 M4 9h10.5a5.5 5.5 0 0 1 5.5 5.5a5.5 5.5 0 0 1-5.5 5.5H11",
            ["brush"] = "M11 10l3 3 M6.5 21A3.5 3.5 0 1 0 3 17.5a2.62 2.62 0 0 1-.708 1.792A1 1 0 0 0 3 21z M9.969 17.031L21.378 5.624a1 1 0 0 0-3.002-3.002L6.967 14.031",
            ["download"] = "M12 15V3 M21 15v4a2 2 0 0 1-2 2H5a2 2 0 0 1-2-2v-4 M7 10l5 5 5-5",
            ["upload"] = "M12 3v12 M17 8l-5-5-5 5 M21 15v4a2 2 0 0 1-2 2H5a2 2 0 0 1-2-2v-4",
            ["play-outline"] = "M5 5a2 2 0 0 1 3.008-1.728l11.997 6.998a2 2 0 0 1 .003 3.458l-12 7A2 2 0 0 1 5 19z",
            ["pencil"] = "M21.174 6.812a1 1 0 0 0-3.986-3.987L3.842 16.174a2 2 0 0 0-.5.83l-1.321 4.352a.5.5 0 0 0 .623.622l4.353-1.32a2 2 0 0 0 .83-.497z M15 5l4 4",
            ["copy"] = R(8, 8, 14, 14, 2) + "M4 16c-1.1 0-2-.9-2-2V4c0-1.1.9-2 2-2h10c1.1 0 2 .9 2 2",
            ["terminal"] = "M4 17l6-6-6-6 M12 19h8",
            ["alert-triangle"] = "M21.73 18l-8-14a2 2 0 0 0-3.48 0l-8 14A2 2 0 0 0 4 21h16a2 2 0 0 0 1.73-3 M12 9v4 M12 17h.01",
            ["check"] = "M20 6L9 17l-5-5",
            // window caption glyphs (drawn at 15px so the 16-unit shapes come out 10px wide)
            ["win-min"] = "M4 12.5h16",
            ["win-max"] = R(4, 4, 16, 16, 1.6),
            ["win-restore"] = R(4, 7.5, 12.5, 12.5, 1.4) + "M7.5 4.8a1.5 1.5 0 0 1 1.5-.8h9.5a1.5 1.5 0 0 1 1.5 1.5V15a1.5 1.5 0 0 1-.8 1.5",
            ["win-close"] = "M4.5 4.5l15 15 M19.5 4.5l-15 15",
        };

        static readonly Dictionary<string, string> Fill = new()
        {
            ["play"] = "M6 4.2 L19.2 12 L6 19.8 Z",
            ["dot"] = C(12, 12, 6),
        };

        static readonly Dictionary<string, (Geometry? s, Geometry? f)> Cache = new();

        public static bool TryGet(string kind, out Geometry? stroke, out Geometry? fill)
        {
            stroke = fill = null;
            if (string.IsNullOrEmpty(kind)) return false;
            if (!Cache.TryGetValue(kind, out var g))
            {
                Geometry? s = Stroke.TryGetValue(kind, out var sp) ? Parse(sp) : null;
                Geometry? f = Fill.TryGetValue(kind, out var fp) ? Parse(fp) : null;
                g = (s, f);
                Cache[kind] = g;
            }
            stroke = g.s; fill = g.f;
            return stroke != null || fill != null;
        }

        static Geometry Parse(string data)
        {
            var g = Geometry.Parse(data);
            g.Freeze();
            return g;
        }
    }
}
