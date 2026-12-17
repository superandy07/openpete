/* launcher_mods.cpp - the launcher's mod switches (contract in
 * launcher_mods.h): the mods folder's scan, enabled.txt's read and rewrite,
 * and the panel drawn with the launcher's shape pass and imgui. */
#include "launcher_mods.h"

#include "launcher_internal.h"
#include "launcher_shapes.h"
#include "launcher_sky.h"

#include "imgui.h"

#include "openpete_atomic_file.h"
#include "openpete_env_rows.h"
#include "openpete_log.h"
#include "openpete_mods.h"
#include "openpete_paths.h"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <system_error>
#include <vector>

namespace fs = std::filesystem;

namespace {

/* The panel in the 640x448 layout space, below the title (the picker's box). */
constexpr float kPanelX0 = 80.0f, kPanelX1 = 560.0f, kPanelY0 = 132.0f, kPanelY1 = 416.0f;
constexpr float kPadX = 18.0f, kPadY = 12.0f;
constexpr float kHeadSize = 9.0f;    /* the header's text size, layout px as ProggyClean */
constexpr float kRowSize = 12.0f;    /* a row's text size */
constexpr float kRowH = 20.0f;       /* a row's pitch */
constexpr float kSwitchW = 44.0f;    /* the switch column's width */
constexpr float kGamesW = 110.0f;     /* the games column's width, at the right */
constexpr float kListTop = kPanelY0 + kPadY + 34.0f;
constexpr int kRowsShown = (int)((kPanelY1 - kPadY - kListTop) / kRowH);

constexpr ImU32 kText = IM_COL32(235, 230, 245, 255);
constexpr ImU32 kSel = IM_COL32(240, 138, 30, 255);
constexpr ImU32 kDim = IM_COL32(190, 175, 225, 255);
constexpr ImU32 kOn = IM_COL32(96, 200, 110, 255);
constexpr ImU32 kOff = IM_COL32(150, 140, 165, 255);

/* One installed mod. */
struct Mod {
    std::string id;
    std::string name;    /* [mod] name, else the id */
    std::string games;   /* "Spyro 1", "Spyro 2, 3", "All games", or "" */
    bool on = false;
};

struct Panel {
    bool open = false;
    std::string dir;              /* the mods folder */
    bool have_list = false;       /* enabled.txt exists */
    bool overridden = false;      /* --mods or OPENPETE_MODS replaces enabled.txt this launch */
    std::vector<Mod> mods;
    int sel = 0;                  /* rows: the mods, then the folder row */
    int top = 0;
    std::string note;             /* the last write's failure, shown in the header */
    const openpete_options_t* opts = nullptr;
};
Panel pn;

/** @brief Trim spaces and tabs from both ends.
 *
 * @param s The text.
 * @return The trimmed text. */
std::string trim(const std::string& s) {
    size_t a = 0, b = s.size();
    while (a < b && (s[a] == ' ' || s[a] == '\t' || s[a] == '\r')) a++;
    while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\r')) b--;
    return s.substr(a, b - a);
}

/** @brief Return the id a commented enabled.txt line names: the text after its '#' and blanks, when that is one word.
 *
 * @param line The trimmed line, starting with '#'.
 * @return The id, or "" for a prose comment. */
std::string commented_id(const std::string& line) {
    const std::string rest = trim(line.substr(1));
    if (rest.empty() || rest.find_first_of(" \t") != std::string::npos) return "";
    return rest;
}

/** @brief Read a manifest's [mod] name and game from its text.
 *
 * A plain line scan: `name = "..."` and `game = "..."` or `game = [...]`
 * inside the [mod] table.
 * @param path The mod.toml.
 * @param m The mod, its name and games filled. */
void read_manifest(const fs::path& path, Mod& m) {
    std::ifstream in(path);
    std::string line;
    bool in_mod = false;
    bool s1 = false, s2 = false, s3 = false;
    while (std::getline(in, line)) {
        const std::string t = trim(line);
        if (t.empty() || t[0] == '#') continue;
        if (t[0] == '[') {
            in_mod = t == "[mod]";
            continue;
        }
        if (!in_mod) continue;
        const size_t eq = t.find('=');
        if (eq == std::string::npos) continue;
        const std::string key = trim(t.substr(0, eq)), val = trim(t.substr(eq + 1));
        if (key == "name" && val.size() >= 2 && val[0] == '"') {
            const size_t end = val.find('"', 1);
            if (end != std::string::npos && end > 1) m.name = val.substr(1, end - 1);
        } else if (key == "game") {
            s1 = val.find("spyro-1") != std::string::npos;
            s2 = val.find("spyro-2") != std::string::npos;
            s3 = val.find("spyro-3") != std::string::npos;
        }
    }
    if (s1 && s2 && s3) m.games = "All games";
    else {
        std::string n;
        if (s1) n += "1";
        if (s2) n += n.empty() ? "2" : ", 2";
        if (s3) n += n.empty() ? "3" : ", 3";
        m.games = n.empty() ? "" : "Spyro " + n;
    }
}

/** @brief Resolve the mods folder as the loader does: --mods-dir, OPENPETE_MODS_DIR, else the data location.
 *
 * @param opts The options, or NULL.
 * @return The folder, or "" when none resolves. */
std::string mods_dir(const openpete_options_t* opts) {
    const char* src = opts && opts->mods_dir ? opts->mods_dir : op_envrow_get("OPENPETE_MODS_DIR");
    if (src && *src) return src;
    char buf[4096];
    if (openpete_paths_data_dir("mods", buf, sizeof buf, 0) != 0) return "";
    return buf;
}

/** @brief Read enabled.txt's lines, or none when it is missing.
 *
 * @param lines Receives the lines, without their line ends.
 * @return true when the file exists. */
bool read_enabled(std::vector<std::string>& lines) {
    lines.clear();
    std::ifstream in(fs::path(pn.dir) / "enabled.txt");
    if (!in) return false;
    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        lines.push_back(line);
    }
    return true;
}

/** @brief Scan the mods folder and enabled.txt into the panel's rows.
 *
 * A mod is a folder holding mod.toml, or a .zip (its manifest read from
 * .unpacked/<id>/ once unpacked); hidden entries are left out. The mods are
 * sorted by name. */
void scan() {
    pn.mods.clear();
    std::error_code ec;
    std::vector<std::string> seen;
    fs::directory_iterator it(pn.dir, fs::directory_options::skip_permission_denied, ec);
    for (; !ec && it != fs::directory_iterator(); it.increment(ec)) {
        const std::string fname = it->path().filename().string();
        if (fname.empty() || fname[0] == '.') continue;
        std::error_code e2;
        Mod m;
        fs::path manifest;
        if (it->is_directory(e2)) {
            manifest = it->path() / "mod.toml";
            if (!fs::is_regular_file(manifest, e2)) continue;
            m.id = fname;
        } else if (fname.size() > 4 && it->is_regular_file(e2)) {
            std::string ext = fname.substr(fname.size() - 4);
            for (char& c : ext) c = (char)std::tolower((unsigned char)c);
            if (ext != ".zip") continue;
            m.id = fname.substr(0, fname.size() - 4);
            manifest = fs::path(pn.dir) / ".unpacked" / m.id / "mod.toml";
        } else {
            continue;
        }
        if (std::find(seen.begin(), seen.end(), m.id) != seen.end()) continue;   /* the folder wins over a zip */
        seen.push_back(m.id);
        if (fs::is_regular_file(manifest, e2)) read_manifest(manifest, m);
        if (m.name.empty()) m.name = m.id;
        pn.mods.push_back(m);
    }
    std::sort(pn.mods.begin(), pn.mods.end(), [](const Mod& a, const Mod& b) {
        return std::lexicographical_compare(a.name.begin(), a.name.end(), b.name.begin(), b.name.end(),
                                            [](char x, char y) {
                                                return std::tolower((unsigned char)x) < std::tolower((unsigned char)y);
                                            });
    });
    std::vector<std::string> lines;
    pn.have_list = read_enabled(lines);
    for (Mod& m : pn.mods) {
        m.on = !pn.have_list;
        for (const std::string& l : lines)
            if (trim(l) == m.id) m.on = true;
    }
    int on = 0;
    for (const Mod& m : pn.mods) on += m.on;
    OPL_INFO_F("launcher", "mods panel: %zu mods in %s, %d on (%s)", pn.mods.size(), pn.dir.c_str(), on,
               pn.have_list ? "enabled.txt" : "no enabled.txt: every mod loads");
}

/** @brief Switch one mod on or off by rewriting enabled.txt, then rescan.
 *
 * Off turns the mod's lines into "# id"; on removes the "#" from its first
 * commented line, or adds its id at the end. Without an enabled.txt, one is
 * written listing every installed mod in the panel's order, the switched
 * mod's line as asked.
 * @param i The mod's row.
 * @param on The new state. */
void set(int i, bool on) {
    if (i < 0 || (size_t)i >= pn.mods.size()) return;
    const std::string id = pn.mods[(size_t)i].id;
    if (pn.mods[(size_t)i].on == on) return;
    std::vector<std::string> lines;
    if (!read_enabled(lines)) {
        lines.push_back("# Mods that load, one id per line; \"#\" switches one off.");
        for (const Mod& m : pn.mods) lines.push_back(m.id == id && !on ? "# " + m.id : m.id);
    } else if (on) {
        bool done = false;
        for (std::string& l : lines) {
            const std::string t = trim(l);
            if (!done && !t.empty() && t[0] == '#' && commented_id(t) == id) {
                l = id;
                done = true;
            }
        }
        if (!done) lines.push_back(id);
    } else {
        for (std::string& l : lines)
            if (trim(l) == id) l = "# " + id;
    }
    std::string text;
    for (const std::string& l : lines) text += l + "\n";
    std::error_code ec;
    fs::create_directories(pn.dir, ec);
    const std::string path = (fs::path(pn.dir) / "enabled.txt").string();
    if (op_atomic_write_file(path.c_str(), text.data(), text.size()) != 0) {
        OPL_WARN_F("launcher", "mods panel: could not write %s", path.c_str());
        pn.note = "Could not save enabled.txt";
        return;
    }
    pn.note.clear();
    OPL_INFO_F("launcher", "mods panel: %s switched %s in %s", id.c_str(), on ? "on" : "off", path.c_str());
    const int keep = pn.sel, keep_top = pn.top;
    scan();
    pn.sel = keep;
    pn.top = keep_top;
}

/** @brief Move the selection by rows, clamped to the list (the mods and the folder row), and scroll so it shows.
 *
 * @param d The rows to move; negative moves up. */
void move(int d) {
    const int n = (int)pn.mods.size() + 1;
    pn.sel = std::clamp(pn.sel + d, 0, n - 1);
    if (pn.sel < pn.top) pn.top = pn.sel;
    if (pn.sel >= pn.top + kRowsShown) pn.top = pn.sel - kRowsShown + 1;
}

/** @brief Activate the selected row: switch its mod, or open the mods folder from the last row. */
void activate() {
    if (pn.sel == (int)pn.mods.size()) {
        OPL_INFO_F("launcher", "%s", "mods panel: open folder");
        (void)openpete_mods_open_folder(pn.opts);
        return;
    }
    if (pn.sel >= 0 && (size_t)pn.sel < pn.mods.size()) set(pn.sel, !pn.mods[(size_t)pn.sel].on);
}

/** @brief Shorten a line with "..." at its end to fit a width at the current font.
 *
 * @param text The line.
 * @param width The width in window pixels.
 * @return The line, shortened when it does not fit. */
std::string fit(const std::string& text, float width) {
    if (ImGui::CalcTextSize(text.c_str()).x <= width) return text;
    std::string t = text;
    while (!t.empty()) {
        size_t n = t.size() - 1;
        while (n > 0 && (((unsigned char)t[n]) & 0xC0) == 0x80) n--;
        t.erase(n);
        if (ImGui::CalcTextSize((t + "...").c_str()).x <= width) return t + "...";
    }
    return "...";
}

}  // namespace

void launcher_mods_open(const openpete_options_t* opts) {
    pn.opts = opts;
    pn.dir = mods_dir(opts);
    pn.overridden = (opts && opts->mods_enabled) || op_envrow_get("OPENPETE_MODS") != nullptr;
    pn.note.clear();
    if (!pn.open) {
        pn.sel = 0;
        pn.top = 0;
    }
    pn.open = true;
    OPL_INFO_F("launcher", "mods panel: open%s", pn.overridden ? " (--mods or OPENPETE_MODS overrides enabled.txt)" : "");
    scan();
    move(0);
}

bool launcher_mods_shown(void) { return pn.open; }

void launcher_mods_command(launcher_mods_cmd c) {
    if (!pn.open) return;
    switch (c) {
        case LAUNCHER_MODS_UP: move(-1); break;
        case LAUNCHER_MODS_DOWN: move(1); break;
        case LAUNCHER_MODS_ACTIVATE: activate(); break;
        case LAUNCHER_MODS_ON: set(pn.sel, true); break;
        case LAUNCHER_MODS_OFF: set(pn.sel, false); break;
        case LAUNCHER_MODS_CLOSE:
            pn.open = false;
            OPL_INFO_F("launcher", "%s", "mods panel: closed");
            break;
    }
}

void launcher_mods_draw(float scale, float ox, float oy) {
    if (!pn.open) return;
    const ImVec2 a(ox + kPanelX0 * scale, oy + kPanelY0 * scale), b(ox + kPanelX1 * scale, oy + kPanelY1 * scale);
    launcher_shape_panel("mods.panel", a, b, scale, kChipAlpha * launcher_sky_cover());
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float x = a.x + kPadX * scale, x_end = b.x - kPadX * scale;
    ImGui::PushClipRect(ImVec2(x, a.y), ImVec2(x_end, b.y), true);

    /* The header: what the panel does, and why a switch may not apply. */
    launcher_push_body_font(kHeadSize * scale);
    const char* line1 = "Enter, A or Cross switches a mod on or off. Esc, B or Circle closes.";
    std::string line2 = "Changes apply the next time a game starts.";
    if (pn.overridden) line2 = "--mods is set, so this launch ignores these switches.";
    if (!pn.note.empty()) line2 = pn.note;
    const ImVec2 h0(x, a.y + kPadY * scale);
    dl->AddText(h0, ImGui::GetColorU32(kDim), fit(line1, x_end - x).c_str());
    const ImVec2 h1(x, h0.y + ImGui::GetFontSize() + 4.0f * scale);
    dl->AddText(h1, ImGui::GetColorU32(pn.note.empty() && !pn.overridden ? kDim : kSel),
                fit(line2, x_end - x).c_str());
    launcher_manifest_item("mods.header", "text", h0.x, h0.y, x_end, h1.y + ImGui::GetFontSize());
    ImGui::PopFont();

    launcher_push_body_font(kRowSize * scale);
    const int n = (int)pn.mods.size() + 1;
    const float row_w = x_end - x;
    int clicked = -1;
    for (int i = 0; i < kRowsShown && pn.top + i < n; i++) {
        const int r = pn.top + i;
        const ImVec2 ra(x, oy + (kListTop + (float)i * kRowH) * scale);
        ImGui::SetCursorScreenPos(ra);
        const std::string bid = "##mods.row." + std::to_string(i);
        if (ImGui::InvisibleButton(bid.c_str(), ImVec2(std::max(1.0f, row_w), kRowH * scale))) clicked = r;
        if (ImGui::IsItemHovered()) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
        const float ty = ra.y + (kRowH * scale - ImGui::GetFontSize()) * 0.5f;
        const ImU32 col = r == pn.sel ? kSel : kText;
        const std::string rid = "mods.row." + std::to_string(i);
        if (r == (int)pn.mods.size()) {
            const char* t = pn.mods.empty() ? "No mods installed. Open the mods folder" : "Open the mods folder";
            dl->AddText(ImVec2(x, ty), ImGui::GetColorU32(col), t);
            const ImVec2 ts = ImGui::CalcTextSize(t);
            launcher_manifest_item(rid.c_str(), "text", x, ty, x + ts.x, ty + ts.y);
            continue;
        }
        const Mod& m = pn.mods[(size_t)r];
        dl->AddText(ImVec2(x, ty), ImGui::GetColorU32(m.on ? kOn : kOff), m.on ? "ON" : "OFF");
        const float nx = x + kSwitchW * scale, gx = x_end - kGamesW * scale;
        const std::string name = fit(m.name, gx - nx - 8.0f * scale);
        dl->AddText(ImVec2(nx, ty), ImGui::GetColorU32(col), name.c_str());
        if (!m.games.empty()) {
            const float gw = ImGui::CalcTextSize(m.games.c_str()).x;
            dl->AddText(ImVec2(x_end - gw, ty), ImGui::GetColorU32(kDim), m.games.c_str());
        }
        launcher_manifest_item(rid.c_str(), "text", x, ty, x_end, ty + ImGui::GetFontSize());
    }
    ImGui::PopFont();
    ImGui::PopClipRect();

    const ImGuiIO& io = ImGui::GetIO();
    if (clicked >= 0) {
        pn.sel = clicked;
        OPL_INFO_F("launcher", "mods panel: row %d clicked", clicked);
        activate();
    } else if (ImGui::IsMouseClicked(ImGuiMouseButton_Left) && !ImGui::IsMouseHoveringRect(a, b)) {
        launcher_mods_command(LAUNCHER_MODS_CLOSE);
    } else if (io.MouseWheel != 0.0f && ImGui::IsMouseHoveringRect(a, b)) {
        move(io.MouseWheel > 0.0f ? -1 : 1);
    }
}
