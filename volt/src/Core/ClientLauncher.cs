using System.Diagnostics;
using System.IO;
using System.Runtime.InteropServices;
using System.Text;

namespace volt.Core
{
    /// <summary>
    /// Brings the client up in one action: patch the installed copy, start it, inject
    /// the engine.
    ///
    /// The patch is a protector swap — FemExec's RobloxPlayerBeta.dll replaces the
    /// stock one inside a version folder, with the original kept beside it as .orig.
    /// The build is pinned to the atlas the engine was compiled against; a different
    /// client version loads and run but every offset the engine uses lands in the
    /// wrong place, so the version folder is chosen explicitly rather than "newest".
    /// </summary>
    public static class ClientLauncher
    {
        /// <summary>The client version the engine's offsets were compiled against.</summary>
        public const string AtlasVersion = "version-a6be0dc9d0dd480e";

        const int ProcessAllAccess = 0x1F0FFF;
        const int MemCommit = 0x1000;
        const int MemReserve = 0x2000;
        const int MemRelease = 0x8000;
        const int PageReadWrite = 0x04;
        const uint Infinite = 0xFFFFFFFF;

        public static string? LastError { get; private set; }

        /// <summary>The version folder the last successful launch used.</summary>
        public static string? LastFolder { get; private set; }

        [DllImport("kernel32", SetLastError = true, CharSet = CharSet.Unicode)]
        static extern IntPtr OpenProcess(int access, bool inherit, int pid);

        [DllImport("kernel32", SetLastError = true)]
        static extern IntPtr VirtualAllocEx(IntPtr process, IntPtr address, UIntPtr size, int allocationType, int protect);

        [DllImport("kernel32", SetLastError = true)]
        static extern bool VirtualFreeEx(IntPtr process, IntPtr address, UIntPtr size, int freeType);

        [DllImport("kernel32", SetLastError = true)]
        static extern bool WriteProcessMemory(IntPtr process, IntPtr address, byte[] buffer, UIntPtr size, out UIntPtr written);

        [DllImport("kernel32", SetLastError = true, CharSet = CharSet.Unicode)]
        static extern IntPtr GetModuleHandleW(string name);

        [DllImport("kernel32", SetLastError = true, CharSet = CharSet.Ansi)]
        static extern IntPtr GetProcAddress(IntPtr module, string name);

        [DllImport("kernel32", SetLastError = true)]
        static extern IntPtr CreateRemoteThread(IntPtr process, IntPtr attributes, UIntPtr stackSize,
            IntPtr start, IntPtr parameter, uint flags, out uint threadId);

        [DllImport("kernel32", SetLastError = true)]
        static extern uint WaitForSingleObject(IntPtr handle, uint milliseconds);

        [DllImport("kernel32", SetLastError = true)]
        static extern bool GetExitCodeThread(IntPtr thread, out IntPtr exitCode);

        [DllImport("kernel32", SetLastError = true)]
        static extern bool CloseHandle(IntPtr handle);

        public static string RuntimeDir => Path.Combine(AppContext.BaseDirectory, "runtime");

        public static string PatchedDll => Path.Combine(RuntimeDir, "RobloxPlayerBeta.dll");

        public static string EngineDll => Path.Combine(RuntimeDir, "Module.dll");

        /// <summary>True when both binaries the launcher needs are present.</summary>
        public static bool Ready => File.Exists(PatchedDll) && File.Exists(EngineDll);

        public static async Task<bool> LaunchAsync(Action<string>? log = null)
        {
            LastError = null;
            try
            {
                return await Task.Run(() => Launch(log ?? (_ => { })));
            }
            catch (Exception ex)
            {
                LastError = ex.Message;
                log?.Invoke("failed: " + ex.Message);
                return false;
            }
        }

        static bool Launch(Action<string> log)
        {
            if (!File.Exists(PatchedDll)) { LastError = "missing patch: " + PatchedDll; return false; }
            if (!File.Exists(EngineDll)) { LastError = "missing engine: " + EngineDll; return false; }

            var folder = ResolveVersionFolder();
            if (folder is null)
            {
                LastError = "no Roblox version folder found under %LOCALAPPDATA%\\Roblox\\Versions";
                return false;
            }

            var exe = Path.Combine(folder, "RobloxPlayerBeta.exe");
            var dll = Path.Combine(folder, "RobloxPlayerBeta.dll");
            if (!File.Exists(exe)) { LastError = "client exe missing: " + exe; return false; }

            log($"client folder {Path.GetFileName(folder)}");
            LastFolder = folder;

            KillClients(log);
            InstallPatch(dll, log);

            log("launching client");
            var start = Process.Start(new ProcessStartInfo(exe) { WorkingDirectory = folder });
            if (start is null) { LastError = "client did not start"; return false; }

            // The client needs its protector in place before the engine can be loaded;
            // injecting into a process that is still initialising leaves the module with
            // no data model to attach to.
            var deadline = DateTime.UtcNow.AddSeconds(30);
            while (DateTime.UtcNow < deadline)
            {
                Thread.Sleep(500);
                start.Refresh();
                if (start.HasExited)
                {
                    LastError = $"client exited during boot (0x{start.ExitCode:X8})";
                    return false;
                }
                if (start.MainWindowHandle != IntPtr.Zero && start.WorkingSet64 > 400L * 1024 * 1024)
                    break;
            }

            log($"client pid {start.Id}");
            if (!Inject(start.Id, EngineDll, out var reason))
            {
                LastError = "injection failed: " + reason;
                return false;
            }

            log("engine injected");
            return true;
        }

        static string? ResolveVersionFolder()
        {
            var root = Path.Combine(
                Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData),
                "Roblox", "Versions");

            if (!Directory.Exists(root))
                return null;

            var folders = Directory.GetDirectories(root)
                .Where(d => File.Exists(Path.Combine(d, "RobloxPlayerBeta.exe")))
                .ToList();

            // Pinned build first: offsets are compiled into the engine.
            var pinned = folders.FirstOrDefault(d =>
                string.Equals(Path.GetFileName(d), AtlasVersion, StringComparison.OrdinalIgnoreCase));
            if (pinned is not null)
                return pinned;

            // Otherwise whichever folder already carries our patch, then the newest.
            var patched = folders.FirstOrDefault(d =>
            {
                var orig = Path.Combine(d, "RobloxPlayerBeta.dll.orig");
                return File.Exists(orig);
            });
            if (patched is not null)
                return patched;

            return folders
                .OrderByDescending(d => Directory.GetLastWriteTimeUtc(d))
                .FirstOrDefault();
        }

        static void KillClients(Action<string> log)
        {
            var running = Process.GetProcessesByName("RobloxPlayerBeta");
            foreach (var process in running)
            {
                try
                {
                    process.Kill();
                    log($"stopped running client {process.Id}");
                }
                catch { }
            }
            if (running.Length > 0)
                Thread.Sleep(2000);
        }

        static void InstallPatch(string target, Action<string> log)
        {
            var wanted = new FileInfo(PatchedDll).Length;
            var current = File.Exists(target) ? new FileInfo(target).Length : -1;
            if (current == wanted)
            {
                log("patch already installed");
                return;
            }

            var backup = target + ".orig";
            if (!File.Exists(backup))
            {
                File.Copy(target, backup);
                log("stock dll saved as RobloxPlayerBeta.dll.orig");
            }

            File.Copy(PatchedDll, target, true);
            log("patch installed");
        }

        static bool Inject(int pid, string dllPath, out string reason)
        {
            reason = "";
            var process = OpenProcess(ProcessAllAccess, false, pid);
            if (process == IntPtr.Zero) { reason = $"OpenProcess {Marshal.GetLastWin32Error()}"; return false; }

            IntPtr remote = IntPtr.Zero;
            try
            {
                var bytes = Encoding.Unicode.GetBytes(dllPath + "\0");
                remote = VirtualAllocEx(process, IntPtr.Zero, (UIntPtr)bytes.Length, MemCommit | MemReserve, PageReadWrite);
                if (remote == IntPtr.Zero) { reason = $"VirtualAllocEx {Marshal.GetLastWin32Error()}"; return false; }

                if (!WriteProcessMemory(process, remote, bytes, (UIntPtr)bytes.Length, out var written) ||
                    written.ToUInt64() != (ulong)bytes.Length)
                {
                    reason = $"WriteProcessMemory {Marshal.GetLastWin32Error()}";
                    return false;
                }

                var kernel32 = GetModuleHandleW("kernel32.dll");
                var loadLibrary = GetProcAddress(kernel32, "LoadLibraryW");
                if (loadLibrary == IntPtr.Zero) { reason = "LoadLibraryW not resolved"; return false; }

                var thread = CreateRemoteThread(process, IntPtr.Zero, UIntPtr.Zero, loadLibrary, remote, 0, out _);
                if (thread == IntPtr.Zero) { reason = $"CreateRemoteThread {Marshal.GetLastWin32Error()}"; return false; }

                try
                {
                    if (WaitForSingleObject(thread, 15000) != 0)
                    {
                        reason = "injection thread did not finish";
                        return false;
                    }

                    if (!GetExitCodeThread(thread, out var module) || module == IntPtr.Zero)
                    {
                        reason = "LoadLibraryW returned NULL inside the client";
                        return false;
                    }
                }
                finally
                {
                    CloseHandle(thread);
                }

                return true;
            }
            finally
            {
                if (remote != IntPtr.Zero)
                    VirtualFreeEx(process, remote, UIntPtr.Zero, MemRelease);
                CloseHandle(process);
            }
        }
    }
}
