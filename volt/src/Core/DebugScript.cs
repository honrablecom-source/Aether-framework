namespace volt.Core
{
    /// <summary>
    /// The script the Debug button sends.
    ///
    /// It walks every script in the game, decompiles it with the engine's built-in
    /// decompiler (`decompile`, which parses Luau bytecode inside the client and needs
    /// no external service), and writes each result to the workspace as a .lua file.
    /// Names are flattened because writefile does not create directories.
    ///
    /// Everything is wrapped in pcall: a single unreadable script must not abort the
    /// sweep, and some instances raise on GetFullName.
    /// </summary>
    public static class DebugScript
    {
        public const string Source = """
local written, failed = 0, 0
for _, script in ipairs(getscripts()) do
    local named, path = pcall(function() return script:GetFullName() end)
    if named and type(path) == "string" then
        local ok, source = pcall(decompile, script)
        if ok and type(source) == "string" and #source > 0 then
            local flat = "decompiled_" .. string.gsub(path, "[^%w%._%-]", "_") .. ".lua"
            if pcall(writefile, flat, source) then
                written = written + 1
                print("[debug] " .. path .. " -> " .. flat .. " (" .. #source .. " bytes)")
            else
                failed = failed + 1
                print("[debug] " .. path .. " -> write failed")
            end
        else
            failed = failed + 1
            print("[debug] " .. path .. " -> " .. tostring(source))
        end
    end
end
print("[debug] done: written=" .. written .. " failed=" .. failed)
""";
    }
}
