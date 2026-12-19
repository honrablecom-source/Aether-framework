using System.IO;
using System.Text.Json;
using System.Text.RegularExpressions;

namespace volt.Core
{
    public sealed class LicenseKey
    {
        public string Key { get; set; } = "";
        public string Plan { get; set; } = "weekly";
        public DateTime Claimed { get; set; }
        public DateTime Expires { get; set; }
    }

    public sealed class AccountData
    {
        public string Username { get; set; } = "User";
        public string Email { get; set; } = "";
        public string Role { get; set; } = "User";
        public DateTime MemberSince { get; set; } = DateTime.Now;
        public List<LicenseKey> Keys { get; set; } = new();
        public DateTime? LastHwidReset { get; set; }
    }

    /// <summary>
    /// Local account store for the Account page. Keys are validated and recorded on this machine only;
    /// replace <see cref="ClaimAsync"/> with a call to your licensing server when you have one.
    /// </summary>
    public static partial class AccountService
    {
        public static readonly TimeSpan HwidCooldown = TimeSpan.FromHours(24);
        static readonly JsonSerializerOptions Json = new() { WriteIndented = true };

        public static AccountData Data { get; private set; } = new();
        public static event Action? Changed;

        [GeneratedRegex("^[A-Z0-9]{6,10}(-[A-Z0-9]{6,10}){3}$")]
        private static partial Regex KeyFormat();

        public static void Load()
        {
            try
            {
                if (File.Exists(AppPaths.AccountFile))
                {
                    Data = JsonSerializer.Deserialize<AccountData>(File.ReadAllText(AppPaths.AccountFile)) ?? new();
                    return;
                }
            }
            catch { }
            Data = new AccountData();
            Save();
        }

        public static void Save()
        {
            try
            {
                Directory.CreateDirectory(AppPaths.Root);
                File.WriteAllText(AppPaths.AccountFile, JsonSerializer.Serialize(Data, Json));
            }
            catch { }
        }

        public static bool IsActive => Ends is { } e && e > DateTime.Now;

        public static DateTime? Started =>
            Data.Keys.Count == 0 ? null : Data.Keys.Where(k => k.Expires > DateTime.Now).Select(k => k.Claimed).DefaultIfEmpty(Data.Keys.Max(k => k.Claimed)).Min();

        public static DateTime? Ends => Data.Keys.Count == 0 ? null : Data.Keys.Max(k => k.Expires);

        public static Task<(bool ok, string message)> ClaimAsync(string raw)
        {
            var key = raw.Trim().ToUpperInvariant();
            if (!KeyFormat().IsMatch(key))
                return Task.FromResult((false, "That doesn't look like a license key."));
            if (Data.Keys.Any(k => k.Key == key))
                return Task.FromResult((false, "This key is already claimed."));

            var now = DateTime.Now;
            var start = Ends is { } end && end > now ? end : now;
            Data.Keys.Add(new LicenseKey { Key = key, Plan = "weekly", Claimed = now, Expires = start.AddDays(7) });
            Save();
            Changed?.Invoke();
            return Task.FromResult((true, "Key claimed."));
        }

        public static DateTime HwidAvailableAt => (Data.LastHwidReset ?? DateTime.MinValue) + HwidCooldown;
        public static bool HwidOnCooldown => DateTime.Now < HwidAvailableAt;

        public static void ResetHwid()
        {
            if (HwidOnCooldown) return;
            Data.LastHwidReset = DateTime.Now;
            Save();
            Changed?.Invoke();
        }

        public static void SignOut()
        {
            try { File.Delete(AppPaths.AccountFile); } catch { }
            Data = new AccountData();
            Changed?.Invoke();
        }
    }
}
