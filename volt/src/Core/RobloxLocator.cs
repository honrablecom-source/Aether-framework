using System.IO;

namespace volt.Core
{
    /// <summary>Finds the Roblox player on disk (official installer, Bloxstrap or Fishstrap layouts).</summary>
    public static class RobloxLocator
    {
        const string Player = "RobloxPlayerBeta.exe";

        /// <summary>Default install roots, most common first.</summary>
        public static IEnumerable<string> KnownRoots()
        {
            var local = Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData);
            yield return Path.Combine(local, "Roblox");
            yield return Path.Combine(local, "Bloxstrap");
            yield return Path.Combine(local, "Fishstrap");
            var pf86 = Environment.GetFolderPath(Environment.SpecialFolder.ProgramFilesX86);
            if (!string.IsNullOrEmpty(pf86)) yield return Path.Combine(pf86, "Roblox");
            yield return Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.ProgramFiles), "Roblox");
        }

        /// <summary>The player executable inside <paramref name="folder"/>: the folder itself, or its newest Versions\* entry.</summary>
        public static string? FindPlayer(string? folder)
        {
            if (string.IsNullOrWhiteSpace(folder) || !Directory.Exists(folder)) return null;
            try
            {
                var direct = Path.Combine(folder, Player);
                if (File.Exists(direct)) return direct;
                var versions = Path.Combine(folder, "Versions");
                if (!Directory.Exists(versions)) versions = folder;
                return Directory.EnumerateDirectories(versions)
                    .Select(d => Path.Combine(d, Player))
                    .Where(File.Exists)
                    .OrderByDescending(File.GetLastWriteTimeUtc)
                    .FirstOrDefault();
            }
            catch { return null; }
        }

        public static string? AutoDetect()
        {
            foreach (var root in KnownRoots())
            {
                var exe = FindPlayer(root);
                if (exe != null) return exe;
            }
            return null;
        }
    }
}
