#define NOMINMAX
#include "app.h"
#include "executor.h"
#include "inject.h"
#include "offsets.h"
#include "TextEditor.h"

#include "imgui.h"
#include "imgui_internal.h"

#include <commdlg.h>
#include <tlhelp32.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <string>
#include <vector>

// Rayfield-derived skin: rounded solid cards on a near-black base, purple/indigo
// gradient primaries, pill navigation, switch controls. Geometry and palette are
// taken from the library's look, implemented directly on the ImGui draw list so
// the whole executor stays a single native window.
namespace {

const ImU32 kBase      = IM_COL32(9, 9, 13, 255);
const ImU32 kCard      = IM_COL32(18, 18, 25, 255);
const ImU32 kCard2     = IM_COL32(25, 25, 33, 255);
const ImU32 kCard3     = IM_COL32(33, 33, 43, 255);
const ImU32 kStroke    = IM_COL32(36, 36, 47, 255);
const ImU32 kStroke2   = IM_COL32(52, 52, 68, 255);
const ImU32 kText      = IM_COL32(236, 236, 245, 255);
const ImU32 kTextDim   = IM_COL32(152, 152, 175, 255);
const ImU32 kTextFaint = IM_COL32(104, 104, 126, 255);
const ImU32 kAccent    = IM_COL32(139, 92, 246, 255);
const ImU32 kAccentHi  = IM_COL32(167, 139, 250, 255);
const ImU32 kAccent2   = IM_COL32(99, 102, 241, 255);
const ImU32 kAccentDim = IM_COL32(139, 92, 246, 44);
const ImU32 kCyan      = IM_COL32(34, 211, 238, 255);
const ImU32 kGood      = IM_COL32(52, 211, 153, 255);
const ImU32 kBad       = IM_COL32(248, 113, 113, 255);
const ImU32 kWarn      = IM_COL32(251, 191, 36, 255);

constexpr float kPad      = 10.0f;
constexpr float kGap      = 10.0f;
constexpr float kHeader   = 56.0f;
constexpr float kToolbar  = 52.0f;
constexpr float kSidebar  = 216.0f;
constexpr float kTabStrip = 36.0f;
constexpr float kStatus   = 26.0f;
constexpr float kOutput   = 188.0f;
constexpr float kOutHead  = 36.0f;

const char* Ico(unsigned int cp) {
    static char buffer[8];
    std::memset(buffer, 0, sizeof(buffer));
    if (cp < 0x80) {
        buffer[0] = static_cast<char>(cp);
    } else if (cp < 0x800) {
        buffer[0] = static_cast<char>(0xC0 | (cp >> 6));
        buffer[1] = static_cast<char>(0x80 | (cp & 0x3F));
    } else {
        buffer[0] = static_cast<char>(0xE0 | (cp >> 12));
        buffer[1] = static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
        buffer[2] = static_cast<char>(0x80 | (cp & 0x3F));
    }
    return buffer;
}

enum : unsigned int {
    gPlay = 0xE768, gSave = 0xE74E, gOpen = 0xE8E5, gTrash = 0xE74D,
    gSearch = 0xE721, gClose = 0xE8BB, gMin = 0xE921, gChevron = 0xE70D,
    gDoc = 0xE8A5, gFolder = 0xE8B7, gBolt = 0xE945, gCode = 0xE943,
    gRefresh = 0xE72C, gAdd = 0xE710, gFilter = 0xE71C, gPlug = 0xE71B,
    gGear = 0xE713, gTerminal = 0xE756, gStack = 0xE81E,
};

struct ClientEntry {
    DWORD pid = 0;
    std::string label;
};

struct UiState {
    TextEditor editor;
    bool editorReady = false;
    char tabName[96] = "Script #1";
    char search[128] = "";
    char filter[128] = "";
    std::string filePath;
    std::string clientLabel = "All Clients";
    DWORD clientPid = 0;
    bool showOffsets = false;
    ScanReport lastScan;
    double startedAt = 0.0;
    int lineCount = 1;
};

UiState ui;

ImFont* fontUi = nullptr;
ImFont* fontBold = nullptr;
ImFont* fontMono = nullptr;

ImVec4 Col(ImU32 c) { return ImGui::ColorConvertU32ToFloat4(c); }

ImU32 Fade(ImU32 c, float alpha) {
    ImVec4 v = Col(c);
    v.w *= alpha;
    return ImGui::ColorConvertFloat4ToU32(v);
}

// ---- draw primitives -----------------------------------------------------

void Card(ImVec2 a, ImVec2 b, ImU32 fill = kCard, float round = 12.0f) {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(a, b, fill, round);
    dl->AddRect(a, b, kStroke, round);
}

bool SolidButton(const char* label, const ImVec2& size, ImU32 from, ImU32 to) {
    ImGui::PushID(label);
    const bool pressed = ImGui::InvisibleButton("##solid", size);
    const bool hovered = ImGui::IsItemHovered();
    const ImVec2 a = ImGui::GetItemRectMin();
    const ImVec2 b = ImGui::GetItemRectMax();
    ImDrawList* dl = ImGui::GetWindowDrawList();

    const ImU32 left = hovered ? Fade(from, 1.0f) : from;
    const ImU32 right = hovered ? Fade(to, 1.0f) : to;
    dl->AddRectFilledMultiColor(a, b, left, right, right, left);
    if (hovered) dl->AddRect(a, b, Fade(kText, 0.35f), 9.0f);

    const ImVec2 text = ImGui::CalcTextSize(label);
    dl->AddText(ImVec2(a.x + (size.x - text.x) * 0.5f, a.y + (size.y - text.y) * 0.5f),
                IM_COL32(12, 10, 20, 255), label);
    ImGui::PopID();
    return pressed;
}

bool SoftButton(const char* label, const ImVec2& size) {
    ImGui::PushID(label);
    const bool pressed = ImGui::InvisibleButton("##soft", size);
    const bool hovered = ImGui::IsItemHovered();
    const ImVec2 a = ImGui::GetItemRectMin();
    const ImVec2 b = ImGui::GetItemRectMax();
    ImDrawList* dl = ImGui::GetWindowDrawList();

    dl->AddRectFilled(a, b, hovered ? kCard3 : kCard2, 9.0f);
    dl->AddRect(a, b, hovered ? kStroke2 : kStroke, 9.0f);

    const ImVec2 text = ImGui::CalcTextSize(label);
    dl->AddText(ImVec2(a.x + (size.x - text.x) * 0.5f, a.y + (size.y - text.y) * 0.5f),
                hovered ? kText : kTextDim, label);
    ImGui::PopID();
    return pressed;
}

bool IconButton(const char* id, const char* glyph, const ImVec2& size) {
    ImGui::PushID(id);
    const bool pressed = ImGui::InvisibleButton("##icon", size);
    const bool hovered = ImGui::IsItemHovered();
    const ImVec2 a = ImGui::GetItemRectMin();
    ImDrawList* dl = ImGui::GetWindowDrawList();

    if (hovered) dl->AddRectFilled(a, ImVec2(a.x + size.x, a.y + size.y), kCard2, 8.0f);
    const ImVec2 text = ImGui::CalcTextSize(glyph);
    dl->AddText(ImVec2(a.x + (size.x - text.x) * 0.5f, a.y + (size.y - text.y) * 0.5f),
                hovered ? kText : kTextDim, glyph);
    ImGui::PopID();
    return pressed;
}

bool NavItem(const char* id, const char* icon, const char* label, bool active) {
    ImGui::PushID(id);
    const ImVec2 size(ImGui::GetContentRegionAvail().x, 40.0f);
    const bool pressed = ImGui::InvisibleButton("##nav", size);
    const bool hovered = ImGui::IsItemHovered();
    const ImVec2 a = ImGui::GetItemRectMin();
    ImDrawList* dl = ImGui::GetWindowDrawList();

    if (active)      dl->AddRectFilled(a, ImVec2(a.x + size.x, a.y + size.y), kAccentDim, 10.0f);
    else if (hovered) dl->AddRectFilled(a, ImVec2(a.x + size.x, a.y + size.y), kCard2, 10.0f);

    if (active) dl->AddRectFilled(ImVec2(a.x, a.y + 10.0f), ImVec2(a.x + 3.0f, a.y + size.y - 10.0f), kAccent, 2.0f);

    dl->AddText(ImVec2(a.x + 14.0f, a.y + (size.y - ImGui::GetTextLineHeight()) * 0.5f),
                active ? kAccentHi : kTextDim, icon);
    dl->AddText(ImVec2(a.x + 42.0f, a.y + (size.y - ImGui::GetTextLineHeight()) * 0.5f),
                active ? kText : kTextDim, label);
    ImGui::PopID();
    return pressed;
}

void Chip(const char* text, ImU32 textColor, ImU32 fill) {
    const ImVec2 pad(9.0f, 3.0f);
    const ImVec2 size = ImGui::CalcTextSize(text);
    const ImVec2 a = ImGui::GetCursorScreenPos();
    const ImVec2 b(a.x + size.x + pad.x * 2.0f, a.y + size.y + pad.y * 2.0f);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(a, b, fill, (b.y - a.y) * 0.5f);
    dl->AddText(ImVec2(a.x + pad.x, a.y + pad.y), textColor, text);
    ImGui::Dummy(ImVec2(b.x - a.x, b.y - a.y));
}

void StatusChip(const char* text, ImU32 color) {
    const ImVec2 pad(11.0f, 5.0f);
    const ImVec2 size = ImGui::CalcTextSize(text);
    const ImVec2 a = ImGui::GetCursorScreenPos();
    const ImVec2 b(a.x + size.x + pad.x * 2.0f + 12.0f, a.y + size.y + pad.y * 2.0f);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(a, b, kCard2, (b.y - a.y) * 0.5f);
    dl->AddRect(a, b, kStroke, (b.y - a.y) * 0.5f);
    dl->AddCircleFilled(ImVec2(a.x + pad.x, (a.y + b.y) * 0.5f), 3.5f, color);
    dl->AddText(ImVec2(a.x + pad.x + 11.0f, a.y + pad.y), kTextDim, text);
    ImGui::Dummy(ImVec2(b.x - a.x, b.y - a.y));
}

bool Toggle(const char* id, bool* value) {
    ImGui::PushID(id);
    const ImVec2 size(40.0f, 22.0f);
    const bool pressed = ImGui::InvisibleButton("##toggle", size);
    if (pressed) *value = !*value;

    const ImVec2 a = ImGui::GetItemRectMin();
    const ImVec2 b = ImGui::GetItemRectMax();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImU32 track = *value ? kAccent : kCard3;
    dl->AddRectFilled(a, b, track, size.y * 0.5f);
    const float knobX = *value ? b.x - size.y * 0.5f : a.x + size.y * 0.5f;
    dl->AddCircleFilled(ImVec2(knobX, (a.y + b.y) * 0.5f), size.y * 0.5f - 3.0f, IM_COL32(248, 248, 252, 255));
    ImGui::PopID();
    return pressed;
}

void SectionLabel(const char* text) {
    ImGui::PushStyleColor(ImGuiCol_Text, Col(kTextFaint));
    ImGui::TextUnformatted(text);
    ImGui::PopStyleColor();
}

void Divider() {
    const ImVec2 p = ImGui::GetCursorScreenPos();
    ImGui::GetWindowDrawList()->AddRectFilled(p, ImVec2(p.x + ImGui::GetContentRegionAvail().x, p.y + 1.0f), kStroke);
    ImGui::Dummy(ImVec2(0.0f, 8.0f));
}

// ---- data helpers --------------------------------------------------------

std::vector<ClientEntry> ListRobloxClients() {
    std::vector<ClientEntry> out;
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return out;
    PROCESSENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    if (Process32FirstW(snap, &entry)) {
        do {
            if (_wcsicmp(entry.szExeFile, L"RobloxPlayerBeta.exe") == 0) {
                ClientEntry client;
                client.pid = entry.th32ProcessID;
                client.label = "pid " + std::to_string(client.pid);
                out.push_back(client);
            }
        } while (Process32NextW(snap, &entry));
    }
    CloseHandle(snap);
    return out;
}

void SyncEditorToBuffer() {
    std::string text = ui.editor.GetText();
    if (text.size() >= sizeof(g.script)) text.resize(sizeof(g.script) - 1);
    std::memcpy(g.script, text.c_str(), text.size() + 1);
}

int CountLines(const std::string& text) {
    int lines = 1;
    for (char c : text) if (c == '\n') ++lines;
    return lines;
}

std::string Uptime() {
    const double seconds = (std::max)(0.0, ImGui::GetTime() - ui.startedAt);
    const int total = static_cast<int>(seconds);
    char buffer[48];
    if (total >= 3600) std::snprintf(buffer, sizeof(buffer), "%dh %02dm", total / 3600, (total % 3600) / 60);
    else std::snprintf(buffer, sizeof(buffer), "%dm %02ds", total / 60, total % 60);
    return buffer;
}

void LoadScriptFile(const std::filesystem::path& path) {
    FILE* handle = nullptr;
    if (_wfopen_s(&handle, path.wstring().c_str(), L"rb") != 0 || !handle) return;
    std::string text;
    char chunk[4096];
    size_t read = 0;
    while ((read = fread(chunk, 1, sizeof(chunk), handle)) > 0) text.append(chunk, read);
    fclose(handle);

    ui.editor.SetText(text);
    ui.lineCount = CountLines(text);
    ui.filePath = path.string();
    const std::string name = path.filename().string();
    std::snprintf(ui.tabName, sizeof(ui.tabName), "%s", name.c_str());
    Log(1, "opened " + path.string());
}

void ApplyEditorTheme() {
    TextEditor::Palette palette = TextEditor::GetDarkPalette();
    auto set = [&palette](TextEditor::PaletteIndex index, ImU32 color) {
        palette[static_cast<int>(index)] = color;
    };
    set(TextEditor::PaletteIndex::Background, IM_COL32(16, 16, 22, 255));
    set(TextEditor::PaletteIndex::Default, IM_COL32(228, 228, 240, 255));
    set(TextEditor::PaletteIndex::LineNumber, IM_COL32(66, 66, 86, 255));
    set(TextEditor::PaletteIndex::CurrentLineFill, IM_COL32(23, 23, 32, 255));
    set(TextEditor::PaletteIndex::CurrentLineFillInactive, IM_COL32(20, 20, 28, 255));
    set(TextEditor::PaletteIndex::CurrentLineEdge, IM_COL32(41, 41, 56, 255));
    set(TextEditor::PaletteIndex::Selection, IM_COL32(76, 58, 148, 170));
    set(TextEditor::PaletteIndex::Cursor, IM_COL32(167, 139, 250, 255));
    set(TextEditor::PaletteIndex::Keyword, IM_COL32(186, 148, 255, 255));
    set(TextEditor::PaletteIndex::Number, IM_COL32(244, 196, 138, 255));
    set(TextEditor::PaletteIndex::String, IM_COL32(148, 220, 176, 255));
    set(TextEditor::PaletteIndex::Comment, IM_COL32(98, 98, 122, 255));
    set(TextEditor::PaletteIndex::Preprocessor, IM_COL32(164, 164, 186, 255));
    set(TextEditor::PaletteIndex::Identifier, IM_COL32(228, 228, 240, 255));
    set(TextEditor::PaletteIndex::KnownIdentifier, IM_COL32(122, 190, 232, 255));
    set(TextEditor::PaletteIndex::Punctuation, IM_COL32(158, 158, 180, 255));
    ui.editor.SetPalette(palette);
}

TextEditor::LanguageDefinition MakeLuaLanguage() {
    TextEditor::LanguageDefinition lang;
    lang.mCaseSensitive = true;
    lang.mAutoIndentation = true;
    lang.mSingleLineComment = "--";
    lang.mCommentStart = "--[[";
    lang.mCommentEnd = "]]";

    static const char* keywords[] = {
        "and", "break", "do", "else", "elseif", "end", "false", "for", "function",
        "if", "in", "local", "nil", "not", "or", "repeat", "return", "then", "true",
        "until", "while", "continue", "export", "type"
    };
    for (const char* word : keywords) lang.mKeywords.insert(word);

    static const char* builtins[] = {
        "game", "workspace", "script", "Enum", "Instance", "Vector2", "Vector3",
        "CFrame", "Color3", "UDim", "UDim2", "Ray", "Rect", "BrickColor",
        "NumberRange", "NumberSequence", "ColorSequence", "TweenInfo", "Faces",
        "Axes", "Random", "DateTime", "task", "wait", "spawn", "delay", "print",
        "warn", "error", "assert", "pcall", "xpcall", "select", "pairs", "ipairs",
        "next", "tostring", "tonumber", "type", "typeof", "unpack", "rawget",
        "rawset", "rawequal", "setmetatable", "getmetatable", "string", "table",
        "math", "os", "coroutine", "utf8", "bit32", "buffer", "require", "tick",
        "time", "getfenv", "setfenv", "loadstring", "load", "getgenv"
    };
    for (const char* word : builtins) {
        TextEditor::Identifier id;
        lang.mIdentifiers.insert(std::make_pair(std::string(word), id));
    }
    return lang;
}

// ---- header --------------------------------------------------------------

const char* phaseLabel();

void DrawHeader(float width) {
    ImDrawList* dl = ImGui::GetWindowDrawList();

    // Window is borderless; the header doubles as the caption. Only drag when no
    // control under the cursor owns the click.
    if (ImGui::IsWindowHovered() && ImGui::IsMouseDown(0) && !ImGui::IsAnyItemHovered()) {
        ReleaseCapture();
        SendMessage(GetActiveWindow(), WM_NCLBUTTONDOWN, HTCAPTION, 0);
    }

    // logo mark
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    const ImVec2 a(origin.x + 2.0f, origin.y + (kHeader - 30.0f) * 0.5f);
    const ImVec2 b(a.x + 30.0f, a.y + 30.0f);
    dl->AddRectFilledMultiColor(a, b, kAccentHi, kAccent, kAccent2, kAccent2);
    const ImVec2 glyph = ImGui::CalcTextSize(Ico(gBolt));
    dl->AddText(ImVec2(a.x + (30.0f - glyph.x) * 0.5f, a.y + (30.0f - glyph.y) * 0.5f),
                IM_COL32(14, 12, 22, 255), Ico(gBolt));

    ImGui::SetCursorScreenPos(ImVec2(b.x + 10.0f, origin.y + (kHeader - ImGui::GetTextLineHeight()) * 0.5f + 1.0f));
    if (fontBold) ImGui::PushFont(fontBold);
    ImGui::TextUnformatted("Aether");
    if (fontBold) ImGui::PopFont();

    ImGui::SameLine(0.0f, 8.0f);
    ImGui::SetCursorPosY(ImGui::GetCursorPosY() + 1.0f);
    Chip("v1.0", Fade(kAccentHi, 1.0f), kAccentDim);

    ImGui::SameLine(0.0f, 10.0f);
    ImGui::SetCursorPosY(ImGui::GetCursorPosY() + 2.0f);
    const bool online = g.moduleOnline.load();
    const int phase = g.phase.load();
    const char* status = online ? "attached" : (phase == 1 ? "attaching" : "idle");
    const ImU32 statusColor = online ? kGood : (phase == 1 ? kWarn : kTextFaint);
    StatusChip(status, statusColor);

    // window controls
    ImGui::SetCursorScreenPos(ImVec2(origin.x + width - 84.0f, origin.y + (kHeader - 30.0f) * 0.5f));
    if (IconButton("min", Ico(gMin), ImVec2(38.0f, 30.0f))) ShowWindow(GetActiveWindow(), SW_MINIMIZE);
    ImGui::SameLine(0.0f, 4.0f);
    if (IconButton("close", Ico(gClose), ImVec2(38.0f, 30.0f))) PostQuitMessage(0);
}

// ---- toolbar -------------------------------------------------------------

void DrawToolbar(float width) {
    const float rowY = 4.0f;
    ImGui::SetCursorPos(ImVec2(0.0f, rowY));

    ImGui::PushStyleColor(ImGuiCol_FrameBg, Col(kCard2));
    ImGui::BeginChild("##scope", ImVec2(112.0f, 32.0f), true, ImGuiWindowFlags_NoScrollbar);
    ImGui::SetCursorPos(ImVec2(12.0f, 7.0f));
    ImGui::PushStyleColor(ImGuiCol_Text, Col(kTextDim));
    ImGui::TextUnformatted("Local");
    ImGui::PopStyleColor();
    ImGui::SetCursorPos(ImVec2(78.0f, 9.0f));
    ImGui::PushStyleColor(ImGuiCol_Text, Col(kTextFaint));
    ImGui::TextUnformatted(Ico(gChevron));
    ImGui::PopStyleColor();
    if (ImGui::IsWindowHovered() && ImGui::IsMouseClicked(0)) ImGui::OpenPopup("##scopemenu");
    ImGui::EndChild();
    ImGui::PopStyleColor();

    if (ImGui::BeginPopup("##scopemenu")) {
        ImGui::TextDisabled("execution scope");
        ImGui::Separator();
        if (ImGui::MenuItem("Local player")) {}
        if (ImGui::MenuItem("All clients")) {}
        ImGui::EndPopup();
    }

    ImGui::SameLine(0.0f, 8.0f);
    ImGui::SetCursorPosY(rowY);
    if (SoftButton(ui.clientLabel.c_str(), ImVec2(116.0f, 32.0f))) ImGui::OpenPopup("##clients");
    if (ImGui::BeginPopup("##clients")) {
        const auto clients = ListRobloxClients();
        if (clients.empty()) ImGui::TextDisabled("no client running");
        for (const auto& client : clients) {
            if (ImGui::MenuItem(client.label.c_str(), nullptr, ui.clientPid == client.pid)) {
                ui.clientPid = client.pid;
                ui.clientLabel = client.label;
            }
        }
        if (!clients.empty()) {
            ImGui::Separator();
            if (ImGui::MenuItem("All Clients", nullptr, ui.clientPid == 0)) {
                ui.clientPid = 0;
                ui.clientLabel = "All Clients";
            }
        }
        ImGui::EndPopup();
    }

    ImGui::SameLine(0.0f, 14.0f);
    ImGui::SetCursorPosY(rowY);
    if (SolidButton("Run", ImVec2(92.0f, 32.0f), kAccent, kAccent2)) {
        SyncEditorToBuffer();
        StartExecute();
    }

    ImGui::SameLine(0.0f, 6.0f);
    ImGui::SetCursorPosY(rowY);
    if (SoftButton("Clear", ImVec2(76.0f, 32.0f))) {
        ui.editor.SetText("");
        ui.lineCount = 1;
    }

    ImGui::SameLine(0.0f, 6.0f);
    ImGui::SetCursorPosY(rowY);
    if (SoftButton("Open", ImVec2(76.0f, 32.0f))) {
        wchar_t file[MAX_PATH]{};
        OPENFILENAMEW ofn{};
        ofn.lStructSize = sizeof(ofn);
        ofn.lpstrFilter = L"Luau scripts\0*.lua;*.luau;*.txt\0All files\0*.*\0";
        ofn.lpstrFile = file;
        ofn.nMaxFile = MAX_PATH;
        ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST;
        if (GetOpenFileNameW(&ofn)) LoadScriptFile(std::filesystem::path(file));
    }

    ImGui::SameLine(0.0f, 6.0f);
    ImGui::SetCursorPosY(rowY);
    if (SoftButton("Save", ImVec2(72.0f, 32.0f))) {
        wchar_t file[MAX_PATH]{};
        OPENFILENAMEW ofn{};
        ofn.lStructSize = sizeof(ofn);
        ofn.lpstrFilter = L"Luau scripts\0*.lua\0All files\0*.*\0";
        ofn.lpstrFile = file;
        ofn.nMaxFile = MAX_PATH;
        ofn.lpstrDefExt = L"lua";
        ofn.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST;
        if (GetSaveFileNameW(&ofn)) {
            FILE* handle = nullptr;
            if (_wfopen_s(&handle, file, L"wb") == 0 && handle) {
                const std::string text = ui.editor.GetText();
                fwrite(text.data(), 1, text.size(), handle);
                fclose(handle);
                Log(1, "saved " + Narrow(file));
            }
        }
    }

    ImGui::SameLine(0.0f, 6.0f);
    ImGui::SetCursorPosY(rowY);
    if (SoftButton("Offsets", ImVec2(86.0f, 32.0f))) ui.showOffsets = true;

    // right cluster
    const std::string uptime = Uptime();
    const float timerWidth = ImGui::CalcTextSize(uptime.c_str()).x;
    ImGui::SetCursorPos(ImVec2(width - timerWidth - 236.0f, 15.0f));
    ImGui::PushStyleColor(ImGuiCol_Text, Col(kTextFaint));
    ImGui::TextUnformatted(uptime.c_str());
    ImGui::PopStyleColor();

    ImGui::SetCursorPos(ImVec2(width - 226.0f, rowY));
    if (IconButton("probe", Ico(gRefresh), ImVec2(34.0f, 32.0f))) ProbeTimer();

    ImGui::SameLine(0.0f, 6.0f);
    ImGui::SetCursorPosY(rowY);
    const char* attachLabel = phaseLabel();
    if (SolidButton(attachLabel, ImVec2(112.0f, 32.0f), kAccent, kAccent2)) {
        if (g.phase.load() != 1) StartInject();
    }
}

const char* phaseLabel() {
    if (g.phase.load() == 1) return "Attaching";
    if (g.moduleOnline.load()) return "Re-attach";
    return "Attach";
}

// ---- sidebar -------------------------------------------------------------

void DrawSidebar(float height) {
    ImGui::SetCursorPos(ImVec2(0.0f, 0.0f));

    // search
    ImGui::PushStyleColor(ImGuiCol_FrameBg, Col(kCard2));
    ImGui::PushStyleColor(ImGuiCol_FrameBgHovered, Col(kCard3));
    ImGui::PushStyleColor(ImGuiCol_FrameBgActive, Col(kCard3));
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(32.0f, 8.0f));
    ImGui::SetNextItemWidth(-1.0f);
    ImGui::InputTextWithHint("##search", "Search scripts", ui.search, sizeof(ui.search));
    ImGui::PopStyleVar();
    ImGui::PopStyleColor(3);
    const ImVec2 fieldPos = ImGui::GetItemRectMin();
    ImGui::GetWindowDrawList()->AddText(ImVec2(fieldPos.x + 11.0f, fieldPos.y + 7.0f), kTextFaint, Ico(gSearch));

    ImGui::Dummy(ImVec2(0.0f, 10.0f));

    if (NavItem("scripts", Ico(gCode), "Scripts", true)) {}
    if (NavItem("workspace", Ico(gFolder), "Workspace", false)) {}
    if (NavItem("autoexec", Ico(gBolt), "AutoExecute", false)) {}
    if (NavItem("console", Ico(gTerminal), "Console", false)) {}

    ImGui::Dummy(ImVec2(0.0f, 12.0f));
    SectionLabel("LOCAL SCRIPTS");
    ImGui::Dummy(ImVec2(0.0f, 2.0f));

    std::vector<std::string> files;
    std::error_code ec;
    for (const auto& entry : std::filesystem::directory_iterator(ScriptsDir(), ec)) {
        if (!entry.is_regular_file()) continue;
        const auto ext = entry.path().extension().string();
        if (ext == ".lua" || ext == ".luau" || ext == ".txt")
            files.push_back(entry.path().filename().string());
    }
    std::sort(files.begin(), files.end());

    std::string query(ui.search);
    std::transform(query.begin(), query.end(), query.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });

    ImGui::PushStyleColor(ImGuiCol_ScrollbarBg, Col(kCard));
    ImGui::PushStyleColor(ImGuiCol_ScrollbarGrab, Col(kStroke2));
    ImGui::BeginChild("##filelist", ImVec2(-1.0f, height - 210.0f), false, ImGuiWindowFlags_NoBackground);

    int shown = 0;
    for (const auto& name : files) {
        std::string lowered = name;
        std::transform(lowered.begin(), lowered.end(), lowered.begin(),
                       [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        if (!query.empty() && lowered.find(query) == std::string::npos) continue;
        ++shown;

        ImGui::PushID(name.c_str());
        const bool pressed = ImGui::InvisibleButton("##file", ImVec2(-1.0f, 30.0f));
        const bool hovered = ImGui::IsItemHovered();
        const ImVec2 a = ImGui::GetItemRectMin();
        ImDrawList* dl = ImGui::GetWindowDrawList();
        if (hovered) dl->AddRectFilled(a, ImVec2(a.x + ImGui::GetContentRegionAvail().x, a.y + 30.0f), kCard2, 8.0f);
        dl->AddText(ImVec2(a.x + 10.0f, a.y + 6.0f), kTextFaint, Ico(gDoc));
        dl->AddText(ImVec2(a.x + 32.0f, a.y + 6.0f), kTextDim, name.c_str());
        ImGui::PopID();

        if (pressed) LoadScriptFile(ScriptsDir() / name);
    }

    if (shown == 0) {
        ImGui::Dummy(ImVec2(0.0f, 8.0f));
        ImGui::PushStyleColor(ImGuiCol_Text, Col(kTextFaint));
        ImGui::TextUnformatted(query.empty() ? "No local scripts" : "No matches");
        ImGui::PopStyleColor();
    }

    ImGui::EndChild();
    ImGui::PopStyleColor(2);

    ImGui::PushStyleColor(ImGuiCol_Text, Col(kTextFaint));
    ImGui::Text("%d scripts", static_cast<int>(files.size()));
    ImGui::PopStyleColor();
}

// ---- editor + output -----------------------------------------------------

void DrawEditor(float height) {
    // tab strip
    const ImVec2 stripPos = ImGui::GetCursorScreenPos();
    ImGui::GetWindowDrawList()->AddRectFilled(stripPos,
        ImVec2(stripPos.x + ImGui::GetContentRegionAvail().x, stripPos.y + kTabStrip), kCard);

    ImGui::SetCursorPos(ImVec2(6.0f, 5.0f));
    ImGui::PushStyleColor(ImGuiCol_ChildBg, Col(kCard3));
    ImGui::BeginChild("##tab", ImVec2(150.0f, 26.0f), false, ImGuiWindowFlags_NoScrollbar);
    ImGui::SetCursorPos(ImVec2(10.0f, 5.0f));
    ImGui::PushStyleColor(ImGuiCol_Text, Col(kText));
    ImGui::TextUnformatted(ui.tabName);
    ImGui::PopStyleColor();
    ImGui::SetCursorPos(ImVec2(126.0f, 3.0f));
    if (IconButton("closetab", Ico(gClose), ImVec2(20.0f, 20.0f))) {
        ui.editor.SetText("");
        ui.lineCount = 1;
        std::snprintf(ui.tabName, sizeof(ui.tabName), "Script #1");
        ui.filePath.clear();
    }
    ImGui::EndChild();
    ImGui::PopStyleColor();

    ImGui::SameLine(0.0f, 4.0f);
    ImGui::SetCursorPosY(6.0f);
    if (IconButton("newtab", Ico(gAdd), ImVec2(24.0f, 24.0f))) {
        ui.editor.SetText("");
        ui.lineCount = 1;
        std::snprintf(ui.tabName, sizeof(ui.tabName), "Script #1");
        ui.filePath.clear();
    }

    const float editorHeight = height - kTabStrip - kStatus;
    ImGui::SetCursorPos(ImVec2(0.0f, kTabStrip));
    ui.editor.Render("##code", ImVec2(ImGui::GetContentRegionAvail().x, editorHeight > 0.0f ? editorHeight : 0.0f), false);

    const auto cursor = ui.editor.GetCursorPosition();
    ImGui::SetCursorPos(ImVec2(12.0f, height - kStatus + 5.0f));
    ImGui::PushStyleColor(ImGuiCol_Text, Col(kTextFaint));
    ImGui::Text("Ln %d, Col %d", cursor.mLine + 1, cursor.mColumn + 1);
    ImGui::SameLine(0.0f, 16.0f);
    ImGui::TextUnformatted("Luau");
    ImGui::SameLine(0.0f, 16.0f);
    ImGui::Text("%d lines", ui.lineCount);
    const char* hint = "Ctrl+Enter to run";
    ImGui::SameLine(ImGui::GetContentRegionAvail().x - ImGui::CalcTextSize(hint).x - 4.0f);
    ImGui::TextUnformatted(hint);
    ImGui::PopStyleColor();
}

void DrawOutput(float height) {
    std::vector<std::pair<int, std::string>> lines;
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        lines = g_logs;
    }

    // header
    ImGui::SetCursorPos(ImVec2(14.0f, 9.0f));
    ImGui::PushStyleColor(ImGuiCol_Text, Col(kText));
    ImGui::TextUnformatted("Output");
    ImGui::PopStyleColor();
    ImGui::SameLine(0.0f, 8.0f);
    ImGui::SetCursorPosY(ImGui::GetCursorPosY() + 2.0f);
    Chip(std::to_string(lines.size()).c_str(), kTextDim, kCard2);

    ImGui::SetCursorPos(ImVec2(ImGui::GetContentRegionAvail().x - 30.0f, 7.0f));
    if (IconButton("clearout", Ico(gTrash), ImVec2(24.0f, 22.0f))) {
        std::lock_guard<std::mutex> lock(g_mutex);
        g_logs.clear();
    }

    const ImVec2 headPos = ImGui::GetCursorScreenPos();
    ImGui::GetWindowDrawList()->AddRectFilled(ImVec2(0.0f, headPos.y), ImVec2(headPos.x + 2000.0f, headPos.y + 1.0f), kStroke);
    ImGui::SetCursorPos(ImVec2(10.0f, kOutHead + 6.0f));

    ImGui::PushStyleColor(ImGuiCol_ScrollbarBg, Col(kCard));
    ImGui::PushStyleColor(ImGuiCol_ScrollbarGrab, Col(kStroke2));
    ImGui::BeginChild("##lines", ImVec2(-1.0f, height - kOutHead - 44.0f), false, ImGuiWindowFlags_HorizontalScrollbar);

    std::string query(ui.filter);
    std::transform(query.begin(), query.end(), query.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });

    int rendered = 0;
    for (const auto& entry : lines) {
        if (!query.empty()) {
            std::string lowered = entry.second;
            std::transform(lowered.begin(), lowered.end(), lowered.begin(),
                           [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            if (lowered.find(query) == std::string::npos) continue;
        }
        const ImU32 color = entry.first == 2 ? kBad : entry.first == 1 ? kGood : kTextDim;
        ImGui::PushStyleColor(ImGuiCol_Text, Col(color));
        ImGui::TextUnformatted(entry.second.c_str());
        ImGui::PopStyleColor();
        ++rendered;
    }
    if (rendered == 0) {
        const char* empty = "No client output yet";
        const ImVec2 size = ImGui::CalcTextSize(empty);
        const ImVec2 area = ImGui::GetContentRegionAvail();
        ImGui::SetCursorPos(ImVec2((area.x - size.x) * 0.5f, (area.y - size.y) * 0.5f));
        ImGui::PushStyleColor(ImGuiCol_Text, Col(kTextFaint));
        ImGui::TextUnformatted(empty);
        ImGui::PopStyleColor();
    }
    ImGui::EndChild();
    ImGui::PopStyleColor(2);

    // filter field
    ImGui::SetCursorPos(ImVec2(10.0f, height - 34.0f));
    ImGui::PushStyleColor(ImGuiCol_FrameBg, Col(kCard2));
    ImGui::PushStyleColor(ImGuiCol_FrameBgHovered, Col(kCard3));
    ImGui::PushStyleColor(ImGuiCol_FrameBgActive, Col(kCard3));
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(30.0f, 7.0f));
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - 4.0f);
    ImGui::InputTextWithHint("##filter", "Filter output", ui.filter, sizeof(ui.filter));
    ImGui::PopStyleVar();
    ImGui::PopStyleColor(3);
    const ImVec2 filterPos = ImGui::GetItemRectMin();
    ImGui::GetWindowDrawList()->AddText(ImVec2(filterPos.x + 10.0f, filterPos.y + 6.0f), kTextFaint, Ico(gFilter));
}

// ---- offsets modal -------------------------------------------------------

void DrawOffsetsModal() {
    if (ui.showOffsets) {
        ImGui::OpenPopup("Offsets");
        ui.showOffsets = false;
    }
    ImGui::SetNextWindowSize(ImVec2(520.0f, 380.0f), ImGuiCond_Appearing);
    if (!ImGui::BeginPopupModal("Offsets", nullptr, ImGuiWindowFlags_NoResize)) return;

    const OffsetSet& set = CurrentOffsets();
    ImGui::Text("client  %s", set.clientVersion.empty() ? "unknown" : set.clientVersion.c_str());
    ImGui::TextDisabled("%d entries in offsets.json", static_cast<int>(set.entries.size()));
    ImGui::Separator();

    if (SolidButton("Scan client", ImVec2(118.0f, 30.0f), kAccent, kAccent2)) {
        ui.lastScan = ScanClientOffsets();
        Log(ui.lastScan.ok ? 1 : 2, ui.lastScan.message);
    }
    ImGui::SameLine();
    if (SoftButton("Reload", ImVec2(88.0f, 30.0f))) RefreshOffsetsCache();
    ImGui::SameLine();
    if (SoftButton("Close", ImVec2(88.0f, 30.0f))) ImGui::CloseCurrentPopup();

    if (!ui.lastScan.message.empty()) {
        ImGui::Spacing();
        ImGui::TextWrapped("%s", ui.lastScan.message.c_str());
    }
    if (!ui.lastScan.missingNames.empty()) {
        ImGui::Spacing();
        ImGui::TextDisabled("unresolved");
        ImGui::BeginChild("##missing", ImVec2(484.0f, 150.0f), true);
        for (const auto& name : ui.lastScan.missingNames) ImGui::TextDisabled("%s", name.c_str());
        ImGui::EndChild();
    }
    ImGui::EndPopup();
}

} // namespace

// ---- style ---------------------------------------------------------------

void SetupStyle() {
    ImGuiStyle& style = ImGui::GetStyle();
    style.WindowRounding = 0.0f;
    style.ChildRounding = 12.0f;
    style.FrameRounding = 8.0f;
    style.PopupRounding = 12.0f;
    style.ScrollbarRounding = 8.0f;
    style.GrabRounding = 6.0f;
    style.WindowPadding = ImVec2(0.0f, 0.0f);
    style.FramePadding = ImVec2(10.0f, 6.0f);
    style.ItemSpacing = ImVec2(8.0f, 6.0f);
    style.ItemInnerSpacing = ImVec2(6.0f, 4.0f);
    style.ScrollbarSize = 9.0f;
    style.WindowBorderSize = 0.0f;
    style.ChildBorderSize = 1.0f;
    style.PopupBorderSize = 1.0f;
    style.FrameBorderSize = 0.0f;
    style.DisabledAlpha = 0.45f;

    ImVec4* c = style.Colors;
    c[ImGuiCol_WindowBg]             = Col(kBase);
    c[ImGuiCol_ChildBg]              = Col(kCard);
    c[ImGuiCol_PopupBg]              = Col(kCard2);
    c[ImGuiCol_Border]               = Col(kStroke);
    c[ImGuiCol_Text]                 = Col(kText);
    c[ImGuiCol_TextDisabled]         = Col(kTextDim);
    c[ImGuiCol_FrameBg]              = Col(kCard2);
    c[ImGuiCol_FrameBgHovered]       = Col(kCard3);
    c[ImGuiCol_FrameBgActive]        = Col(kStroke2);
    c[ImGuiCol_Button]               = Col(kCard2);
    c[ImGuiCol_ButtonHovered]        = Col(kCard3);
    c[ImGuiCol_ButtonActive]         = Col(kStroke2);
    c[ImGuiCol_Header]               = Col(kCard2);
    c[ImGuiCol_HeaderHovered]        = Col(kCard3);
    c[ImGuiCol_HeaderActive]         = Col(kCard3);
    c[ImGuiCol_Separator]            = Col(kStroke);
    c[ImGuiCol_ScrollbarBg]          = Col(kCard);
    c[ImGuiCol_ScrollbarGrab]        = Col(kStroke2);
    c[ImGuiCol_ScrollbarGrabHovered] = Col(kTextFaint);
    c[ImGuiCol_CheckMark]            = Col(kAccent);
    c[ImGuiCol_SliderGrab]           = Col(kAccent);
    c[ImGuiCol_ResizeGrip]           = Col(IM_COL32(0, 0, 0, 0));
    c[ImGuiCol_TextSelectedBg]       = Col(IM_COL32(109, 74, 200, 120));
    c[ImGuiCol_NavHighlight]         = Col(kAccent);

    ImGuiIO& io = ImGui::GetIO();

    auto addFont = [&io](const char* path, float size, const ImWchar* ranges) -> ImFont* {
        if (GetFileAttributesA(path) == INVALID_FILE_ATTRIBUTES) return nullptr;
        ImFontConfig cfg;
        cfg.OversampleH = 2;
        cfg.OversampleV = 1;
        cfg.PixelSnapH = true;
        return io.Fonts->AddFontFromFileTTF(path, size, &cfg, ranges);
    };

    static ImVector<ImWchar> ranges;
    ImFontGlyphRangesBuilder builder;
    builder.AddRanges(io.Fonts->GetGlyphRangesDefault());
    builder.AddRanges(io.Fonts->GetGlyphRangesCyrillic());
    builder.BuildRanges(&ranges);

    fontUi = addFont("C:\\Windows\\Fonts\\segoeui.ttf", 16.0f, ranges.Data);

    // MergeMode attaches to the most recently added font, so each icon merge must
    // follow the font it belongs to. Deferring them all to the end put the glyphs
    // in the mono font and left the UI font drawing .notdef boxes.
    static const ImWchar iconRanges[] = { 0xE000, 0xF8FF, 0 };
    auto mergeIcons = [&io](float size) {
        if (GetFileAttributesA("C:\\Windows\\Fonts\\segmdl2.ttf") == INVALID_FILE_ATTRIBUTES) return;
        ImFontConfig icons;
        icons.MergeMode = true;
        icons.PixelSnapH = true;
        icons.GlyphMinAdvanceX = size;
        icons.GlyphOffset = ImVec2(0.0f, 0.0f);
        io.Fonts->AddFontFromFileTTF("C:\\Windows\\Fonts\\segmdl2.ttf", size, &icons, iconRanges);
    };

    mergeIcons(16.0f);

    fontBold = addFont("C:\\Windows\\Fonts\\segoeuib.ttf", 17.0f, ranges.Data);
    mergeIcons(17.0f);

    fontMono = addFont("C:\\Windows\\Fonts\\consola.ttf", 15.0f, ranges.Data);

    if (!fontUi) fontUi = io.Fonts->AddFontDefault();

    io.FontDefault = fontUi;
}

void DrawUI() {
    if (!ui.editorReady) {
        ui.editorReady = true;
        ui.startedAt = ImGui::GetTime();
        ui.editor.SetLanguageDefinition(MakeLuaLanguage());
        ApplyEditorTheme();
        ui.editor.SetText(g.script);
        ui.lineCount = CountLines(g.script);
    }
    ui.lineCount = CountLines(ui.editor.GetText());

    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(viewport->Pos);
    ImGui::SetNextWindowSize(viewport->Size);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(kPad, kPad));

    const ImGuiWindowFlags flags = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
                                   ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoCollapse |
                                   ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse |
                                   ImGuiWindowFlags_NoBringToFrontOnFocus;

    ImGui::Begin("##aether", nullptr, flags);

    const float width = ImGui::GetContentRegionAvail().x;
    const float height = ImGui::GetContentRegionAvail().y;
    const ImVec2 origin = ImGui::GetCursorScreenPos();

    const float bodyTop = kHeader + kGap + kToolbar + kGap;
    const float bodyHeight = height - bodyTop;
    const float leftWidth = kSidebar;
    const float rightWidth = width - leftWidth - kGap;
    const float editorHeight = bodyHeight - kOutput - kGap;

    // header card
    ImGui::SetCursorScreenPos(origin);
    ImGui::PushStyleColor(ImGuiCol_ChildBg, Col(kCard));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(14.0f, 0.0f));
    ImGui::BeginChild("##header", ImVec2(width, kHeader), ImGuiChildFlags_Borders,
                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    DrawHeader(width - 28.0f);
    ImGui::EndChild();
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();

    // toolbar card
    ImGui::SetCursorScreenPos(ImVec2(origin.x, origin.y + kHeader + kGap));
    ImGui::PushStyleColor(ImGuiCol_ChildBg, Col(kCard));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(14.0f, 0.0f));
    ImGui::BeginChild("##toolbar", ImVec2(width, kToolbar), ImGuiChildFlags_Borders,
                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    DrawToolbar(width - 28.0f);
    ImGui::EndChild();
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();

    // sidebar card
    ImGui::SetCursorScreenPos(ImVec2(origin.x, origin.y + bodyTop));
    ImGui::PushStyleColor(ImGuiCol_ChildBg, Col(kCard));
    ImGui::BeginChild("##sidebar", ImVec2(leftWidth, bodyHeight), ImGuiChildFlags_Borders,
                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    DrawSidebar(bodyHeight);
    ImGui::EndChild();
    ImGui::PopStyleColor();

    // editor card
    ImGui::SetCursorScreenPos(ImVec2(origin.x + leftWidth + kGap, origin.y + bodyTop));
    ImGui::PushStyleColor(ImGuiCol_ChildBg, Col(kCard));
    ImGui::BeginChild("##editor", ImVec2(rightWidth, editorHeight), ImGuiChildFlags_Borders,
                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    DrawEditor(editorHeight - 24.0f);
    ImGui::EndChild();
    ImGui::PopStyleColor();

    // output card
    ImGui::SetCursorScreenPos(ImVec2(origin.x + leftWidth + kGap, origin.y + bodyTop + editorHeight + kGap));
    ImGui::PushStyleColor(ImGuiCol_ChildBg, Col(kCard));
    ImGui::BeginChild("##output", ImVec2(rightWidth, kOutput), ImGuiChildFlags_Borders,
                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    DrawOutput(kOutput - 24.0f);
    ImGui::EndChild();
    ImGui::PopStyleColor();

    DrawOffsetsModal();

    ImGui::End();
    ImGui::PopStyleVar();
}
