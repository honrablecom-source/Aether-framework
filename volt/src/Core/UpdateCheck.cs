using System.IO;

namespace volt.Core
{
    /// <summary>
    /// What Roblox is installed versus what this build of Aether is compiled for.
    ///
    /// The engine's offsets are compile-time constants. Launching a client build they
    /// were not compiled against does not crash — every offset simply lands on the wrong
    /// data, which reads as "connected, nothing works". So the comparison is surfaced
    /// rather than papered over.
    /// </summary>
    public readonly record struct BuildState(
        string Pinned,
        bool PinnedInstalled,
        string? Newest,
        bool NewestIsPinned)
    {
        public string Describe()
        {
            if (!PinnedInstalled)
                return $"Roblox version {Pinned} is not installed (newest is {Newest ?? "none"}). "
                     + "Reinstall that build or retarget the offsets.";

            if (!NewestIsPinned)
                return $"Roblox is on {Newest}; Aether is pinned to {Pinned}. "
                     + "The pinned build is the one it runs correctly.";

            return $"Roblox {Pinned} — matches the compiled offsets.";
        }
    }

    public static class UpdateCheck
    {
        public static BuildState Current()
        {
            var root = Path.Combine(
                Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData),
                "Roblox", "Versions");

            var pinned = ClientLauncher.AtlasVersion;
            if (!Directory.Exists(root))
                return new BuildState(pinned, false, null, false);

            var folders = Directory.GetDirectories(root)
                .Where(d => File.Exists(Path.Combine(d, "RobloxPlayerBeta.exe")))
                .Select(Path.GetFileName)
                .Where(n => n is not null)
                .Select(n => n!)
                .ToList();

            var newest = folders
                .OrderByDescending(n => Directory.GetLastWriteTimeUtc(Path.Combine(root, n)))
                .FirstOrDefault();

            return new BuildState(
                pinned,
                folders.Contains(pinned, StringComparer.OrdinalIgnoreCase),
                newest,
                string.Equals(newest, pinned, StringComparison.OrdinalIgnoreCase));
        }
    }
}
