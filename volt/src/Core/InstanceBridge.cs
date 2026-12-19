using System.Diagnostics;
using System.IO;
using System.Net.Sockets;
using System.Runtime.InteropServices;
using System.Text;
using System.Text.RegularExpressions;

namespace volt.Core
{
    public enum LogLevel { Info, Warning, Error, System }

    public sealed class Instance
    {
        internal Instance(string id, string name) { Id = id; Name = name; }
        public string Id { get; }
        public string Name { get; set; }
        public bool Connected { get; internal set; } = true;
    }

    /// <summary>
    /// In-process link to the engine running inside the client.
    ///
    /// There is no separate bridge process and no WebSocket hop any more. This class
    /// keeps the public surface the window already uses (Connected / Disconnected /
    /// Output / ExecuteAsync), and underneath it:
    ///
    ///   * watches for the engine's control port on 127.0.0.1:6969, presenting it as a
    ///     single synthetic instance named "Aether";
    ///   * sends scripts with the engine's framing — 32-byte hex token, uint32
    ///     big-endian length, UTF-8 body — one script per connection;
    ///   * tails the engine log, which is the only output channel the engine has, and
    ///     raises Output for each new line.
    /// </summary>
    public sealed class InstanceBridge : IDisposable
    {
        const string EngineHost = "127.0.0.1";
        const int EnginePort = 6969;
        const int TokenLength = 32;
        const string InstanceName = "Aether";

        // The engine is one process per client, so its identity is the engine, not the
        // connection. A stable id lets the window keep one terminal across relaunches
        // instead of stacking a tab every time the client restarts.
        const string InstanceId = "aether-engine";

        static readonly Regex EngineLine = new(
            @"^\[[^\]]*\]\s+\[TID:[^\]]*\]\s+\[([A-Za-z]+)\]\s+\[([^\]]+)\]\s?(.*)$",
            RegexOptions.Compiled);

        readonly object _sync = new();
        CancellationTokenSource? _cts;
        Task? _monitor;
        Instance? _instance;
        string? _logPath;
        long _logPosition;

        public event Action<Instance>? Connected;
        public event Action<Instance>? Disconnected;
        public event Action<Instance, LogLevel, string>? Output;

        /// <summary>Kept for settings compatibility: the engine ignores it.</summary>
        public int Port { get; private set; }

        public string? Error { get; private set; }

        public IReadOnlyCollection<Instance> Instances
        {
            get
            {
                lock (_sync)
                    return _instance is { Connected: true } live ? new[] { live } : Array.Empty<Instance>();
            }
        }

        public void Start(int port)
        {
            Port = port;
            Stop();
            _cts = new CancellationTokenSource();
            _monitor = Task.Run(() => MonitorAsync(_cts.Token));
        }

        public void Stop()
        {
            try { _cts?.Cancel(); } catch { }
            try { _monitor?.Wait(1500); } catch { }
            _cts?.Dispose();
            _cts = null;
            _monitor = null;
            DropInstance();
        }

        public void Dispose() => Stop();

        // ------------------------------------------------------------ monitor

        async Task MonitorAsync(CancellationToken ct)
        {
            while (!ct.IsCancellationRequested)
            {
                try
                {
                    if (EngineReachable())
                    {
                        EnsureInstance();
                        TailLog();
                    }
                    else
                    {
                        DropInstance();
                    }
                }
                catch (Exception ex)
                {
                    Error = ex.Message;
                }

                try { await Task.Delay(1000, ct); } catch { break; }
            }
        }

        void EnsureInstance()
        {
            Instance? announce = null;
            lock (_sync)
            {
                if (_instance is { Connected: true })
                    return;
                _instance = new Instance(InstanceId, InstanceName);
                announce = _instance;
                Error = null;
            }
            Connected?.Invoke(announce);
        }

        void DropInstance()
        {
            Instance? gone;
            lock (_sync)
            {
                gone = _instance;
                _instance = null;
            }
            if (gone is null)
                return;

            gone.Connected = false;
            Disconnected?.Invoke(gone);
        }

        bool EngineReachable()
        {
            if (ReadToken() is null)
                return false;

            // Probe the socket table, not the socket: a tokenless connect makes the
            // engine log "Rejected connection with a bad token" every timer tick, and
            // the log tail can scroll the session line out from under us. The owner of
            // the listening port is the answer either way.
            var pid = ListenerPid(EnginePort);
            if (pid is null)
                return false;

            try
            {
                using var process = Process.GetProcessById(pid.Value);
                return !process.HasExited;
            }
            catch
            {
                return false;
            }
        }

        const int AfInet = 2;
        const int TcpTableOwnerPidListener = 3;

        [DllImport("iphlpapi.dll", SetLastError = true)]
        static extern uint GetExtendedTcpTable(IntPtr buffer, ref int size, bool order,
            int addressFamily, int tableClass, uint reserved);

        /// <summary>The process listening on <paramref name="port"/>, or null.</summary>
        static int? ListenerPid(int port)
        {
            int size = 0;
            uint status = GetExtendedTcpTable(IntPtr.Zero, ref size, false, AfInet,
                TcpTableOwnerPidListener, 0);
            if (status != 122 || size <= 0) // ERROR_INSUFFICIENT_BUFFER
                return null;

            var buffer = Marshal.AllocHGlobal(size);
            try
            {
                status = GetExtendedTcpTable(buffer, ref size, false, AfInet,
                    TcpTableOwnerPidListener, 0);
                if (status != 0)
                    return null;

                int rows = Marshal.ReadInt32(buffer);
                // MIB_TCPROW_OWNER_PID is 24 bytes: state, local addr, local port,
                // remote addr, remote port, owning pid. The port's low word is network
                // order, so the bytes need swapping before comparison.
                for (int row = 0; row < rows; row++)
                {
                    IntPtr entry = buffer + 4 + row * 24;
                    int rawPort = Marshal.ReadInt32(entry, 8) & 0xFFFF;
                    int hostPort = ((rawPort & 0xFF) << 8) | ((rawPort >> 8) & 0xFF);
                    if (hostPort != port)
                        continue;

                    return Marshal.ReadInt32(entry, 20);
                }

                return null;
            }
            finally
            {
                Marshal.FreeHGlobal(buffer);
            }
        }

        // ------------------------------------------------------------ execution

        public Task<bool> ExecuteAsync(Instance inst, string script) => Task.Run(() => Send(script));

        public Task<bool> SendConfigAsync(Instance inst, object config) => Task.FromResult(true);

        public async Task CloseAsync(Instance inst)
        {
            // The engine owns one client; there is nothing to hang up per instance.
            await Task.CompletedTask;
        }

        bool Send(string script)
        {
            var token = ReadToken();
            if (token is null)
            {
                Error = "engine token not found — the client is not running";
                return false;
            }

            try
            {
                using var client = new TcpClient();
                if (!client.ConnectAsync(EngineHost, EnginePort).Wait(1500))
                {
                    Error = "engine port not accepting connections";
                    return false;
                }

                using var stream = client.GetStream();
                var tokenBytes = Encoding.ASCII.GetBytes(token);
                stream.Write(tokenBytes, 0, tokenBytes.Length);

                var body = Encoding.UTF8.GetBytes(script);
                var length = BitConverter.GetBytes((uint)body.Length);
                if (BitConverter.IsLittleEndian)
                    Array.Reverse(length);

                stream.Write(length, 0, length.Length);
                stream.Write(body, 0, body.Length);
                stream.Flush();
                return true;
            }
            catch (Exception ex)
            {
                Error = ex.Message;
                return false;
            }
        }

        static string? ReadToken()
        {
            var path = Path.Combine(
                Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData),
                "Orion", "port.token");

            try
            {
                if (!File.Exists(path))
                    return null;
                var text = File.ReadAllText(path).Trim();
                return text.Length == TokenLength ? text : null;
            }
            catch (IOException)
            {
                return null;
            }
        }

        // ------------------------------------------------------------ output

        void TailLog()
        {
            if (_logPath is null)
            {
                _logPath = ResolveLogPath();
                if (_logPath is null)
                    return;

                // Tail from the end: replaying history on every start buries the new
                // session's output under a wall of old lines.
                try { _logPosition = File.Exists(_logPath) ? new FileInfo(_logPath).Length : 0; }
                catch { _logPosition = 0; }
            }

            FileInfo info;
            try
            {
                info = new FileInfo(_logPath);
                if (!info.Exists)
                    return;
                if (info.Length <= _logPosition)
                    return;
            }
            catch { return; }

            Instance? target;
            lock (_sync) target = _instance;
            if (target is null)
                return;

            try
            {
                using var stream = new FileStream(_logPath, FileMode.Open, FileAccess.Read,
                    FileShare.ReadWrite | FileShare.Delete);
                stream.Seek(_logPosition, SeekOrigin.Begin);

                using var reader = new StreamReader(stream, Encoding.UTF8);
                string? line;
                while ((line = reader.ReadLine()) is not null)
                {
                    _logPosition = stream.Position;
                    if (line.Length == 0)
                        continue;
                    if (!TryFormat(line, out var level, out var message))
                        continue;
                    Output?.Invoke(target, level, message);
                }
            }
            catch (IOException) { }
            catch (Exception ex) { Error = ex.Message; }
        }

        static string? ResolveLogPath()
        {
            var overridePath = Environment.GetEnvironmentVariable("AETHER_ENGINE_LOG");
            if (!string.IsNullOrWhiteSpace(overridePath) && File.Exists(overridePath))
                return overridePath;

            // The engine writes its log beside the module it was loaded from, and the
            // launcher always loads it from the runtime folder next to this exe.
            var candidates = new[]
            {
                Path.Combine(AppContext.BaseDirectory, "runtime", "Logs.log"),
                Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData),
                    "Orion", "Logs.log"),
            };

            foreach (var candidate in candidates)
                if (File.Exists(candidate))
                    return candidate;

            return candidates[0];
        }

        /// <summary>
        /// Decides whether a log line is the user's output.
        ///
        /// The engine log also carries its own diagnostics — environment init, the
        /// task scheduler, every HTTP request, every file write. Those are useful
        /// while developing the engine and are noise in the terminal: the terminal
        /// shows what the script printed, and engine failures that the user has to
        /// act on. Everything else is dropped here rather than filtered in the UI,
        /// so nothing downstream has to know which components are internal.
        /// </summary>
        static bool TryFormat(string line, out LogLevel level, out string message)
        {
            level = LogLevel.Info;
            message = "";

            var m = EngineLine.Match(line);
            if (!m.Success)
                return false;

            var severity = m.Groups[1].Value.ToUpperInvariant();
            var component = m.Groups[2].Value;
            var text = m.Groups[3].Value;

            if (component is "Print")
            {
                level = LogLevel.Info;
                message = text;
                return true;
            }

            if (component is "Warn")
            {
                level = LogLevel.Warning;
                message = text;
                return true;
            }

            // A failed compile or a rejected script is the user's problem, so
            // errors survive the filter. Informational engine chatter does not.
            if (severity is "ERROR")
            {
                level = LogLevel.Error;
                message = $"[{component}] {text}";
                return true;
            }

            return false;
        }
    }
}
