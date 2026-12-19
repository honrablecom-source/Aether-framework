using System.IO;
using System.Text.Json;
using System.Windows;
using System.Windows.Automation;
using System.Windows.Controls;
using System.Windows.Input;
using System.Windows.Media;
using Microsoft.Web.WebView2.Core;
using Microsoft.Web.WebView2.Wpf;

namespace volt.Core
{
    /// <summary>
    /// The Debugger.
    ///
    /// A separate surface from the terminal because reading decompiled source in a
    /// log view is not reading source: this window carries the full text in a real
    /// editor, a list of every script it has decompiled, and the two actions that
    /// matter once the text is in front of you — repair it, and prove it compiles.
    ///
    /// The client owns the compiler, so "compiles" is decided there: the source is
    /// written to the engine's workspace, a one-line Luau chunk runs `loadstring`
    /// over it, and the answer is read back from a file. That is the only honest
    /// check available from outside the process.
    /// </summary>
    public sealed class DebuggerWindow : Window
    {
        static readonly string Workspace = Path.Combine(
            Environment.GetFolderPath(Environment.SpecialFolder.ApplicationData), "Orion", "workspace");

        readonly Action<string> _send;
        readonly Func<Task> _sweep;

        WebView2 _editor = null!;
        ListBox _files = null!;
        TextBox _search = null!;
        TextBlock _status = null!;
        Button _fix = null!, _compile = null!, _refresh = null!;

        bool _ready;
        long _openToken;
        string? _currentPath;

        public DebuggerWindow(Action<string> send, Func<Task> sweep)
        {
            _send = send;
            _sweep = sweep;

            Title = "Aether Debugger";
            Width = 1180;
            Height = 760;
            Background = Brush("#131313");
            WindowStartupLocation = WindowStartupLocation.CenterOwner;
            Foreground = Brush("#E6E6E6");

            Content = BuildLayout();
            Loaded += async (_, _) => { await InitEditorAsync(); Reload(); };
        }

        // ---------------------------------------------------------------- layout

        static SolidColorBrush Brush(string hex) =>
            new((Color)ColorConverter.ConvertFromString(hex));

        FrameworkElement BuildLayout()
        {
            var grid = new Grid();
            grid.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(288) });
            grid.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });
            grid.RowDefinitions.Add(new RowDefinition { Height = new GridLength(44) });
            grid.RowDefinitions.Add(new RowDefinition { Height = new GridLength(1, GridUnitType.Star) });
            grid.RowDefinitions.Add(new RowDefinition { Height = new GridLength(26) });

            // toolbar
            var toolbar = new StackPanel
            {
                Orientation = Orientation.Horizontal,
                Margin = new Thickness(10, 8, 10, 8),
            };
            Grid.SetColumnSpan(toolbar, 2);

            _refresh = Button("Decompile all", "DebuggerRefresh", async () =>
            {
                Status("decompiling every script...");
                await _sweep();
                Reload();
            });
            _fix = Button("Auto Fix", "DebuggerAutoFix", async () => await AutoFixAsync());
            _compile = Button("Compile", "DebuggerCompile", async () => await CompileAsync());
            var capture = Button("Capture loadstring", "DebuggerCapture", async () => await CaptureAsync());
            var save = Button("Save as...", "DebuggerSave", () => SaveAs());

            foreach (var b in new[] { _refresh, _fix, _compile, capture, save })
                toolbar.Children.Add(b);
            grid.Children.Add(toolbar);

            // file list
            var left = new DockPanel { Background = Brush("#171717") };
            _search = new TextBox
            {
                Margin = new Thickness(10, 0, 10, 10),
                Padding = new Thickness(8, 5, 8, 5),
                Background = Brush("#1F1F1F"),
                Foreground = Brush("#DDDDDD"),
                BorderBrush = Brush("#2A2A2A"),
                BorderThickness = new Thickness(1),
                Text = "",
            };
            _search.TextChanged += (_, _) => Reload();
            DockPanel.SetDock(_search, Dock.Bottom);
            left.Children.Add(_search);

            _files = new ListBox
            {
                Background = Brush("#171717"),
                Foreground = Brush("#DDDDDD"),
                BorderThickness = new Thickness(0),
                Margin = new Thickness(4, 0, 4, 0),
            };
            _files.SelectionChanged += (_, _) => OpenSelected();
            left.Children.Add(_files);

            Grid.SetRow(left, 1);
            grid.Children.Add(left);

            // editor
            var host = new Grid { Background = Brush("#131313") };
            _editor = new WebView2 { DefaultBackgroundColor = System.Drawing.Color.FromArgb(255, 19, 19, 19) };
            host.Children.Add(_editor);
            Grid.SetRow(host, 1);
            Grid.SetColumn(host, 1);
            grid.Children.Add(host);

            // status bar
            _status = new TextBlock
            {
                Margin = new Thickness(10, 0, 10, 0),
                VerticalAlignment = VerticalAlignment.Center,
                FontSize = 12,
                Foreground = Brush("#9A9A9A"),
                Text = "Idle",
            };
            Grid.SetRow(_status, 2);
            Grid.SetColumnSpan(_status, 2);
            grid.Children.Add(_status);

            return grid;
        }

        Button Button(string label, string automationName, Action action) => Button(label, automationName, () =>
        {
            action();
            return Task.CompletedTask;
        });

        Button Button(string label, string automationName, Func<Task> action)
        {
            var button = new Button
            {
                Content = label,
                Margin = new Thickness(0, 0, 6, 0),
                Padding = new Thickness(10, 0, 10, 0),
                Height = 28,
                Background = Brush("#1F1F1F"),
                Foreground = Brush("#E6E6E6"),
                BorderBrush = Brush("#2A2A2A"),
                BorderThickness = new Thickness(1),
                Cursor = Cursors.Hand,
            };
            AutomationProperties.SetName(button, automationName);

            // Both actions touch the client, and piling a second request on an
            // in-flight one produces a script that lands in the middle of the last.
            button.Click += async (_, _) =>
            {
                button.IsEnabled = false;
                try { await action(); }
                catch (Exception ex) { Status($"failed: {ex.Message}", error: true); }
                finally { button.IsEnabled = true; }
            };
            return button;
        }

        // ---------------------------------------------------------------- editor

        async Task InitEditorAsync()
        {
            var env = await CoreWebView2Environment.CreateAsync(null, Path.Combine(
                Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData),
                "Aether", "DebuggerWebView"));

            await _editor.EnsureCoreWebView2Async(env);
            var core = _editor.CoreWebView2;
            core.SetVirtualHostNameToFolderMapping("volt.local", AppContext.BaseDirectory,
                CoreWebView2HostResourceAccessKind.Allow);
            core.Navigate("https://volt.local/Editor/index.html");

            core.WebMessageReceived += (_, e) =>
            {
                try
                {
                    using var doc = JsonDocument.Parse(e.WebMessageAsJson);
                    if (doc.RootElement.TryGetProperty("type", out var type) && type.GetString() == "ready")
                    {
                        _ready = true;
                        core.PostWebMessageAsJson(JsonSerializer.Serialize(new
                        {
                            type = "options",
                            options = new
                            {
                                fontSize = 13,
                                fontFamily = "Cascadia Code",
                                tabSize = 4,
                                insertSpaces = true,
                                wordWrap = "Off",
                                renderWhitespace = "Selection",
                                minimapEnabled = true,
                                minimapSide = "Right",
                                cursorStyle = "Line",
                                cursorBlinking = "Blink",
                            },
                        }));
                        OpenSelected();
                    }
                }
                catch { /* a malformed message is not worth a dialog */ }
            };
        }

        void Post(object message)
        {
            if (!_ready || _editor.CoreWebView2 is null) return;
            _editor.CoreWebView2.PostWebMessageAsJson(JsonSerializer.Serialize(message));
        }

        async Task<string> EditorTextAsync()
        {
            if (!_ready || _editor.CoreWebView2 is null) return "";
            var raw = await _editor.CoreWebView2.ExecuteScriptAsync("getValue()");
            return JsonSerializer.Deserialize<string>(raw) ?? "";
        }

        // ---------------------------------------------------------------- files

        void Reload()
        {
            if (_files is null) return;

            var filter = _search.Text.Trim();
            var files = Directory.Exists(Workspace)
                ? Directory.GetFiles(Workspace, "decompiled_*.lua")
                    .Select(Path.GetFileName)
                    .Where(n => n is not null)
                    .Select(n => n!)
                    .Where(n => filter.Length == 0 || n.Contains(filter, StringComparison.OrdinalIgnoreCase))
                    .OrderBy(n => n, StringComparer.OrdinalIgnoreCase)
                    .ToList()
                : new List<string>();

            var keep = _currentPath;
            _files.Items.Clear();
            foreach (var name in files)
            {
                var item = new ListBoxItem
                {
                    Content = name.Replace("decompiled_", "").Replace(".lua", ""),
                    ToolTip = name.Replace("decompiled_", "").Replace(".lua", ""),
                    Tag = Path.Combine(Workspace, name),
                    Foreground = Brush("#CFCFCF"),
                    Background = Brushes.Transparent,
                    Padding = new Thickness(2, 4, 2, 4),
                };
                _files.Items.Add(item);
            }

            Status(files.Count == 0
                ? "no decompiled scripts yet — press Decompile all"
                : $"{files.Count} decompiled script(s)");

            if (keep is not null)
                foreach (ListBoxItem item in _files.Items)
                    if (string.Equals(item.Tag as string, keep, StringComparison.OrdinalIgnoreCase))
                    { _files.SelectedItem = item; return; }

            // Opening the first entry means the editor always has source in it
            // instead of an empty pane waiting for a click.
            if (_files.Items.Count > 0)
                _files.SelectedIndex = 0;
        }

        void OpenSelected()
        {
            if (_files.SelectedItem is not ListBoxItem item || item.Tag is not string path) return;
            if (string.Equals(path, _currentPath, StringComparison.OrdinalIgnoreCase)) return;

            try
            {
                var text = File.ReadAllText(path);
                _currentPath = path;
                _openToken++;
                Post(new { type = "open", id = $"debugger-{_openToken}", value = text, dirty = false });
                Status($"{Path.GetFileName(path)} — {text.Length} chars");
            }
            catch (Exception ex)
            {
                Status($"cannot read {Path.GetFileName(path)}: {ex.Message}", error: true);
            }
        }

        void SaveAs()
        {
            if (_currentPath is null) { Status("nothing open", error: true); return; }

            var dialog = new Microsoft.Win32.SaveFileDialog
            {
                FileName = Path.GetFileName(_currentPath).Replace("decompiled_", ""),
                Filter = "Luau script (*.lua)|*.lua|All files (*.*)|*.*",
                InitialDirectory = Workspace,
            };
            if (dialog.ShowDialog(this) != true) return;

            try
            {
                File.WriteAllText(dialog.FileName, EditorTextAsync().GetAwaiter().GetResult());
                Status($"saved {Path.GetFileName(dialog.FileName)}");
            }
            catch (Exception ex) { Status($"save failed: {ex.Message}", error: true); }
        }

        // ---------------------------------------------------------------- compile

        /// <summary>
        /// Writes the buffer into the engine's workspace, asks the client to compile
        /// it, and reads the answer back. The engine is the only component with a
        /// Luau compiler, and a syntax check done anywhere else would be a guess.
        /// </summary>
        async Task CompileAsync()
        {
            var source = await EditorTextAsync();
            if (source.Length == 0) { Status("nothing to compile", error: true); return; }

            var stamp = Guid.NewGuid().ToString("N");
            var sourcePath = Path.Combine(Workspace, $"aether_check_{stamp}.lua");
            var resultPath = Path.Combine(Workspace, $"aether_check_{stamp}.txt");

            try
            {
                Directory.CreateDirectory(Workspace);
                File.WriteAllText(sourcePath, source);
                File.Delete(resultPath);

                _send($"""
local source = readfile('{FileEscape(Path.GetFileName(sourcePath))}')
local chunk, err = loadstring(source, 'aether_check')
if chunk then
    writefile('{FileEscape(Path.GetFileName(resultPath))}', 'ok')
else
    writefile('{FileEscape(Path.GetFileName(resultPath))}', tostring(err))
end
""");

                var answer = await WaitForFileAsync(resultPath, TimeSpan.FromSeconds(8));
                if (answer is null) { Status("the client did not answer the compile request", error: true); return; }

                if (answer.Trim() == "ok")
                {
                    Status("compiles clean");
                }
                else
                {
                    var line = answer.Trim();
                    var lineNumber = FirstLineNumber(line);
                    Status($"does not compile — {line}", error: true);
                    if (lineNumber is not null)
                        Post(new { type = "activate", id = $"debugger-{_openToken}" });
                }
            }
            catch (Exception ex) { Status($"compile failed: {ex.Message}", error: true); }
            finally
            {
                TryDelete(sourcePath);
                TryDelete(resultPath);
            }
        }

        static int? FirstLineNumber(string message)
        {
            // "Script:12: ..." / "aether_check:12: ..."
            var idx = message.IndexOf(':');
            if (idx < 0) return null;
            var second = message.IndexOf(':', idx + 1);
            if (second < 0) return null;
            return int.TryParse(message[(idx + 1)..second], out var line) ? line : null;
        }

        // ---------------------------------------------------------------- auto fix

        /// <summary>
        /// Repairs what the decompiler emits that a Lua compiler rejects or that
        /// makes the text harder to read, then checks the result. The rules are
        /// deliberately narrow — anything cleverer than a rewrite of a known
        /// artifact risks changing behaviour in a script that already ran.
        /// </summary>
        async Task AutoFixAsync()
        {
            var source = await EditorTextAsync();
            if (source.Length == 0) { Status("nothing to fix", error: true); return; }

            var fixedSource = SourceRepair.Repair(source, out var notes);

            _openToken++;
            Post(new { type = "open", id = $"debugger-{_openToken}", value = fixedSource, dirty = true });

            Status(notes.Count == 0
                ? "nothing to repair — checking compile"
                : $"repaired {notes.Count}: {string.Join(", ", notes)}");

            await CompileAsync();
        }

        // ---------------------------------------------------------------- capture

        /// <summary>
        /// Runs the open script with `loadstring` hooked, and saves every chunk the
        /// script hands to the compiler.
        ///
        /// This is what makes a protected script readable: a Luraph/Moonsec VM is a
        /// loader whose real payload is the chunk it compiles at runtime. Capturing
        /// that chunk gets the program without devirtualising the VM by hand.
        /// </summary>
        async Task CaptureAsync()
        {
            if (_currentPath is null) { Status("open a script first", error: true); return; }

            var stamp = Guid.NewGuid().ToString("N");
            var resultPath = Path.Combine(Workspace, $"aether_capture_{stamp}.txt");
            var name = Path.GetFileName(_currentPath);

            _send($"""
local source = readfile('{FileEscape(name)}')
local captured, original = 0, loadstring
local hook
hook = newcclosure(function(chunk, chunkname, ...)
    if type(chunk) == 'string' then
        captured = captured + 1
        local path = 'captured_{FileEscape(stamp)}_' .. captured .. '.lua'
        pcall(writefile, path, chunk)
    end
    return original(chunk, chunkname, ...)
end)
hookfunction(loadstring, hook)
local ok, err = pcall(function()
    local fn = original(source, 'capture')
    if not fn then error(err, 0) end
    fn()
end)
hookfunction(loadstring, original)
writefile('{FileEscape(Path.GetFileName(resultPath))}',
    'chunks=' .. captured .. '\nran=' .. tostring(ok) .. '\nerror=' .. tostring(err))
""");

            var answer = await WaitForFileAsync(resultPath, TimeSpan.FromSeconds(10));
            TryDelete(resultPath);
            Status(answer is null
                ? "the client did not report — is the engine attached?"
                : answer.Replace("\n", "  "), error: answer is null || answer.Contains("chunks=0"));
        }

        // ---------------------------------------------------------------- plumbing

        static string FileEscape(string name) => name.Replace("'", "");

        static async Task<string?> WaitForFileAsync(string path, TimeSpan timeout)
        {
            var deadline = DateTime.UtcNow + timeout;
            while (DateTime.UtcNow < deadline)
            {
                try
                {
                    if (File.Exists(path))
                    {
                        // The client may still hold the handle; retry the read rather
                        // than reporting a partial answer.
                        using var stream = new FileStream(path, FileMode.Open, FileAccess.Read,
                            FileShare.ReadWrite | FileShare.Delete);
                        using var reader = new StreamReader(stream);
                        return await reader.ReadToEndAsync();
                    }
                }
                catch (IOException) { }
                await Task.Delay(80);
            }
            return null;
        }

        static void TryDelete(string path)
        {
            try { if (File.Exists(path)) File.Delete(path); } catch { }
        }

        void Status(string text, bool error = false) =>
            _status.Text = text;
    }
}
