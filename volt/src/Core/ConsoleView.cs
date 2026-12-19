using System;
using System.Collections.Generic;
using System.Text;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Documents;
using System.Windows.Input;
using System.Windows.Media;

namespace volt.Core
{
    /// <summary>
    /// Read-only console surface.
    ///
    /// The terminal used to be a ListBox of text blocks: selection was per line and
    /// partial text could not be grabbed at all, so an operator wanting a fragment of
    /// an error had to retype it. This is a RichTextBox instead — drag selects across
    /// as many lines as the mouse crosses, Ctrl+C copies exactly that, and the whole
    /// scrollback is one string away for Copy all.
    ///
    /// Lines arrive one at a time while a script streams output, so appends are
    /// incremental. A full rebuild happens only when the filter, the theme, or the
    /// active terminal changes.
    /// </summary>
    public sealed class ConsoleView : RichTextBox
    {
        // Scrollback cap. Each paragraph is a live FlowDocument element, not a
        // virtualised row, so the ceiling has to be low enough to stay responsive.
        const int MaxLines = 4000;

        readonly FlowDocument _doc = new() { PagePadding = new Thickness(0) };
        readonly List<string> _rendered = new();
        string _highlight = "";
        Brush _match = Brushes.Transparent;

        public event EventHandler? ClearRequested;

        public ConsoleView()
        {
            Document = _doc;
            IsReadOnly = true;
            IsReadOnlyCaretVisible = false;
            IsUndoEnabled = false;
            BorderThickness = new Thickness(0);
            Background = Brushes.Transparent;
            HorizontalScrollBarVisibility = ScrollBarVisibility.Disabled;
            VerticalScrollBarVisibility = ScrollBarVisibility.Auto;
            SnapsToDevicePixels = true;

            var menu = new ContextMenu();
            menu.Items.Add(Item("Copy", "Ctrl+C", () => ApplicationCommands.Copy.Execute(null, this)));
            menu.Items.Add(Item("Copy all", "Ctrl+Shift+C", CopyAll));
            menu.Items.Add(Item("Select all", "Ctrl+A", () => SelectAll()));
            menu.Items.Add(new Separator());
            menu.Items.Add(Item("Clear", null, () => ClearRequested?.Invoke(this, EventArgs.Empty)));
            ContextMenu = menu;
        }

        static MenuItem Item(string header, string? gesture, Action action)
        {
            var item = new MenuItem { Header = header, InputGestureText = gesture ?? "" };
            item.Click += (_, _) => action();
            return item;
        }

        /// <summary>Plain text of every line currently rendered, in order.</summary>
        public string AllText => _rendered.Count == 0 ? "" : string.Join(Environment.NewLine, _rendered);

        public bool HasText => _rendered.Count > 0;

        /// <summary>Replace the scrollback. Used on terminal switch, filter change and theme change.</summary>
        public void Reset(IEnumerable<(string Text, Brush Brush)> lines, string highlight)
        {
            _highlight = highlight ?? "";
            _match = TryFindResource("Bg.Selected") as Brush ?? Brushes.Transparent;
            _doc.Blocks.Clear();
            _rendered.Clear();

            foreach (var (text, brush) in lines)
                foreach (var segment in Split(text))
                    AddSegment(segment, brush);

            Trim();
            ScrollToEnd();
        }

        /// <summary>Append one line, keeping the view where it is if the operator scrolled up.</summary>
        public void Append(string text, Brush brush)
        {
            bool follow = AtBottom;
            foreach (var segment in Split(text))
                AddSegment(segment, brush);
            Trim();
            if (follow) ScrollToEnd();
        }

        public void ClearLines()
        {
            _doc.Blocks.Clear();
            _rendered.Clear();
        }

        public void CopyAll()
        {
            if (!HasText) return;
            try { Clipboard.SetText(AllText); } catch { /* clipboard held by another process */ }
        }

        bool AtBottom => ExtentHeight - VerticalOffset - ViewportHeight < 16;

        void AddSegment(string text, Brush brush)
        {
            var p = new Paragraph
            {
                Margin = new Thickness(0),
                LineHeight = Math.Max(FontSize * 1.4, 1),
                LineStackingStrategy = LineStackingStrategy.BlockLineHeight,
            };

            if (_highlight.Length == 0 || text.Length == 0)
            {
                p.Inlines.Add(new Run(text) { Foreground = brush });
                _doc.Blocks.Add(p);
                _rendered.Add(text);
                return;
            }

            int at = 0;
            while (at < text.Length)
            {
                int hit = text.IndexOf(_highlight, at, StringComparison.OrdinalIgnoreCase);
                if (hit < 0)
                {
                    p.Inlines.Add(new Run(text[at..]) { Foreground = brush });
                    break;
                }
                if (hit > at) p.Inlines.Add(new Run(text[at..hit]) { Foreground = brush });
                p.Inlines.Add(new Run(text.Substring(hit, _highlight.Length)) { Foreground = brush, Background = _match });
                at = hit + _highlight.Length;
            }

            if (p.Inlines.Count == 0) p.Inlines.Add(new Run("") { Foreground = brush });
            _doc.Blocks.Add(p);
            _rendered.Add(text);
        }

        static IEnumerable<string> Split(string text)
        {
            if (text.IndexOf('\n') < 0) { yield return text; yield break; }
            foreach (var line in text.Split('\n'))
                yield return line.TrimEnd('\r');
        }

        void Trim()
        {
            int excess = _doc.Blocks.Count - MaxLines;
            for (int i = 0; i < excess; i++)
            {
                var first = _doc.Blocks.FirstBlock;
                if (first == null) break;
                _doc.Blocks.Remove(first);
            }
            if (excess > 0) _rendered.RemoveRange(0, Math.Min(excess, _rendered.Count));
        }

        protected override void OnPropertyChanged(DependencyPropertyChangedEventArgs e)
        {
            base.OnPropertyChanged(e);

            // A FlowDocument is not in the visual tree of the control, so it does not
            // inherit FontFamily/FontSize. Feed it explicitly or every line renders at
            // the default 12 px Segoe.
            if (e.Property == FontFamilyProperty) _doc.FontFamily = FontFamily;
            else if (e.Property == FontSizeProperty) _doc.FontSize = FontSize;
        }

        protected override void OnPreviewKeyDown(KeyEventArgs e)
        {
            base.OnPreviewKeyDown(e);

            const ModifierKeys both =
                ModifierKeys.Control | ModifierKeys.Shift;

            if (e.Key != Key.C || (Keyboard.Modifiers & both) != both)
                return;

            CopyAll();
            e.Handled = true;
        }
    }
}
