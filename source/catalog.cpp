#include "catalog.hpp"
#include "json.hpp"
#include "logger.hpp"
#include "net.hpp"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <unordered_set>

namespace fs = std::filesystem;
using json = nlohmann::json;

static constexpr const char* STATE_DIR = "sdmc:/switch/RecompNX";
static constexpr const char* STATE_FILE = "sdmc:/switch/RecompNX/installed.json";
static constexpr const char* CONFIG_FILE = "sdmc:/switch/RecompNX/config.json";
static constexpr const char* CUSTOM_CATALOG = "sdmc:/switch/RecompNX/catalog.json";
static constexpr const char* ROMFS_CATALOG = "romfs:/catalog.json";

namespace {

std::string strip_bom(std::string s) {
    if (s.size() >= 3 &&
        static_cast<unsigned char>(s[0]) == 0xEF &&
        static_cast<unsigned char>(s[1]) == 0xBB &&
        static_cast<unsigned char>(s[2]) == 0xBF) {
        s.erase(0, 3);
    }
    return s;
}

bool read_json_file(const std::string& path, json& out) {
    std::ifstream f(path, std::ios::binary);
    if (!f.is_open()) return false;
    try {
        std::string content((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
        out = json::parse(strip_bom(std::move(content)));
        return true;
    } catch (...) {
        return false;
    }
}

std::string to_lower_str(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

std::string sanitize_slug(const std::string& in) {
    std::string out;
    for (char c : in) {
        if (std::isalnum(static_cast<unsigned char>(c))) {
            out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
        } else if (out.empty() || out.back() != '_') {
            out.push_back('_');
        }
    }
    while (!out.empty() && out.back() == '_') out.pop_back();
    while (!out.empty() && out.front() == '_') out.erase(out.begin());
    return out;
}

std::string extract_attr(const std::string& tag, const std::string& attr) {
    std::string key = attr + "=\"";
    size_t p = tag.find(key);
    if (p == std::string::npos) return "";
    p += key.size();
    size_t e = tag.find('"', p);
    if (e == std::string::npos) return "";
    return tag.substr(p, e - p);
}

std::string strip_html_tags(const std::string& s) {
    std::string out;
    bool in_tag = false;
    for (char c : s) {
        if (c == '<') { in_tag = true; continue; }
        if (c == '>') { in_tag = false; continue; }
        if (!in_tag) out.push_back(c);
    }
    return out;
}

std::string map_system(const std::string& origin) {
    if (origin == "gamecube") return "GC";
    if (origin == "wii-u") return "Wii U";
    if (origin == "wii") return "Wii";
    if (origin == "nintendo-64" || origin == "n64") return "N64";
    if (origin == "xbox") return "Xbox";
    if (origin == "xbox-360") return "X360";
    if (origin == "pc-windows" || origin == "pc") return "PC";
    if (origin == "android") return "Android";
    if (origin == "ps1") return "PS1";
    if (origin == "ps2") return "PS2";
    if (origin == "psp") return "PSP";
    if (origin == "dreamcast") return "DC";
    std::string up = origin;
    for (char& c : up) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    return up;
}

} // namespace

bool Catalog::load() {
    games_.clear();
    json rom_j, cust_j;
    bool has_rom = read_json_file(ROMFS_CATALOG, rom_j);
    bool has_cust = fs::exists(CUSTOM_CATALOG) && read_json_file(CUSTOM_CATALOG, cust_j);

    json j;
    if (has_cust && has_rom) {
        int rver = rom_j.value("catalog_version", 1);
        int cver = cust_j.value("catalog_version", 1);
        j = (cver >= rver && cust_j.contains("games") && cust_j["games"].is_array()) ? cust_j : rom_j;
    } else if (has_cust) {
        j = cust_j;
    } else if (has_rom) {
        j = rom_j;
    } else {
        return false;
    }

    if (!j.contains("games") || !j["games"].is_array()) {
        return false;
    }
    for (const auto& item : j["games"]) {
        GameEntry g;
        g.id = item.value("id", "");
        g.title = item.value("title", "");
        g.project = item.value("project", "");
        g.system = item.value("system", "");
        g.kind = item.value("kind", "recomp");
        g.repo = item.value("repo", "");
        g.release_tag = item.value("release_tag", "latest");
        g.asset_match = item.value("asset_match", "");
        g.install_dir = item.value("install_dir", "");
        g.nro_name = item.value("nro_name", "");
        g.required_file = item.value("required_file", "");
        g.required_md5 = item.value("required_md5", "");
        g.rom_format = item.value("rom_format", "file");
        g.required_hint = item.value("required_hint", "");
        g.description = item.value("description", "");
        g.poster_url = item.value("poster_url", "");
        g.oc_recommended = item.value("oc_recommended", false);
        g.oc_status = item.value("oc_status", "");
        if (g.oc_status.empty()) {
            g.oc_status = g.oc_recommended ? "oc" : "unknown";
        }
        if (g.oc_status == "oc") g.oc_recommended = true;
        g.status = item.value("status", "released");
        g.installable = item.value("installable", true);
        if (!g.id.empty() && !g.title.empty()) {
            games_.push_back(std::move(g));
        }
    }

    std::sort(games_.begin(), games_.end(), [](const GameEntry& a, const GameEntry& b) {
        std::string la = to_lower_str(a.title);
        std::string lb = to_lower_str(b.title);
        if (la != lb) return la < lb;
        return a.id < b.id;
    });

    load_installed_state();
    scan_sd_ports();
    return true;
}

SyncResult Catalog::sync_remote() {
    SyncResult sr;
    std::error_code ec;
    fs::create_directories(STATE_DIR, ec);

    std::string custom_url;
    json cfg;
    if (read_json_file(CONFIG_FILE, cfg)) {
        custom_url = cfg.value("catalog_url", "");
    } else {
        json def_cfg = {{"catalog_url", ""}};
        std::ofstream cf(CONFIG_FILE);
        if (cf.is_open()) cf << def_cfg.dump(2);
    }
    if (custom_url.empty()) {
        custom_url = "https://raw.githubusercontent.com/CodyG0228/RecompNX/main/romfs/catalog.json";
    }

    if (!custom_url.empty()) {
        std::string body, err;
        if (!net::fetch_text(custom_url, body, err)) {
            sr.message = "Catalog sync failed: " + err;
            return sr;
        }
        try {
            json j = json::parse(strip_bom(std::move(body)));
            if (!j.contains("games") || !j["games"].is_array() || j["games"].empty()) {
                sr.message = "Remote catalog JSON has no games array";
                return sr;
            }
            json base_j;
            int base_ver = read_json_file(ROMFS_CATALOG, base_j) ? base_j.value("catalog_version", 1) : 1;
            int base_count = (base_j.contains("games") && base_j["games"].is_array())
                ? static_cast<int>(base_j["games"].size()) : 0;
            if (j.value("catalog_version", 1) < base_ver &&
                static_cast<int>(j["games"].size()) < base_count) {
                sr.ok = true;
                sr.total = static_cast<int>(games_.size());
                sr.message = "Catalog already up to date (" + std::to_string(sr.total) + " games)";
                return sr;
            }
            if (j.value("catalog_version", 1) < base_ver) {
                j["catalog_version"] = base_ver;
            }
            std::ofstream out(CUSTOM_CATALOG);
            out << j.dump(2);
            out.close();
            int prev = static_cast<int>(games_.size());
            load();
            sr.ok = true;
            sr.total = static_cast<int>(games_.size());
            sr.added = std::max(0, sr.total - prev);
            sr.message = "Synced custom catalog: " + std::to_string(sr.total) + " games";
            logger::log("Remote catalog synced from " + custom_url);
            return sr;
        } catch (...) {
            sr.message = "Invalid JSON from catalog_url";
            return sr;
        }
    }

    // Live sync from allrecomps.com/switch-ports/ merged on top of current catalog
    std::string html, err;
    if (!net::fetch_text("https://allrecomps.com/switch-ports/", html, err)) {
        sr.message = "Sync failed: " + err;
        return sr;
    }

    json base_j;
    if (fs::exists(CUSTOM_CATALOG) && read_json_file(CUSTOM_CATALOG, base_j)) {
        json rom_j;
        if (read_json_file(ROMFS_CATALOG, rom_j)) {
            if (base_j.value("catalog_version", 1) < rom_j.value("catalog_version", 1)) {
                base_j = rom_j;
            }
        }
    } else if (!read_json_file(ROMFS_CATALOG, base_j)) {
        sr.message = "Cannot read base catalog";
        return sr;
    }

    std::unordered_set<std::string> known_repos;
    std::unordered_set<std::string> known_ids;
    for (const auto& item : base_j["games"]) {
        std::string r = to_lower_str(item.value("repo", ""));
        if (!r.empty()) known_repos.insert(r);
        std::string id = item.value("id", "");
        if (!id.empty()) known_ids.insert(id);
    }

    int added = 0;
    size_t pos = 0;
    while ((pos = html.find("<div data-switch-entry", pos)) != std::string::npos) {
        size_t tag_end = html.find('>', pos);
        if (tag_end == std::string::npos) break;
        std::string div_tag = html.substr(pos, tag_end - pos);

        size_t card_end = html.find("</article>", tag_end);
        if (card_end == std::string::npos) break;
        std::string card_body = html.substr(tag_end + 1, card_end - (tag_end + 1));
        pos = card_end + 10;

        std::string repo_url = extract_attr(div_tag, "data-repository");
        size_t gh_pos = repo_url.find("github.com/");
        if (gh_pos == std::string::npos) continue;
        std::string repo = repo_url.substr(gh_pos + 11);
        while (!repo.empty() && repo.back() == '/') repo.pop_back();
        if (repo.empty() || known_repos.count(to_lower_str(repo))) continue;

        std::string origin = extract_attr(div_tag, "data-origin");
        std::string tech = extract_attr(div_tag, "data-technique");

        std::string title = repo;
        size_t h3 = card_body.find("<h3");
        if (h3 != std::string::npos) {
            size_t h3_end = card_body.find("</h3>", h3);
            if (h3_end != std::string::npos) {
                title = strip_html_tags(card_body.substr(h3, h3_end - h3));
            }
        }

        std::string poster_url;
        size_t img_p = card_body.find("<img");
        if (img_p != std::string::npos) {
            size_t img_end = card_body.find('>', img_p);
            if (img_end != std::string::npos) {
                poster_url = extract_attr(card_body.substr(img_p, img_end - img_p), "src");
                if (!poster_url.empty() && poster_url[0] == '/') {
                    poster_url = "https://allrecomps.com" + poster_url;
                }
            }
        }

        std::string slug = sanitize_slug(repo.substr(repo.find('/') + 1));
        if (slug.empty()) slug = "port";
        std::string final_id = slug;
        int suffix = 2;
        while (known_ids.count(final_id)) {
            final_id = slug + "_" + std::to_string(suffix++);
        }

        known_repos.insert(to_lower_str(repo));
        known_ids.insert(final_id);

        std::string kind = (tech.find("recomp") != std::string::npos) ? "recomp"
                         : ((tech.find("wrapper") != std::string::npos) ? "wrapper" : "decomp");

        base_j["games"].push_back({
            {"id", final_id},
            {"title", title},
            {"project", repo.substr(repo.find('/') + 1)},
            {"system", map_system(origin)},
            {"kind", kind},
            {"repo", repo},
            {"release_tag", "latest_any"},
            {"asset_match", "switch"},
            {"install_dir", "sdmc:/switch/" + final_id},
            {"nro_name", final_id + ".nro"},
            {"required_file", ""},
            {"required_md5", ""},
            {"rom_format", "file"},
            {"required_hint", "Check " + repo + " README for required game files in sdmc:/switch/" + final_id + "/"},
            {"description", "Discovered via AllRecomps live sync."},
            {"poster_url", poster_url},
            {"oc_recommended", false},
            {"installable", true}
        });
        added++;
    }

    if (added > 0) {
        std::ofstream out(CUSTOM_CATALOG);
        if (out.is_open()) {
            out << base_j.dump(2);
            out.close();
        }
        load();
    }

    sr.ok = true;
    sr.added = added;
    sr.total = static_cast<int>(games_.size());
    sr.message = added > 0
        ? ("Synced! Added " + std::to_string(added) + " new port(s) (" + std::to_string(sr.total) + " total)")
        : ("Catalog up to date (" + std::to_string(sr.total) + " ports)");
    logger::log(sr.message);
    return sr;
}

void Catalog::load_installed_state() {
    std::lock_guard<std::mutex> lk(inst_mtx_);
    installed_.clear();
    std::ifstream f(STATE_FILE);
    if (!f.is_open()) {
        return;
    }
    try {
        json j;
        f >> j;
        if (!j.is_object()) {
            return;
        }
        for (auto it = j.begin(); it != j.end(); ++it) {
            if (it.value().is_object()) {
                InstalledInfo info;
                info.version = it.value().value("version", "");
                info.nro_path = it.value().value("nro_path", "");
                installed_[it.key()] = std::move(info);
            }
        }
    } catch (...) {
    }
}

void Catalog::save_installed_state() const {
    std::unordered_map<std::string, InstalledInfo> snap;
    {
        std::lock_guard<std::mutex> lk(inst_mtx_);
        snap = installed_;
    }
    std::error_code ec;
    fs::create_directories(STATE_DIR, ec);

    json j = json::object();
    for (const auto& [id, info] : snap) {
        j[id] = {
            {"version", info.version},
            {"nro_path", info.nro_path}
        };
    }

    std::ofstream f(STATE_FILE);
    if (f.is_open()) {
        f << j.dump(2);
    }
}

std::string Catalog::load_offline_pref() const {
    json cfg;
    if (!read_json_file(CONFIG_FILE, cfg)) {
        return "auto";
    }
    if (cfg.contains("offline_mode")) {
        if (cfg["offline_mode"].is_boolean()) {
            return cfg["offline_mode"].get<bool>() ? "offline" : "online";
        }
        if (cfg["offline_mode"].is_string()) {
            std::string v = to_lower_str(cfg["offline_mode"].get<std::string>());
            if (v == "offline" || v == "online" || v == "auto") return v;
        }
    }
    return "auto";
}

void Catalog::save_offline_pref(const std::string& pref) const {
    std::error_code ec;
    fs::create_directories(STATE_DIR, ec);
    json cfg = json::object();
    read_json_file(CONFIG_FILE, cfg);
    if (!cfg.is_object()) cfg = json::object();
    if (!cfg.contains("catalog_url")) cfg["catalog_url"] = "";
    cfg["offline_mode"] = pref;
    std::ofstream f(CONFIG_FILE);
    if (f.is_open()) {
        f << cfg.dump(2);
    }
}

bool Catalog::is_valid_nro(const std::string& path) {
    std::error_code ec;
    if (!fs::exists(path, ec)) return false;
    std::uint64_t fsize = fs::file_size(path, ec);
    if (ec || fsize < 0x20) return false;

    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return false;
    unsigned char hdr[0x20]{};
    size_t n = std::fread(hdr, 1, sizeof(hdr), f);
    std::fclose(f);
    if (n < sizeof(hdr)) return false;

    if (hdr[0x10] != 'N' || hdr[0x11] != 'R' || hdr[0x12] != 'O' || hdr[0x13] != '0') {
        return false;
    }
    std::uint32_t nro_size = static_cast<std::uint32_t>(hdr[0x18]) |
                             (static_cast<std::uint32_t>(hdr[0x19]) << 8) |
                             (static_cast<std::uint32_t>(hdr[0x1A]) << 16) |
                             (static_cast<std::uint32_t>(hdr[0x1B]) << 24);
    return nro_size >= 0x20 && fsize >= nro_size;
}

std::string Catalog::get_nro_path(const GameEntry& g) const {
    {
        std::lock_guard<std::mutex> lk(inst_mtx_);
        auto it = installed_.find(g.id);
        if (it != installed_.end() && !it->second.nro_path.empty()) {
            if (is_valid_nro(it->second.nro_path)) {
                return it->second.nro_path;
            }
        }
    }
    std::string fallback = g.install_dir + "/" + g.nro_name;
    if (is_valid_nro(fallback)) {
        return fallback;
    }
    if (!g.nro_name.empty() && g.nro_name != "launcher.nro") {
        std::string root_fallback = std::string("sdmc:/switch/") + g.nro_name;
        if (is_valid_nro(root_fallback)) {
            return root_fallback;
        }
    }
    return "";
}

std::string Catalog::get_required_file_path(const GameEntry& g) const {
    if (g.required_file.empty()) return "";
    std::string nro = get_nro_path(g);
    if (!nro.empty() && !g.install_dir.empty()) {
        std::string prefix = g.install_dir + "/";
        if (g.required_file.rfind(prefix, 0) == 0) {
            fs::path nro_dir = fs::path(nro).parent_path();
            std::string rel = g.required_file.substr(prefix.size());
            return (nro_dir / rel).string();
        }
    }
    return g.required_file;
}

bool Catalog::is_installed(const GameEntry& g) const {
    return !get_nro_path(g).empty();
}

bool Catalog::has_verifiable_assets(const GameEntry& g) const {
    return g.rom_format == "gc_disc" || !g.required_file.empty();
}

bool Catalog::is_rom_ready(const GameEntry& g) const {
    if (g.rom_format == "gc_disc") {
        std::error_code ec;
        std::string dir = g.install_dir;
        std::string nro = get_nro_path(g);
        if (!nro.empty()) dir = fs::path(nro).parent_path().string();
        if (dir.empty() || !fs::exists(dir, ec)) return false;
        for (auto it = fs::directory_iterator(dir, ec); it != fs::directory_iterator(); it.increment(ec)) {
            if (ec || !it->is_regular_file(ec)) continue;
            std::string ext = to_lower_str(it->path().extension().string());
            if (ext == ".iso" || ext == ".gcm" || ext == ".ciso" || ext == ".rvz") {
                return true;
            }
        }
        return false;
    }
    std::string req = get_required_file_path(g);
    if (req.empty()) {
        return true;
    }
    std::error_code ec;
    return fs::exists(req, ec);
}

std::string Catalog::get_installed_version(const GameEntry& g) const {
    {
        std::lock_guard<std::mutex> lk(inst_mtx_);
        auto it = installed_.find(g.id);
        if (it != installed_.end() && is_valid_nro(it->second.nro_path)) {
            return it->second.version;
        }
    }
    return is_installed(g) ? "local" : "";
}

int Catalog::installed_count() const {
    int count = 0;
    for (const auto& g : games_) {
        if (is_installed(g)) count++;
    }
    return count;
}

int Catalog::scan_sd_ports() {
    std::error_code ec;
    if (!fs::exists("sdmc:/switch", ec)) return 0;

    static const std::unordered_set<std::string> IGNORED_DIRS = {
        "recompnx", ".overlays", "retroarch", "hbmenu", "ftpd",
        "tinfoil", "dbi", "goldleaf", "awoo-installer", "aio-switch-updater",
        "jksv", "checkpoint", "goldtree", "nx-shell", "hekate"
    };
    static const std::unordered_set<std::string> GENERIC_NROS = {
        "boot.nro", "launcher.nro", "game.nro", "switch.nro", "hbmenu.nro", "main.nro"
    };

    std::unordered_map<std::string, std::vector<std::string>> by_file_lower;
    std::unordered_map<std::string, std::vector<std::string>> by_dir_lower;

    for (auto it = fs::directory_iterator("sdmc:/switch", ec); !ec && it != fs::directory_iterator(); it.increment(ec)) {
        if (ec) break;
        if (it->is_regular_file(ec)) {
            if (to_lower_str(it->path().extension().string()) == ".nro") {
                std::string p = it->path().string();
                if (is_valid_nro(p)) {
                    by_file_lower[to_lower_str(it->path().filename().string())].push_back(p);
                }
            }
        } else if (it->is_directory(ec)) {
            std::string dname = to_lower_str(it->path().filename().string());
            if (IGNORED_DIRS.count(dname)) continue;
            for (auto sub = fs::directory_iterator(it->path(), ec); !ec && sub != fs::directory_iterator(); sub.increment(ec)) {
                if (ec) break;
                if (sub->is_regular_file(ec) && to_lower_str(sub->path().extension().string()) == ".nro") {
                    std::string p = sub->path().string();
                    if (is_valid_nro(p)) {
                        by_file_lower[to_lower_str(sub->path().filename().string())].push_back(p);
                        by_dir_lower[dname].push_back(p);
                    }
                }
            }
        }
    }

    int newly_found = 0;
    std::unordered_set<std::string> claimed_paths;
    {
        std::lock_guard<std::mutex> lk(inst_mtx_);
        for (const auto& [id, info] : installed_) {
            if (!info.nro_path.empty()) claimed_paths.insert(to_lower_str(info.nro_path));
        }
    }

    for (const auto& g : games_) {
        std::string existing = get_nro_path(g);
        if (!existing.empty()) {
            claimed_paths.insert(to_lower_str(existing));
            bool has_rec = false;
            {
                std::lock_guard<std::mutex> lk(inst_mtx_);
                has_rec = (installed_.find(g.id) != installed_.end());
            }
            if (!has_rec) {
                std::lock_guard<std::mutex> lk(inst_mtx_);
                installed_[g.id] = InstalledInfo{"local", existing};
                newly_found++;
            }
            continue;
        }

        std::string matched;
        std::string target_dir = to_lower_str(fs::path(g.install_dir).filename().string());
        std::string proj_low = to_lower_str(g.project);
        std::string nro_low = to_lower_str(g.nro_name);

        // 1. Check matching subfolder under sdmc:/switch/<dir>
        for (const std::string& dcand : {target_dir, proj_low, to_lower_str(g.id)}) {
            if (dcand.empty()) continue;
            auto dit = by_dir_lower.find(dcand);
            if (dit != by_dir_lower.end() && !dit->second.empty()) {
                for (const std::string& p : dit->second) {
                    if (claimed_paths.count(to_lower_str(p))) continue;
                    if (!nro_low.empty() && to_lower_str(fs::path(p).filename().string()) == nro_low) {
                        matched = p;
                        break;
                    }
                }
                if (matched.empty() && dit->second.size() == 1 && !claimed_paths.count(to_lower_str(dit->second[0]))) {
                    matched = dit->second[0];
                }
                if (!matched.empty()) break;
            }
        }

        // 2. Check non-generic .nro filename anywhere in sdmc:/switch/ or depth-1 folders
        if (matched.empty()) {
            for (const std::string& fcand : {nro_low, to_lower_str(sanitize_slug(g.project) + ".nro"), to_lower_str(g.id + ".nro")}) {
                if (fcand.size() <= 4 || GENERIC_NROS.count(fcand)) continue;
                auto fit = by_file_lower.find(fcand);
                if (fit != by_file_lower.end()) {
                    for (const std::string& p : fit->second) {
                        if (!claimed_paths.count(to_lower_str(p))) {
                            matched = p;
                            break;
                        }
                    }
                    if (!matched.empty()) break;
                }
            }
        }

        if (!matched.empty()) {
            claimed_paths.insert(to_lower_str(matched));
            {
                std::lock_guard<std::mutex> lk(inst_mtx_);
                installed_[g.id] = InstalledInfo{"local", matched};
            }
            newly_found++;
            logger::log("Auto-discovered local SD port: " + g.id + " -> " + matched);
        }
    }

    if (newly_found > 0) {
        save_installed_state();
    }
    return newly_found;
}

void Catalog::mark_installed(const std::string& id, const std::string& version, const std::string& nro_path) {
    {
        std::lock_guard<std::mutex> lk(inst_mtx_);
        installed_[id] = InstalledInfo{version, nro_path};
    }
    save_installed_state();
}

void Catalog::mark_uninstalled(const std::string& id) {
    {
        std::lock_guard<std::mutex> lk(inst_mtx_);
        installed_.erase(id);
    }
    save_installed_state();
}
