using System.Text.RegularExpressions;

namespace volt.Core
{
    /// <summary>
    /// The repairs the Debugger applies before it asks the client to compile.
    ///
    /// Every rule here targets an artifact the decompiler is known to emit, not a
    /// guess about the script's intent: unwrapping a global lookup that the emitter
    /// writes as a table index, dropping a declaration it emits unconditionally,
    /// and splitting a local list that Luau will reject past its register limit.
    /// Rules are applied in order and each one that changes something is reported,
    /// so the user can see what was touched.
    /// </summary>
    public static class SourceRepair
    {
        // Luau caps a function at 200 local registers; leave a margin because the
        // compiler allocates temporaries of its own.
        const int LocalsPerDeclaration = 180;

        static readonly Regex GlobalLookup = new(
            @"getfenv\(\)\[\s*""([A-Za-z_][A-Za-z0-9_]*)""\s*\]",
            RegexOptions.Compiled);

        static readonly Regex UnusedResults = new(
            @"^[ \t]*local results[ \t]*\r?\n",
            RegexOptions.Compiled | RegexOptions.Multiline);

        static readonly Regex LocalList = new(
            @"^(?<indent>[ \t]*)local (?<names>[A-Za-z_][A-Za-z0-9_]*(?:\s*,\s*[A-Za-z_][A-Za-z0-9_]*)+)[ \t]*$",
            RegexOptions.Compiled | RegexOptions.Multiline);

        public static string Repair(string source, out List<string> notes)
        {
            var applied = new List<string>();
            var text = source;

            var globals = GlobalLookup.Replace(text, m => m.Groups[1].Value);
            if (!ReferenceEquals(globals, text) && globals != text)
            {
                applied.Add("unwrapped getfenv() global lookups");
                text = globals;
            }

            var withoutResults = UnusedResults.Replace(text, "");
            if (withoutResults != text)
            {
                applied.Add("dropped the unused 'local results' declarations");
                text = withoutResults;
            }

            var split = LocalList.Replace(text, m => SplitLocalList(m, applied));
            text = split;

            if (!text.EndsWith('\n'))
                text += "\n";

            notes = applied;
            return text;
        }

        static string SplitLocalList(Match match, List<string> notes)
        {
            var indent = match.Groups["indent"].Value;
            var names = match.Groups["names"].Value
                .Split(',', StringSplitOptions.TrimEntries | StringSplitOptions.RemoveEmptyEntries);

            if (names.Length <= LocalsPerDeclaration)
                return match.Value;

            notes.Add($"split a {names.Length}-name local declaration");

            var lines = new List<string>();
            for (int start = 0; start < names.Length; start += LocalsPerDeclaration)
            {
                var slice = names[start..Math.Min(start + LocalsPerDeclaration, names.Length)];
                lines.Add($"{indent}local {string.Join(", ", slice)}");
            }
            return string.Join("\n", lines);
        }
    }
}
