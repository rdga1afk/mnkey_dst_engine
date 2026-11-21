#include <monkey_dust/io/kenshi_dir.h>
#include <monkey_dust/platform/md_log.h>

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <fstream>
#include <filesystem>
#include <iterator>
#include <set>
#include <vector>

namespace md {

namespace {
bool Exists(const std::string& path) { std::error_code ec; return std::filesystem::exists(path, ec); }

bool IsKenshi(const std::string& dir) { return Exists(dir + "/data/gamedata.base"); }

std::string Home() { const char* h = std::getenv("HOME"); return h ? h : ""; }

std::string ReadAll(const std::string& path) {
    std::ifstream f(path);
    return std::string((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
}

std::string Trim(std::string s) { while (!s.empty() && std::isspace((unsigned char)s.back())) s.pop_back(); size_t a = 0; while (a < s.size() && std::isspace((unsigned char)s[a])) ++a; return s.substr(a); }
} // namespace

std::vector<std::string> FindSteamKenshi(const std::string& home) {
    // Steam roots: native (two usual places) and the Flatpak Steam
    const char* roots[] = { "/.steam/steam", "/.local/share/Steam", "/.var/app/com.valvesoftware.Steam/.local/share/Steam", "/.var/app/com.valvesoftware.Steam/.steam/steam" };
    std::vector<std::string> libs, found;
    auto add_lib = [&](const std::string& l) { if (std::find(libs.begin(), libs.end(), l) == libs.end()) libs.push_back(l); };
    for (const char* r : roots) {
        const std::string root = home + r;
        if (!Exists(root)) continue;
        add_lib(root);
        // libraryfolders.vdf lists the other library folders: lines like   "path"		"/mnt/games/SteamLibrary"
        const std::string vdf = ReadAll(root + "/steamapps/libraryfolders.vdf");
        size_t pos = 0;
        while ((pos = vdf.find("\"path\"", pos)) != std::string::npos) {
            pos += 6;
            const size_t a = vdf.find('"', pos), b = a == std::string::npos ? a : vdf.find('"', a + 1);
            if (b == std::string::npos) break;
            add_lib(vdf.substr(a + 1, b - a - 1));
            pos = b + 1;
        }
    }
    for (const std::string& l : libs) {
        const std::string k = l + "/steamapps/common/Kenshi";
        if (IsKenshi(k) && std::find(found.begin(), found.end(), k) == found.end()) found.push_back(k);
    }
    return found;
}

bool SaveKenshiDir(const std::string& dir, const std::string& home) {
    if (!IsKenshi(dir)) return false;
    std::error_code ec;
    std::filesystem::create_directories(home + "/.config/monkeydust", ec);
    std::ofstream f(home + "/.config/monkeydust/kenshi_dir", std::ios::trunc);
    if (!f) return false;
    f << dir << "\n";
    return (bool)f;
}

std::string SavedKenshiDir(const std::string& home) {
    std::string saved = Trim(ReadAll(home + "/.config/monkeydust/kenshi_dir"));
    if (saved.empty()) {   // saved under the old name (monkey_dust) before 23.10: take it over once, then only the new file counts
        saved = Trim(ReadAll(home + "/.config/monkey_dust/kenshi_dir"));
        if (!saved.empty() && IsKenshi(saved)) SaveKenshiDir(saved, home);
    }
    return !saved.empty() && IsKenshi(saved) ? saved : std::string();
}

bool IsKenshiFolder(const std::string& dir) { return IsKenshi(dir); }

std::string KenshiVersionWarning(const std::string& dir) {
    const char* kSupported = "1.0.68";
    std::string v = ReadAll(dir + "/currentVersion.txt");
    while (!v.empty() && (v.back() == '\n' || v.back() == '\r' || v.back() == ' ')) v.pop_back();
    if (v.find(kSupported) != std::string::npos) return "";
    if (v.empty()) return std::string("The version of the Kenshi install is unknown (no currentVersion.txt); only Kenshi ") + kSupported + " is supported.";
    return "This Kenshi install is \"" + v + "\"; only Kenshi " + kSupported + " is supported. The game starts anyway, but data and shaders may not match.";
}

namespace {
uint64_t Fnv64File(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return 0;
    uint64_t h = 1469598103934665603ull;
    static char buf[1 << 20];
    while (f.read(buf, sizeof buf) || f.gcount() > 0) {
        for (std::streamsize i = 0; i < f.gcount(); ++i) h = (h ^ (uint8_t)buf[i]) * 1099511628211ull;
        if (f.eof()) break;
    }
    return h;
}
// The game exe is the first `kenshi*.exe` of the install (case-insensitive, sorted; `_x64.exe` preferred), as Install::Check finds it: GOG ships kenshi_GOG_x64.exe.
std::string FindGameExe(const std::string& dir) {
    namespace fs = std::filesystem;
    auto lower = [](std::string n) { std::transform(n.begin(), n.end(), n.begin(), [](unsigned char c) { return (char)std::tolower(c); }); return n; };
    std::vector<std::string> names;
    std::error_code ec;
    for (const auto& e : fs::directory_iterator(dir, ec)) {
        const std::string n = e.path().filename().string(), l = lower(n);
        if (l.rfind("kenshi", 0) == 0 && l.size() > 4 && l.compare(l.size() - 4, 4, ".exe") == 0) names.push_back(n);
    }
    std::sort(names.begin(), names.end());
    for (const std::string& n : names) { const std::string l = lower(n); if (l.size() > 8 && l.compare(l.size() - 8, 8, "_x64.exe") == 0) return n; }
    return names.empty() ? std::string() : names[0];
}
const char* const kBuildFileList[kBuildFiles] = { "kenshi_x64.exe", "Plugin_Terrain_x64.dll", "data/gamedata.base", "data/materials/debug.material", "data/materials/deferred/buildings.material" };
struct BuildRow { const char* name; const char* platform; uint64_t h[kBuildFiles]; };
const BuildRow kBuilds[] = {
    { "1.0.68", "Steam", { 0x96453559db8e72b9ull, 0x25c9a4579f73b792ull, 0xdfac53b4c13b258aull, 0x292e102d26ca9282ull, 0xb558f1c78c992c0aull } },
};
}  // namespace

const char* const* KenshiBuildFiles() { return kBuildFileList; }

bool KenshiFingerprint(const std::string& dir, uint64_t out[kBuildFiles]) {
    bool all = true;
    for (int i = 0; i < kBuildFiles; ++i) {
        const std::string name = i == 0 ? FindGameExe(dir) : std::string(kBuildFileList[i]);
        out[i] = name.empty() ? 0 : Fnv64File(dir + "/" + name);
        all = all && out[i] != 0;
    }
    return all;
}

const char* KenshiBuildLookup(const uint64_t h[kBuildFiles], const char** platform) {
    for (const BuildRow& r : kBuilds) {
        bool same = true;
        for (int i = 0; i < kBuildFiles; ++i) same = same && r.h[i] == h[i];
        if (same) { if (platform) *platform = r.platform; return r.name; }
    }
    return nullptr;
}

std::string KenshiBuildWarning(const std::string& dir, std::string* label) {
    uint64_t h[kBuildFiles];
    const bool all = KenshiFingerprint(dir, h);
    const char* platform = "";
    const char* name = all ? KenshiBuildLookup(h, &platform) : nullptr;
    if (label) *label = name ? std::string(name) + " " + platform : "unknown build";
    if (name) return "";
    return all ? "This Kenshi install is not a build we reviewed (file hashes differ); exe addresses, shaders and data may not match. The game starts anyway."
               : "This Kenshi install lacks files used to identify its build; exe addresses, shaders and data may not match. The game starts anyway.";
}

static std::string& Override() { static std::string o; return o; }
void SetKenshiDir(const std::string& dir) { Override() = dir; }

bool KenshiFolderNeedsPrompt() {
    if (std::getenv("KENSHI_DIR")) return false;   // the environment decides (an empty value switches the install off on purpose)
#ifndef MD_NO_DEV_PATHS
    if (Exists("tmp_/kenshi/data/gamedata.base")) return false;
#endif
    const std::string home = Home();
    return home.empty() ? false : SavedKenshiDir(home).empty();
}

std::string DetectedKenshiDir() {
    const std::string home = Home();
    if (home.empty()) return {};
    const std::string saved = SavedKenshiDir(home);
    if (!saved.empty()) return saved;
    const std::vector<std::string> steam = FindSteamKenshi(home);
    return steam.empty() ? std::string() : steam.front();
}

std::string KenshiDir() {
    if (!Override().empty()) return Override();
    if (const char* e = std::getenv("KENSHI_DIR")) if (*e) return e;
#ifndef MD_NO_DEV_PATHS
    if (Exists("tmp_/kenshi/data/gamedata.base")) return "tmp_/kenshi";
#endif
    static const std::string found = [] {
        const std::string home = Home();
        if (home.empty()) return std::string();
        const std::string saved = SavedKenshiDir(home);
        if (!saved.empty()) return saved;
        const std::vector<std::string> steam = FindSteamKenshi(home);
        return steam.empty() ? std::string() : steam.front();
    }();
    return found;
}

std::string KenshiLandFile(const char* name, const char* fallback) {
    static std::set<std::string> logged;
    const std::string dir = KenshiDir();
    const std::string path = dir.empty() ? std::string() : dir + "/data/newland/land/" + name;
    const bool from_install = !path.empty() && Exists(path);
    if (logged.insert(name).second)
        MD_LOG(MD_LOG_INFO, "[Kenshi] %s: %s", name, from_install ? path.c_str() : fallback);
    return from_install ? path : std::string(fallback);
}

} // namespace md
