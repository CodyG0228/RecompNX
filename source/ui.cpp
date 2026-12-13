#include "ui.hpp"
#include "archive.hpp"
#include "launcher.hpp"
#include "logger.hpp"
#include "net.hpp"
#include "rommgr.hpp"

#include <SDL_image.h>
#include <switch.h>
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <filesystem>

namespace fs = std::filesystem;

namespace {

constexpr int SCREEN_W = 1280;
constexpr int SCREEN_H = 720;
constexpr const char* RECOMPNX_VERSION = "v1.2.1";
constexpr const char* RECOMPNX_REPO = "CodyG0228/RecompNX";
constexpr const char* POSTER_DIR = "sdmc:/switch/RecompNX/posters";

// RecompLauncher-inspired dark + teal palette
constexpr SDL_Color COL_BG          = {11, 15, 23, 255};
constexpr SDL_Color COL_TOPBAR      = {16, 22, 34, 255};
constexpr SDL_Color COL_CARD        = {21, 29, 44, 255};
constexpr SDL_Color COL_CARD_SEL    = {28, 40, 60, 255};
constexpr SDL_Color COL_BORDER      = {42, 56, 80, 255};
constexpr SDL_Color COL_TEAL        = {52, 242, 232, 255};
constexpr SDL_Color COL_TEAL_DIM    = {24, 110, 112, 255};
constexpr SDL_Color COL_TEXT        = {238, 244, 252, 255};
constexpr SDL_Color COL_MUTED       = {148, 163, 184, 255};
constexpr SDL_Color COL_GREEN       = {34, 197, 94, 255};
constexpr SDL_Color COL_GREEN_BG    = {20, 68, 42, 255};
constexpr SDL_Color COL_AMBER       = {245, 158, 11, 255};
constexpr SDL_Color COL_AMBER_BG    = {74, 48, 16, 255};
constexpr SDL_Color COL_RED         = {239, 68, 68, 255};
constexpr SDL_Color COL_RED_BG      = {78, 24, 28, 255};
constexpr SDL_Color COL_SLATE_BG    = {36, 46, 66, 255};
constexpr SDL_Color COL_MODAL       = {15, 21, 33, 250};

// Switch libnx button indices
constexpr int BTN_A      = 0;
constexpr int BTN_B      = 1;
constexpr int BTN_X      = 2;
constexpr int BTN_Y      = 3;
constexpr int BTN_L      = 6;
constexpr int BTN_R      = 7;
constexpr int BTN_ZL     = 8;
constexpr int BTN_ZR     = 9;
constexpr int BTN_PLUS   = 10;
constexpr int BTN_MINUS  = 11;
constexpr int BTN_LEFT   = 12;
constexpr int BTN_UP     = 13;
constexpr int BTN_RIGHT  = 14;
constexpr int BTN_DOWN   = 15;
constexpr int BTN_RSTICK = 16;

std::string format_bytes(std::uint64_t bytes) {
    char buf[64];
    if (bytes >= 1024ULL * 1024ULL) {
        std::snprintf(buf, sizeof(buf), "%.1f MB", bytes / (1024.0 * 1024.0));
    } else if (bytes >= 1024ULL) {
        std::snprintf(buf, sizeof(buf), "%.0f KB", bytes / 1024.0);
    } else {
        std::snprintf(buf, sizeof(buf), "%llu B", static_cast<unsigned long long>(bytes));
    }
    return buf;
}

bool ends_with_ci(const std::string& s, const std::string& suffix) {
    if (s.size() < suffix.size()) return false;
    for (size_t i = 0; i < suffix.size(); ++i) {
        if (std::tolower(static_cast<unsigned char>(s[s.size() - suffix.size() + i])) !=
            std::tolower(static_cast<unsigned char>(suffix[i]))) {
            return false;
        }
    }
    return true;
}

bool contains_ci_str(const std::string& haystack, const std::string& needle) {
    if (needle.empty()) return true;
    auto to_low = [](unsigned char c) { return static_cast<char>(std::tolower(c)); };
    std::string h(haystack.size(), '\0');
    std::string n(needle.size(), '\0');
    std::transform(haystack.begin(), haystack.end(), h.begin(), to_low);
    std::transform(needle.begin(), needle.end(), n.begin(), to_low);
    return h.find(n) != std::string::npos;
}

bool game_matches_search(const GameEntry& g, const std::string& query) {
    if (query.empty()) return true;
    size_t i = 0;
    while (i < query.size()) {
        while (i < query.size() && std::isspace(static_cast<unsigned char>(query[i]))) i++;
        if (i >= query.size()) break;
        size_t j = i;
        while (j < query.size() && !std::isspace(static_cast<unsigned char>(query[j]))) j++;
        std::string tok = query.substr(i, j - i);
        bool hit = contains_ci_str(g.title, tok) ||
                   contains_ci_str(g.project, tok) ||
                   contains_ci_str(g.system, tok) ||
                   contains_ci_str(g.kind, tok) ||
                   contains_ci_str(g.repo, tok) ||
                   contains_ci_str(g.description, tok);
        if (!hit) return false;
        i = j;
    }
    return true;
}

std::string format_assets_summary(const ReleaseInfo& rel) {
    if (!rel.fetched || rel.assets.empty()) return "";
    std::string out = rel.tag + "  (" + std::to_string(rel.assets.size()) +
                      (rel.assets.size() == 1 ? " file: " : " files: ");
    for (size_t i = 0; i < rel.assets.size(); ++i) {
        if (i > 0) out += ", ";
        if (i >= 3) {
            out += "...";
            break;
        }
        out += rel.assets[i].name;
    }
    out += ")";
    if (rel.total_size() > 0) {
        out += "  [" + format_bytes(rel.total_size()) + "]";
    }
    return out;
}

std::vector<int> parse_semver(const std::string& tag) {
    std::vector<int> parts;
    size_t i = 0;
    if (!tag.empty() && (tag[0] == 'v' || tag[0] == 'V')) i = 1;
    int cur = 0;
    bool has_digit = false;
    for (; i < tag.size(); ++i) {
        char c = tag[i];
        if (c >= '0' && c <= '9') {
            cur = cur * 10 + (c - '0');
            has_digit = true;
        } else if (c == '.') {
            parts.push_back(has_digit ? cur : 0);
            cur = 0;
            has_digit = false;
        } else {
            break;
        }
    }
    if (has_digit) parts.push_back(cur);
    while (parts.size() < 3) parts.push_back(0);
    return parts;
}

bool is_newer_version(const std::string& remote_tag, const std::string& current_tag) {
    auto r = parse_semver(remote_tag);
    auto c = parse_semver(current_tag);
    for (size_t i = 0; i < 3; ++i) {
        if (r[i] > c[i]) return true;
        if (r[i] < c[i]) return false;
    }
    return false;
}

} // namespace

AppUI::AppUI() = default;

void AppUI::set_self_nro_path(const std::string& path) {
    if (path.rfind("sdmc:/", 0) == 0 && ends_with_ci(path, ".nro")) {
        self_nro_path_ = path;
    }
}

AppUI::~AppUI() {
    cancel_task_ = true;
    stop_posters_ = true;
    if (worker_.joinable()) {
        worker_.join();
    }
    if (update_check_thread_.joinable()) {
        update_check_thread_.join();
    }
    if (poster_worker_.joinable()) {
        poster_worker_.join();
    }
    {
        std::lock_guard<std::mutex> lk(poster_mtx_);
        for (auto& dp : decoded_posters_) {
            if (dp.surface) SDL_FreeSurface(dp.surface);
        }
        decoded_posters_.clear();
    }
    for (auto& [id, tex] : posters_) {
        if (tex) SDL_DestroyTexture(tex);
    }
    posters_.clear();

    if (font_title_) TTF_CloseFont(font_title_);
    if (font_lg_) TTF_CloseFont(font_lg_);
    if (font_md_) TTF_CloseFont(font_md_);
    if (font_sm_) TTF_CloseFont(font_sm_);
    if (renderer_) SDL_DestroyRenderer(renderer_);
    if (canvas_) SDL_FreeSurface(canvas_);
    if (fb_created_) framebufferClose(&fb_);
}

bool AppUI::init() {
    if (SDL_Init(0) != 0) {
        return false;
    }
    if (TTF_Init() != 0) {
        return false;
    }
    IMG_Init(IMG_INIT_WEBP | IMG_INIT_JPG | IMG_INIT_PNG);

    nwin_ = nwindowGetDefault();
    framebufferCreate(&fb_, nwin_, SCREEN_W, SCREEN_H, PIXEL_FORMAT_RGBA_8888, 2);
    framebufferMakeLinear(&fb_);
    fb_created_ = true;

    canvas_ = SDL_CreateRGBSurfaceWithFormat(0, SCREEN_W, SCREEN_H, 32, SDL_PIXELFORMAT_ABGR8888);
    if (!canvas_) return false;

    renderer_ = SDL_CreateSoftwareRenderer(canvas_);
    if (!renderer_) return false;

    SDL_SetRenderDrawBlendMode(renderer_, SDL_BLENDMODE_BLEND);

    padConfigureInput(1, HidNpadStyleSet_NpadStandard);
    padInitializeDefault(&pad_);
    hidInitializeTouchScreen();

    PlFontData font_data{};
    if (R_SUCCEEDED(plGetSharedFontByType(&font_data, PlSharedFontType_Standard))) {
        font_title_ = TTF_OpenFontRW(SDL_RWFromConstMem(font_data.address, font_data.size), 1, 28);
        font_lg_    = TTF_OpenFontRW(SDL_RWFromConstMem(font_data.address, font_data.size), 1, 20);
        font_md_    = TTF_OpenFontRW(SDL_RWFromConstMem(font_data.address, font_data.size), 1, 16);
        font_sm_    = TTF_OpenFontRW(SDL_RWFromConstMem(font_data.address, font_data.size), 1, 13);
    }

    catalog_.load();
    offline_pref_ = catalog_.load_offline_pref();
    refresh_offline_state();
    if (offline_.load() && catalog_.installed_count() > 0) {
        tab_ = FilterTab::Installed;
    }
    update_filtered();
    if (!offline_.load()) {
        start_self_update_check();
    }
    start_poster_loader();
    return true;
}

bool AppUI::detect_switch_online() const {
    NifmInternetConnectionType type{};
    u32 strength = 0;
    NifmInternetConnectionStatus st{};
    Result rc = nifmGetInternetConnectionStatus(&type, &strength, &st);
    return R_SUCCEEDED(rc) && (st == NifmInternetConnectionStatus_Connected);
}

void AppUI::refresh_offline_state() {
    if (offline_pref_ == "offline") {
        offline_ = true;
    } else if (offline_pref_ == "online") {
        offline_ = false;
    } else {
        offline_ = !detect_switch_online();
    }
}

void AppUI::toggle_offline_mode() {
    offline_pref_ = offline_.load() ? "online" : "offline";
    catalog_.save_offline_pref(offline_pref_);
    refresh_offline_state();

    if (!offline_.load()) {
        toast_msg_ = detect_switch_online()
            ? "Online Mode enabled (downloading covers & updates)"
            : "Online Mode forced (note: Switch reports no Wi-Fi)";
        toast_until_ = SDL_GetTicks() + 3500;
        start_poster_loader();
        start_self_update_check();
    } else {
        toast_msg_ = "Offline Mode enabled (local launcher & ROM manager)";
        toast_until_ = SDL_GetTicks() + 3500;
        stop_posters_ = true;
        start_poster_loader();
    }
}

void AppUI::start_scan_sd_ports() {
    int found = catalog_.scan_sd_ports();
    update_filtered();
    int total_inst = catalog_.installed_count();
    toast_msg_ = found > 0
        ? ("Found " + std::to_string(found) + " new port(s) on SD (" + std::to_string(total_inst) + " installed)")
        : ("SD scan complete: " + std::to_string(total_inst) + " installed port(s) found");
    toast_until_ = SDL_GetTicks() + 3800;
}

void AppUI::start_self_update_check() {
    if (update_check_thread_.joinable()) update_check_thread_.join();
    update_check_thread_ = std::thread([this]() {
        ReleaseInfo rel;
        {
            std::lock_guard<std::mutex> nlk(net_mtx_);
            rel = net::fetch_github_release(RECOMPNX_REPO, "latest_any", "RecompNX.nro");
        }
        if (stop_posters_.load()) return;
        if (rel.fetched && is_newer_version(rel.tag, RECOMPNX_VERSION)) {
            for (const auto& a : rel.assets) {
                if (ends_with_ci(a.name, ".nro")) {
                    std::lock_guard<std::mutex> ulk(update_mtx_);
                    update_info_.prompt_open = true;
                    update_info_.new_tag = rel.tag;
                    update_info_.asset = a;
                    update_btn_ = 0;
                    logger::log("Self-update available: " + rel.tag + " -> " + a.download_url);
                    break;
                }
            }
        }
    });
}

void AppUI::start_self_update() {
    ReleaseAsset asset;
    std::string tag;
    {
        std::lock_guard<std::mutex> ulk(update_mtx_);
        asset = update_info_.asset;
        tag = update_info_.new_tag;
        update_info_.prompt_open = false;
    }
    if (asset.download_url.empty()) return;
    if (worker_.joinable()) worker_.join();
    cancel_task_ = false;
    task_busy_ = true;

    {
        std::lock_guard<std::mutex> lk(task_mtx_);
        task_ = TaskStatus{true, false, "Updating RecompNX (" + tag + ")", "Downloading RecompNX.nro...", 0, asset.size_bytes};
    }

    worker_ = std::thread([this, asset, tag]() {
        struct BusyGuard {
            std::atomic<bool>& b;
            ~BusyGuard() { b = false; }
        } guard{task_busy_};

        std::string tmp_nro = self_nro_path_ + ".new";
        std::string err;
        bool ok = false;
        {
            std::lock_guard<std::mutex> nlk(net_mtx_);
            ok = net::download_file(asset.download_url, tmp_nro,
                [this](std::uint64_t dl, std::uint64_t tot) -> bool {
                    std::lock_guard<std::mutex> lk(task_mtx_);
                    task_.current = dl;
                    if (tot > 0) task_.total = tot;
                    return !cancel_task_.load();
                }, err);
        }

        std::error_code ec;
        if (!ok || !Catalog::is_valid_nro(tmp_nro)) {
            fs::remove(tmp_nro, ec);
            std::lock_guard<std::mutex> lk(task_mtx_);
            task_.active = false;
            toast_msg_ = ok ? "Downloaded RecompNX.nro failed verification" : err;
            toast_until_ = SDL_GetTicks() + 4500;
            return;
        }

        std::string bak = self_nro_path_ + ".bak";
        fs::remove(bak, ec);
        fs::rename(self_nro_path_, bak, ec);
        fs::rename(tmp_nro, self_nro_path_, ec);
        if (ec) {
            fs::rename(bak, self_nro_path_, ec);
            std::lock_guard<std::mutex> lk(task_mtx_);
            task_.active = false;
            toast_msg_ = "Failed replacing RecompNX.nro on SD card";
            toast_until_ = SDL_GetTicks() + 4500;
            return;
        }
        fs::remove(bak, ec);
        logger::log("Self-updated RecompNX to " + tag + " at " + self_nro_path_);

        std::lock_guard<std::mutex> lk(task_mtx_);
        task_.active = false;
        if (launcher::can_launch_nro()) {
            launch_nro_path_ = self_nro_path_;
            running_ = false;
        } else {
            toast_msg_ = "Updated to " + tag + "! Relaunch RecompNX.";
            toast_until_ = SDL_GetTicks() + 5000;
        }
    });
}

void AppUI::update_poster_priorities() {
    std::vector<std::string> prio;
    const auto& games = catalog_.games();
    int total = static_cast<int>(filtered_indices_.size());
    int start = scroll_row_ * 3;
    auto push_idx = [&](int fidx) {
        if (fidx < 0 || fidx >= total) return;
        int gidx = filtered_indices_[fidx];
        if (gidx >= 0 && gidx < static_cast<int>(games.size()) && !games[gidx].poster_url.empty()) {
            prio.push_back(games[gidx].id);
        }
    };
    for (int i = start; i < start + 6; ++i) push_idx(i);       // currently visible cards
    for (int i = start + 6; i < start + 18; ++i) push_idx(i); // next 4 rows
    for (int i = start - 6; i < start; ++i) push_idx(i);      // previous 2 rows

    std::lock_guard<std::mutex> lk(poster_mtx_);
    priority_poster_ids_ = std::move(prio);
}

void AppUI::start_poster_loader() {
    stop_posters_ = false;
    if (poster_worker_.joinable()) {
        stop_posters_ = true;
        poster_worker_.join();
        stop_posters_ = false;
    }

    update_poster_priorities();

    std::vector<std::pair<std::string, std::string>> jobs;
    for (const auto& g : catalog_.games()) {
        if (!g.poster_url.empty()) {
            jobs.emplace_back(g.id, g.poster_url);
        }
    }

    poster_worker_ = std::thread([this, jobs = std::move(jobs)]() {
        std::error_code ec;
        fs::create_directories(POSTER_DIR, ec);

        // Pass 1: Load already-cached posters from SD card immediately (zero network)
        std::vector<std::pair<std::string, std::string>> to_download;
        for (const auto& [id, url] : jobs) {
            if (stop_posters_.load()) return;
            std::string cache_path = std::string(POSTER_DIR) + "/" + id + ".img";
            if (fs::exists(cache_path, ec) && fs::file_size(cache_path, ec) > 0) {
                SDL_Surface* raw = IMG_Load(cache_path.c_str());
                if (raw) {
                    SDL_SetSurfaceBlendMode(raw, SDL_BLENDMODE_NONE);
                    SDL_Surface* scaled = SDL_CreateRGBSurfaceWithFormat(0, 160, 224, 32, SDL_PIXELFORMAT_ABGR8888);
                    if (scaled) {
                        SDL_BlitScaled(raw, nullptr, scaled, nullptr);
                        SDL_FreeSurface(raw);
                        std::lock_guard<std::mutex> lk(poster_mtx_);
                        decoded_posters_.push_back(DecodedPoster{id, scaled});
                    } else {
                        SDL_FreeSurface(raw);
                    }
                    continue;
                }
                // Corrupt/incomplete cached image from an earlier run: remove and re-fetch
                fs::remove(cache_path, ec);
            }
            to_download.emplace_back(id, url);
        }

        if (to_download.empty() || offline_.load()) return;

        // Wait briefly on startup so user-triggered fetches take priority cleanly
        std::this_thread::sleep_for(std::chrono::milliseconds(300));
        void* curl_handle = net::create_reusable_handle();
        int consecutive_failures = 0;

        while (!to_download.empty()) {
            while (!stop_posters_.load() && task_busy_.load()) {
                std::this_thread::sleep_for(std::chrono::milliseconds(50));
            }
            if (stop_posters_.load()) break;

            // Pick the highest-priority visible/nearby poster first
            size_t pick = 0;
            {
                std::lock_guard<std::mutex> lk(poster_mtx_);
                bool found_prio = false;
                for (const auto& pid : priority_poster_ids_) {
                    for (size_t i = 0; i < to_download.size(); ++i) {
                        if (to_download[i].first == pid) {
                            pick = i;
                            found_prio = true;
                            break;
                        }
                    }
                    if (found_prio) break;
                }
            }
            auto [id, url] = std::move(to_download[pick]);
            to_download.erase(to_download.begin() + static_cast<std::ptrdiff_t>(pick));

            std::string cache_path = std::string(POSTER_DIR) + "/" + id + ".img";
            std::string tmp_path = cache_path + ".tmp";
            bool dl_ok = false;
            {
                std::lock_guard<std::mutex> nlk(net_mtx_);
                if (!stop_posters_.load() && !task_busy_.load()) {
                    std::string err;
                    dl_ok = net::download_file(url, tmp_path,
                        [this](std::uint64_t, std::uint64_t) -> bool {
                            return !stop_posters_.load() && !task_busy_.load();
                        }, err, curl_handle);
                }
            }

            if (!dl_ok) {
                fs::remove(tmp_path, ec);
                if (!task_busy_.load()) {
                    consecutive_failures++;
                    if (consecutive_failures >= 15) {
                        logger::log("Poster loader paused: 15 consecutive failures");
                        break;
                    }
                }
                continue;
            }
            consecutive_failures = 0;
            if (stop_posters_.load()) {
                fs::remove(tmp_path, ec);
                break;
            }

            SDL_Surface* raw = IMG_Load(tmp_path.c_str());
            if (!raw) {
                logger::log("IMG_Load failed for " + id + ": " + IMG_GetError());
                fs::remove(tmp_path, ec);
                continue;
            }
            fs::remove(cache_path, ec);
            fs::rename(tmp_path, cache_path, ec);
            SDL_SetSurfaceBlendMode(raw, SDL_BLENDMODE_NONE);

            SDL_Surface* scaled = SDL_CreateRGBSurfaceWithFormat(0, 160, 224, 32, SDL_PIXELFORMAT_ABGR8888);
            if (scaled) {
                SDL_BlitScaled(raw, nullptr, scaled, nullptr);
                SDL_FreeSurface(raw);
                std::lock_guard<std::mutex> lk(poster_mtx_);
                decoded_posters_.push_back(DecodedPoster{id, scaled});
            } else {
                SDL_FreeSurface(raw);
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(15));
        }

        net::destroy_reusable_handle(curl_handle);
    });
}

void AppUI::pump_decoded_posters() {
    std::vector<DecodedPoster> ready;
    {
        std::lock_guard<std::mutex> lk(poster_mtx_);
        if (decoded_posters_.empty()) return;
        ready.swap(decoded_posters_);
    }
    for (auto& dp : ready) {
        if (dp.surface) {
            if (posters_.find(dp.id) == posters_.end()) {
                SDL_Texture* tex = SDL_CreateTextureFromSurface(renderer_, dp.surface);
                if (tex) {
                    posters_[dp.id] = tex;
                }
            }
            SDL_FreeSurface(dp.surface);
        }
    }
}

void AppUI::update_filtered() {
    filtered_indices_.clear();
    const auto& games = catalog_.games();
    for (int i = 0; i < static_cast<int>(games.size()); ++i) {
        const auto& g = games[i];
        bool match = false;
        switch (tab_) {
            case FilterTab::All: match = true; break;
            case FilterTab::Recomps: match = (g.kind == "recomp"); break;
            case FilterTab::Decomps: match = (g.kind == "decomp"); break;
            case FilterTab::Wrappers: match = (g.kind == "wrapper"); break;
            case FilterTab::NoOC: match = (g.oc_status == "no_oc"); break;
            case FilterTab::Installed: match = catalog_.is_installed(g); break;
        }
        if (match && game_matches_search(g, search_query_)) {
            filtered_indices_.push_back(i);
        }
    }
    if (selected_ >= static_cast<int>(filtered_indices_.size())) {
        selected_ = std::max(0, static_cast<int>(filtered_indices_.size()) - 1);
    }
    scroll_row_ = selected_ / 3;
    if (scroll_row_ > 0 && static_cast<int>(filtered_indices_.size()) > 6) {
        int max_row = (static_cast<int>(filtered_indices_.size()) - 1) / 3;
        scroll_row_ = std::min(scroll_row_, std::max(0, max_row - 1));
    } else {
        scroll_row_ = 0;
    }
    update_poster_priorities();
}

void AppUI::run() {
    u64 held_dir_prev = 0;
    Uint32 held_next_ms = 0;

    while (running_ && appletMainLoop()) {
        padUpdate(&pad_);
        u64 kDown = padGetButtonsDown(&pad_);
        u64 kHeld = padGetButtons(&pad_);

        if (kDown & HidNpadButton_A) handle_button(BTN_A);
        if (kDown & HidNpadButton_B) handle_button(BTN_B);
        if (kDown & HidNpadButton_X) handle_button(BTN_X);
        if (kDown & HidNpadButton_Y) handle_button(BTN_Y);
        if (kDown & HidNpadButton_L) handle_button(BTN_L);
        if (kDown & HidNpadButton_R) handle_button(BTN_R);
        if (kDown & HidNpadButton_ZL) handle_button(BTN_ZL);
        if (kDown & HidNpadButton_ZR) handle_button(BTN_ZR);
        if (kDown & HidNpadButton_Plus) handle_button(BTN_PLUS);
        if (kDown & HidNpadButton_Minus) handle_button(BTN_MINUS);
        if (kDown & HidNpadButton_StickR) handle_button(BTN_RSTICK);
        if (kDown & HidNpadButton_AnyLeft) handle_button(BTN_LEFT);
        if (kDown & HidNpadButton_AnyRight) handle_button(BTN_RIGHT);
        if (kDown & HidNpadButton_AnyUp) handle_button(BTN_UP);
        if (kDown & HidNpadButton_AnyDown) handle_button(BTN_DOWN);

        // Smooth hold-to-repeat for navigating 300+ ports
        constexpr u64 DIR_MASK = HidNpadButton_AnyLeft | HidNpadButton_AnyRight |
                                 HidNpadButton_AnyUp | HidNpadButton_AnyDown;
        u64 cur_dir = kHeld & DIR_MASK;
        Uint32 now = SDL_GetTicks();
        if (cur_dir == 0) {
            held_dir_prev = 0;
        } else if (cur_dir != held_dir_prev) {
            held_dir_prev = cur_dir;
            held_next_ms = now + 320;
        } else if (now >= held_next_ms) {
            if (cur_dir & HidNpadButton_AnyLeft) handle_button(BTN_LEFT);
            if (cur_dir & HidNpadButton_AnyRight) handle_button(BTN_RIGHT);
            if (cur_dir & HidNpadButton_AnyUp) handle_button(BTN_UP);
            if (cur_dir & HidNpadButton_AnyDown) handle_button(BTN_DOWN);
            held_next_ms = now + 90;
        }

        HidTouchScreenState tstate{};
        if (hidGetTouchScreenStates(&tstate, 1) && tstate.count > 0) {
            last_touch_x_ = static_cast<float>(tstate.touches[0].x) / static_cast<float>(SCREEN_W);
            last_touch_y_ = static_cast<float>(tstate.touches[0].y) / static_cast<float>(SCREEN_H);
            prev_touching_ = true;
        } else if (prev_touching_) {
            prev_touching_ = false;
            handle_touch(last_touch_x_, last_touch_y_);
        }

        pump_decoded_posters();
        if (need_refilter_.exchange(false)) {
            update_filtered();
        }
        draw();
    }
}

void AppUI::handle_button(int btn) {
    bool task_busy = false;
    {
        std::lock_guard<std::mutex> lk(task_mtx_);
        task_busy = task_.active;
    }

    if (btn == BTN_PLUS) {
        if (!task_busy) running_ = false;
        return;
    }

    if (task_busy) {
        if (btn == BTN_B) {
            cancel_task_ = true;
        }
        return;
    }

    bool upd_open = false;
    {
        std::lock_guard<std::mutex> ulk(update_mtx_);
        upd_open = update_info_.prompt_open;
    }
    if (upd_open) {
        if (btn == BTN_LEFT || btn == BTN_RIGHT) {
            update_btn_ = 1 - update_btn_;
        } else if (btn == BTN_B) {
            std::lock_guard<std::mutex> ulk(update_mtx_);
            update_info_.prompt_open = false;
        } else if (btn == BTN_A) {
            if (update_btn_ == 0) {
                start_self_update();
            } else {
                std::lock_guard<std::mutex> ulk(update_mtx_);
                update_info_.prompt_open = false;
            }
        }
        return;
    }

    if (missing_prompt_.open) {
        if (btn == BTN_LEFT || btn == BTN_RIGHT) {
            missing_prompt_.btn = 1 - missing_prompt_.btn;
        } else if (btn == BTN_B) {
            if (missing_prompt_.game_idx >= 0) {
                dismissed_missing_[catalog_.games()[missing_prompt_.game_idx].id] = true;
            }
            missing_prompt_.open = false;
        } else if (btn == BTN_A) {
            if (missing_prompt_.btn == 0) {
                start_download_missing_assets();
            } else {
                if (missing_prompt_.game_idx >= 0) {
                    dismissed_missing_[catalog_.games()[missing_prompt_.game_idx].id] = true;
                }
                missing_prompt_.open = false;
            }
        }
        return;
    }

    if (!in_detail_) {
        int count = static_cast<int>(filtered_indices_.size());
        if (btn == BTN_L) {
            int t = (static_cast<int>(tab_) + 5) % 6;
            tab_ = static_cast<FilterTab>(t);
            selected_ = 0;
            update_filtered();
        } else if (btn == BTN_R) {
            int t = (static_cast<int>(tab_) + 1) % 6;
            tab_ = static_cast<FilterTab>(t);
            selected_ = 0;
            update_filtered();
        } else if (btn == BTN_RIGHT && count > 0) {
            selected_ = std::min(count - 1, selected_ + 1);
        } else if (btn == BTN_LEFT && count > 0) {
            selected_ = std::max(0, selected_ - 1);
        } else if (btn == BTN_DOWN && count > 0) {
            selected_ = std::min(count - 1, selected_ + 3);
        } else if (btn == BTN_UP && count > 0) {
            selected_ = std::max(0, selected_ - 3);
        } else if (btn == BTN_ZL && count > 0) {
            selected_ = (selected_ + 18 < count) ? (selected_ + 18) : 0;
        } else if (btn == BTN_A && count > 0) {
            in_detail_ = true;
            detail_btn_ = 0;
            int gidx = filtered_indices_[selected_];
            if (!catalog_.games()[gidx].remote.fetched && catalog_.games()[gidx].installable && !offline_.load()) {
                start_fetch_release(gidx);
            } else {
                if (offline_.load() && !catalog_.games()[gidx].remote.fetched) {
                    catalog_.games()[gidx].remote.error = "Offline Mode (GitHub checks disabled)";
                }
                check_missing_release_assets(gidx);
            }
        } else if (btn == BTN_Y && count > 0) {
            if (offline_.load()) {
                toast_msg_ = "Offline Mode active — press R-Stick (or tap OFFLINE) to go online";
                toast_until_ = SDL_GetTicks() + 3000;
            } else {
                start_fetch_release(filtered_indices_[selected_]);
            }
        } else if (btn == BTN_X) {
            open_search_keyboard();
        } else if (btn == BTN_B && !search_query_.empty()) {
            search_query_.clear();
            selected_ = 0;
            update_filtered();
        } else if (btn == BTN_MINUS) {
            start_sync_catalog();
        } else if (btn == BTN_ZR) {
            start_scan_all_roms();
        } else if (btn == BTN_RSTICK) {
            toggle_offline_mode();
        }

        int row = selected_ / 3;
        int prev_scroll = scroll_row_;
        if (row < scroll_row_) scroll_row_ = row;
        if (row >= scroll_row_ + 2) scroll_row_ = row - 1;
        if (scroll_row_ != prev_scroll) update_poster_priorities();
    } else {
        int gidx = filtered_indices_[selected_];
        bool inst = catalog_.is_installed(catalog_.games()[gidx]);

        if (btn == BTN_B) {
            in_detail_ = false;
            return;
        } else if (btn == BTN_LEFT) {
            detail_btn_ = std::max(0, detail_btn_ - 1);
        } else if (btn == BTN_RIGHT) {
            detail_btn_ = std::min(3, detail_btn_ + 1);
        } else if (btn == BTN_A) {
            if (detail_btn_ == 0) {
                if (inst) {
                    launch_game(gidx);
                } else if (offline_.load()) {
                    start_scan_sd_ports();
                } else {
                    start_install_game(gidx);
                }
            } else if (detail_btn_ == 1) {
                if (offline_.load()) {
                    start_verify_rom(gidx);
                } else if (inst) {
                    start_install_game(gidx);
                } else {
                    start_fetch_release(gidx);
                }
            } else if (detail_btn_ == 2) {
                if (inst) {
                    uninstall_game(gidx);
                } else if (offline_.load()) {
                    toggle_offline_mode();
                    if (!offline_.load() && catalog_.games()[gidx].installable) {
                        start_fetch_release(gidx);
                    }
                } else {
                    start_fetch_release(gidx);
                }
            } else if (detail_btn_ == 3) {
                in_detail_ = false;
            }
        } else if (btn == BTN_Y) {
            if (offline_.load()) {
                toast_msg_ = "Offline Mode active — press R-Stick (or Go Online) first";
                toast_until_ = SDL_GetTicks() + 3000;
            } else {
                start_fetch_release(gidx);
            }
        } else if (btn == BTN_X) {
            start_verify_rom(gidx);
        } else if (btn == BTN_RSTICK) {
            toggle_offline_mode();
        }
    }
}

void AppUI::handle_touch(float nx, float ny) {
    bool task_busy = false;
    {
        std::lock_guard<std::mutex> lk(task_mtx_);
        task_busy = task_.active;
    }
    if (task_busy) return;

    int x = static_cast<int>(nx * SCREEN_W);
    int y = static_cast<int>(ny * SCREEN_H);

    bool upd_open = false;
    {
        std::lock_guard<std::mutex> ulk(update_mtx_);
        upd_open = update_info_.prompt_open;
    }
    if (upd_open) {
        if (y >= 412 && y <= 466) {
            if (x >= 350 && x <= 590) {
                start_self_update();
                return;
            }
            if (x >= 690 && x <= 930) {
                std::lock_guard<std::mutex> ulk(update_mtx_);
                update_info_.prompt_open = false;
                return;
            }
        }
        return;
    }

    if (missing_prompt_.open) {
        if (y >= 412 && y <= 466) {
            if (x >= 350 && x <= 590) {
                start_download_missing_assets();
                return;
            }
            if (x >= 690 && x <= 930) {
                if (missing_prompt_.game_idx >= 0) {
                    dismissed_missing_[catalog_.games()[missing_prompt_.game_idx].id] = true;
                }
                missing_prompt_.open = false;
                return;
            }
        }
        return;
    }

    if (!in_detail_) {
        if (y >= 16 && y <= 60) {
            for (int t = 0; t < 6; ++t) {
                int tx = 240 + t * 168;
                if (x >= tx && x <= tx + 158) {
                    tab_ = static_cast<FilterTab>(t);
                    selected_ = 0;
                    update_filtered();
                    return;
                }
            }
        }
        if (x >= 1090 && x <= 1244 && y >= 76 && y <= 104) {
            toggle_offline_mode();
            return;
        }
        for (int slot = 0; slot < 6; ++slot) {
            int idx = scroll_row_ * 3 + slot;
            if (idx >= static_cast<int>(filtered_indices_.size())) break;
            int col = slot % 3;
            int row = slot / 3;
            int cx = 44 + col * 404;
            int cy = 104 + row * 276;
            if (x >= cx && x <= cx + 384 && y >= cy && y <= cy + 256) {
                selected_ = idx;
                in_detail_ = true;
                detail_btn_ = 0;
                int gidx = filtered_indices_[selected_];
                if (!catalog_.games()[gidx].remote.fetched && catalog_.games()[gidx].installable && !offline_.load()) {
                    start_fetch_release(gidx);
                } else {
                    if (offline_.load() && !catalog_.games()[gidx].remote.fetched) {
                        catalog_.games()[gidx].remote.error = "Offline Mode (GitHub checks disabled)";
                    }
                    check_missing_release_assets(gidx);
                }
                return;
            }
        }
    } else {
        if (x < 96 || x > 1184 || y < 68 || y > 652) {
            in_detail_ = false;
            return;
        }
        if (y >= 566 && y <= 620) {
            for (int b = 0; b < 4; ++b) {
                int bx = 136 + b * 250;
                if (x >= bx && x <= bx + 230) {
                    detail_btn_ = b;
                    handle_button(BTN_A);
                    return;
                }
            }
        }
    }
}

void AppUI::open_search_keyboard() {
    SwkbdConfig kbd{};
    if (R_FAILED(swkbdCreate(&kbd, 0))) {
        toast_msg_ = "On-screen keyboard unavailable";
        toast_until_ = SDL_GetTicks() + 3000;
        return;
    }
    swkbdConfigMakePresetDefault(&kbd);
    swkbdConfigSetHeaderText(&kbd, "Search Switch Ports");
    swkbdConfigSetGuideText(&kbd, "Title, console (N64, GC, Xbox), or repo...");
    swkbdConfigSetOkButtonText(&kbd, "Search");
    swkbdConfigSetStringLenMin(&kbd, 0);
    swkbdConfigSetStringLenMax(&kbd, 64);
    if (!search_query_.empty()) {
        swkbdConfigSetInitialText(&kbd, search_query_.c_str());
    }

    char out[65]{};
    Result rc = swkbdShow(&kbd, out, sizeof(out));
    swkbdClose(&kbd);

    if (R_SUCCEEDED(rc)) {
        search_query_ = out;
        selected_ = 0;
        update_filtered();
    }
}

void AppUI::start_fetch_release(int game_idx) {
    if (offline_.load()) {
        catalog_.games()[game_idx].remote.error = "Offline Mode (GitHub checks disabled)";
        return;
    }
    if (!catalog_.games()[game_idx].installable) {
        catalog_.games()[game_idx].remote.error = "PC setup / web installer / external download";
        return;
    }
    if (worker_.joinable()) worker_.join();
    cancel_task_ = false;
    task_busy_ = true;

    const auto& g = catalog_.games()[game_idx];
    {
        std::lock_guard<std::mutex> lk(task_mtx_);
        task_ = TaskStatus{true, false, "Checking GitHub Release", g.repo, 0, 0};
    }

    worker_ = std::thread([this, game_idx]() {
        auto& game = catalog_.games()[game_idx];
        logger::log("Fetching release for " + game.repo + " (" + game.release_tag + ")");
        ReleaseInfo rel;
        {
            std::lock_guard<std::mutex> nlk(net_mtx_);
            rel = net::fetch_github_release(game.repo, game.release_tag, game.asset_match);
        }
        game.remote = rel;
        logger::log(rel.fetched
            ? ("Fetched: " + rel.tag + " (" + std::to_string(rel.assets.size()) + " Switch asset(s))")
            : ("Fetch failed: " + rel.error));

        task_busy_ = false;
        {
            std::lock_guard<std::mutex> lk(task_mtx_);
            task_.active = false;
            if (!rel.fetched) {
                toast_msg_ = rel.error;
                toast_until_ = SDL_GetTicks() + 3500;
            } else {
                toast_msg_ = "Latest: " + format_assets_summary(rel);
                toast_until_ = SDL_GetTicks() + 3500;
            }
        }
        if (rel.fetched) {
            check_missing_release_assets(game_idx);
        }
    });
}

void AppUI::check_missing_release_assets(int game_idx) {
    if (game_idx < 0 || game_idx >= static_cast<int>(catalog_.games().size())) return;
    const auto& g = catalog_.games()[game_idx];
    if (!g.remote.fetched || !catalog_.is_installed(g)) return;
    if (dismissed_missing_[g.id]) return;

    std::string nro = catalog_.get_nro_path(g);
    if (nro.empty()) return;
    fs::path nro_dir = fs::path(nro).parent_path();

    std::vector<ReleaseAsset> missing;
    bool has_zip = false;
    std::error_code ec;
    for (const auto& a : g.remote.assets) {
        if (ends_with_ci(a.name, ".zip")) {
            has_zip = true;
            continue;
        }
        if (ends_with_ci(a.name, ".nro")) continue;
        if (!fs::exists(nro_dir / a.name, ec)) {
            missing.push_back(a);
        }
    }

    if (!missing.empty()) {
        missing_prompt_.open = true;
        missing_prompt_.game_idx = game_idx;
        missing_prompt_.missing = std::move(missing);
        missing_prompt_.include_zip = has_zip;
        missing_prompt_.btn = 0;
    }
}

void AppUI::start_download_missing_assets() {
    int game_idx = missing_prompt_.game_idx;
    auto missing = missing_prompt_.missing;
    bool include_zip = missing_prompt_.include_zip;
    missing_prompt_.open = false;

    if (game_idx < 0 || game_idx >= static_cast<int>(catalog_.games().size())) return;
    if (worker_.joinable()) worker_.join();
    cancel_task_ = false;
    task_busy_ = true;

    const auto& g = catalog_.games()[game_idx];
    {
        std::lock_guard<std::mutex> lk(task_mtx_);
        task_ = TaskStatus{true, false, "Downloading Release Assets", g.title, 0, 1};
    }

    worker_ = std::thread([this, game_idx, missing = std::move(missing), include_zip]() {
        struct BusyGuard {
            std::atomic<bool>& b;
            ~BusyGuard() { b = false; }
        } guard{task_busy_};
        std::lock_guard<std::mutex> nlk(net_mtx_);

        const auto& game = catalog_.games()[game_idx];
        std::string nro = catalog_.get_nro_path(game);
        fs::path nro_dir = nro.empty() ? fs::path(game.install_dir) : fs::path(nro).parent_path();
        std::error_code ec;
        fs::create_directories(nro_dir, ec);

        int ok_count = 0;

        // If release also ships a ZIP (e.g. nsmbw-nx with banners/ + assets.json), extract it too
        if (include_zip) {
            for (const auto& a : game.remote.assets) {
                if (!ends_with_ci(a.name, ".zip")) continue;
                std::string tmp_zip = "sdmc:/switch/RecompNX/tmp_" + game.id + "_" + a.name;
                {
                    std::lock_guard<std::mutex> lk(task_mtx_);
                    task_.detail = "Downloading " + a.name;
                    task_.current = 0;
                    task_.total = a.size_bytes;
                }
                std::string err;
                if (net::download_file(a.download_url, tmp_zip,
                        [this](std::uint64_t dl, std::uint64_t tot) -> bool {
                            std::lock_guard<std::mutex> lk(task_mtx_);
                            task_.current = dl;
                            if (tot > 0) task_.total = tot;
                            return !cancel_task_.load();
                        }, err)) {
                    std::string target = archive::zip_has_switch_root(tmp_zip) ? "sdmc:/" : nro_dir.string();
                    {
                        std::lock_guard<std::mutex> lk(task_mtx_);
                        task_.detail = "Extracting " + a.name + "...";
                        task_.current = 0;
                        task_.total = 1;
                    }
                    if (archive::extract_zip(tmp_zip, target,
                            [this](int cur, int tot, const std::string& fn) {
                                std::lock_guard<std::mutex> lk(task_mtx_);
                                task_.detail = "Extracting: " + fn;
                                task_.current = static_cast<std::uint64_t>(cur);
                                task_.total = static_cast<std::uint64_t>(std::max(1, tot));
                            }, err)) {
                        ok_count++;
                    }
                    fs::remove(tmp_zip, ec);
                }
            }
        }

        for (const auto& asset : missing) {
            if (cancel_task_.load()) break;
            std::string dst = (nro_dir / asset.name).string();
            if (fs::exists(dst, ec)) {
                ok_count++;
                continue;
            }
            {
                std::lock_guard<std::mutex> lk(task_mtx_);
                task_.detail = "Downloading " + asset.name;
                task_.current = 0;
                task_.total = asset.size_bytes;
            }
            std::string err;
            logger::log("Downloading missing companion asset: " + asset.download_url + " -> " + dst);
            if (net::download_file(asset.download_url, dst,
                    [this](std::uint64_t dl, std::uint64_t tot) -> bool {
                        std::lock_guard<std::mutex> lk(task_mtx_);
                        task_.current = dl;
                        if (tot > 0) task_.total = tot;
                        return !cancel_task_.load();
                    }, err)) {
                ok_count++;
            }
        }

        std::lock_guard<std::mutex> lk(task_mtx_);
        task_.active = false;
        toast_msg_ = cancel_task_
            ? "Asset download cancelled"
            : ("Downloaded " + std::to_string(ok_count) + " release asset file(s) for " + game.title);
        toast_until_ = SDL_GetTicks() + 4500;
    });
}

void AppUI::start_install_game(int game_idx) {
    if (offline_.load()) {
        toast_msg_ = "Offline Mode: Copy .nro to sdmc:/switch/ and press ZR to scan";
        toast_until_ = SDL_GetTicks() + 3500;
        return;
    }
    if (!catalog_.games()[game_idx].installable) {
        toast_msg_ = "Requires PC setup or manual build (see GitHub README)";
        toast_until_ = SDL_GetTicks() + 3500;
        return;
    }
    if (worker_.joinable()) worker_.join();
    cancel_task_ = false;
    task_busy_ = true;

    const auto& g = catalog_.games()[game_idx];
    {
        std::lock_guard<std::mutex> lk(task_mtx_);
        task_ = TaskStatus{true, false, "Installing " + g.title, "Fetching release info...", 0, 0};
    }

    worker_ = std::thread([this, game_idx]() {
        struct BusyGuard {
            std::atomic<bool>& b;
            ~BusyGuard() { b = false; }
        } guard{task_busy_};
        std::lock_guard<std::mutex> nlk(net_mtx_);
        auto& game = catalog_.games()[game_idx];
        if (!game.remote.fetched) {
            game.remote = net::fetch_github_release(game.repo, game.release_tag, game.asset_match);
        }
        if (!game.remote.fetched || game.remote.assets.empty()) {
            std::lock_guard<std::mutex> lk(task_mtx_);
            task_.active = false;
            toast_msg_ = "Install failed: " + game.remote.error;
            toast_until_ = SDL_GetTicks() + 4000;
            return;
        }

        std::error_code ec;
        fs::create_directories(game.install_dir, ec);
        std::string final_nro;
        int downloaded_count = 0;

        // Pass 1: Extract any ZIP assets first
        for (const auto& asset : game.remote.assets) {
            if (!ends_with_ci(asset.name, ".zip")) continue;
            std::string tmp_zip = "sdmc:/switch/RecompNX/tmp_" + game.id + "_" + asset.name;
            {
                std::lock_guard<std::mutex> lk(task_mtx_);
                task_.detail = "Downloading " + asset.name;
                task_.current = 0;
                task_.total = asset.size_bytes;
            }
            std::string err;
            logger::log("Downloading ZIP: " + asset.download_url);
            bool ok = net::download_file(asset.download_url, tmp_zip,
                [this](std::uint64_t dl, std::uint64_t tot) -> bool {
                    std::lock_guard<std::mutex> lk(task_mtx_);
                    task_.current = dl;
                    if (tot > 0) task_.total = tot;
                    return !cancel_task_.load();
                }, err);
            if (!ok) {
                std::lock_guard<std::mutex> lk(task_mtx_);
                task_.active = false;
                toast_msg_ = cancel_task_ ? "Download cancelled" : err;
                toast_until_ = SDL_GetTicks() + 4000;
                return;
            }

            std::string extract_target = archive::zip_has_switch_root(tmp_zip) ? "sdmc:/" : game.install_dir;
            {
                std::lock_guard<std::mutex> lk(task_mtx_);
                task_.detail = "Extracting " + asset.name + "...";
                task_.current = 0;
                task_.total = 1;
            }
            ok = archive::extract_zip(tmp_zip, extract_target,
                [this](int cur, int tot, const std::string& fname) {
                    std::lock_guard<std::mutex> lk(task_mtx_);
                    task_.detail = "Extracting: " + fname;
                    task_.current = static_cast<std::uint64_t>(cur);
                    task_.total = static_cast<std::uint64_t>(std::max(1, tot));
                }, err);
            fs::remove(tmp_zip, ec);
            if (!ok) {
                logger::log("Extract failed: " + err);
                std::lock_guard<std::mutex> lk(task_mtx_);
                task_.active = false;
                toast_msg_ = err;
                toast_until_ = SDL_GetTicks() + 4000;
                return;
            }
            downloaded_count++;
            std::string found = archive::find_nro_in_dir(game.install_dir, game.nro_name);
            if (!found.empty()) final_nro = found;
        }

        // Pass 2: Download standalone .nro ONLY if no .nro was extracted from a ZIP
        if (final_nro.empty()) {
            for (const auto& asset : game.remote.assets) {
                if (!ends_with_ci(asset.name, ".nro")) continue;
                std::string nro_dest = game.install_dir + "/" + asset.name;
                {
                    std::lock_guard<std::mutex> lk(task_mtx_);
                    task_.detail = "Downloading " + asset.name;
                    task_.current = 0;
                    task_.total = asset.size_bytes;
                }
                std::string err;
                logger::log("Downloading NRO: " + asset.download_url + " -> " + nro_dest);
                bool ok = net::download_file(asset.download_url, nro_dest,
                    [this](std::uint64_t dl, std::uint64_t tot) -> bool {
                        std::lock_guard<std::mutex> lk(task_mtx_);
                        task_.current = dl;
                        if (tot > 0) task_.total = tot;
                        return !cancel_task_.load();
                    }, err);
                if (!ok) {
                    std::lock_guard<std::mutex> lk(task_mtx_);
                    task_.active = false;
                    toast_msg_ = cancel_task_ ? "Download cancelled" : err;
                    toast_until_ = SDL_GetTicks() + 4000;
                    return;
                }
                final_nro = nro_dest;
                downloaded_count++;
                break;
            }
        }

        if (final_nro.empty() || !fs::exists(final_nro, ec)) {
            std::lock_guard<std::mutex> lk(task_mtx_);
            task_.active = false;
            toast_msg_ = "Installed, but .nro not found in " + game.install_dir;
            toast_until_ = SDL_GetTicks() + 4000;
            return;
        }

        // Pass 3: Download ALL companion files (.bin shaders, .json, .o2r, .toml, etc.) next to the .nro
        fs::path nro_dir = fs::path(final_nro).parent_path();
        for (const auto& asset : game.remote.assets) {
            if (ends_with_ci(asset.name, ".zip") || ends_with_ci(asset.name, ".nro")) continue;
            std::string comp_dest = (nro_dir / asset.name).string();
            {
                std::lock_guard<std::mutex> lk(task_mtx_);
                task_.detail = "Downloading companion: " + asset.name;
                task_.current = 0;
                task_.total = asset.size_bytes;
            }
            std::string err;
            logger::log("Downloading companion asset: " + asset.download_url + " -> " + comp_dest);
            bool ok = net::download_file(asset.download_url, comp_dest,
                [this](std::uint64_t dl, std::uint64_t tot) -> bool {
                    std::lock_guard<std::mutex> lk(task_mtx_);
                    task_.current = dl;
                    if (tot > 0) task_.total = tot;
                    return !cancel_task_.load();
                }, err);
            if (!ok) {
                logger::log("Companion download failed (" + asset.name + "): " + err);
            } else {
                downloaded_count++;
            }
        }

        catalog_.mark_installed(game.id, game.remote.tag, final_nro);
        logger::log("Installed " + game.id + " (" + game.remote.tag + ", " +
                    std::to_string(downloaded_count) + " asset(s)) -> " + final_nro);

        if (!game.required_file.empty() || game.rom_format == "gc_disc" ||
            fs::exists("sdmc:/switch/RecompNX/roms", ec)) {
            {
                std::lock_guard<std::mutex> lk(task_mtx_);
                task_.detail = "Checking RecompNX/roms/ for matching ROM/assets...";
                task_.current = 0;
                task_.total = 1;
            }
            auto rres = rommgr::provision_or_verify_rom(game, catalog_.get_required_file_path(game),
                [this](std::uint64_t d, std::uint64_t t, const std::string& s) {
                std::lock_guard<std::mutex> lk(task_mtx_);
                task_.detail = s;
                task_.current = d;
                task_.total = std::max<std::uint64_t>(1, t);
            });
            std::lock_guard<std::mutex> lk(task_mtx_);
            task_.active = false;
            if (rres.ok || !game.required_file.empty()) {
                toast_msg_ = "Installed " + game.title + " (" + std::to_string(downloaded_count) + " file(s)) | " + rres.message;
            } else {
                toast_msg_ = "Installed " + game.title + " (" + game.remote.tag + ", " + std::to_string(downloaded_count) + " file(s))";
            }
            toast_until_ = SDL_GetTicks() + 4500;
            return;
        }

        std::lock_guard<std::mutex> lk(task_mtx_);
        task_.active = false;
        toast_msg_ = "Installed " + game.title + " (" + game.remote.tag + ")";
        toast_until_ = SDL_GetTicks() + 3500;
    });
}

void AppUI::start_verify_rom(int game_idx) {
    if (worker_.joinable()) worker_.join();
    cancel_task_ = false;

    {
        std::lock_guard<std::mutex> lk(task_mtx_);
        task_ = TaskStatus{true, false, "Checking ROM / Assets", "Scanning RecompNX/roms/ and game folder...", 0, 1};
    }

    worker_ = std::thread([this, game_idx]() {
        const auto& game = catalog_.games()[game_idx];
        auto rres = rommgr::provision_or_verify_rom(game, catalog_.get_required_file_path(game),
            [this](std::uint64_t d, std::uint64_t t, const std::string& s) {
            std::lock_guard<std::mutex> lk(task_mtx_);
            task_.detail = s;
            task_.current = d;
            task_.total = std::max<std::uint64_t>(1, t);
        });

        std::lock_guard<std::mutex> lk(task_mtx_);
        task_.active = false;
        toast_msg_ = rres.message;
        toast_until_ = SDL_GetTicks() + 4500;
    });
}

void AppUI::start_scan_all_roms() {
    if (worker_.joinable()) worker_.join();
    cancel_task_ = false;

    {
        std::lock_guard<std::mutex> lk(task_mtx_);
        task_ = TaskStatus{true, false, "Scanning RecompNX/roms/", "Checking all installed ports...", 0, 1};
    }

    worker_ = std::thread([this]() {
        int found_sd = catalog_.scan_sd_ports();
        if (found_sd > 0) {
            need_refilter_ = true;
        }
        const auto& games = catalog_.games();
        int installed_count = 0;
        int ready_count = 0;
        for (size_t i = 0; i < games.size(); ++i) {
            if (cancel_task_.load()) break;
            const auto& g = games[i];
            if (!catalog_.is_installed(g)) continue;
            installed_count++;
            {
                std::lock_guard<std::mutex> lk(task_mtx_);
                task_.detail = "Checking " + g.title + "...";
                task_.current = static_cast<std::uint64_t>(i + 1);
                task_.total = static_cast<std::uint64_t>(games.size());
            }
            auto rres = rommgr::provision_or_verify_rom(g, catalog_.get_required_file_path(g),
                [this, &g](std::uint64_t d, std::uint64_t t, const std::string& s) {
                    std::lock_guard<std::mutex> lk(task_mtx_);
                    task_.detail = g.title + ": " + s;
                    task_.current = d;
                    task_.total = std::max<std::uint64_t>(1, t);
                });
            if (rres.ok) ready_count++;
        }

        std::lock_guard<std::mutex> lk(task_mtx_);
        task_.active = false;
        if (installed_count == 0) {
            toast_msg_ = "No installed ports found under sdmc:/switch/ yet.";
        } else {
            std::string prefix = found_sd > 0
                ? ("Found " + std::to_string(found_sd) + " new port(s) | ")
                : "";
            toast_msg_ = prefix + "Scanned " + std::to_string(installed_count) + " installed port(s): " +
                         std::to_string(ready_count) + " ready!";
        }
        toast_until_ = SDL_GetTicks() + 4500;
    });
}

void AppUI::start_sync_catalog() {
    if (offline_.load()) {
        toast_msg_ = "Offline Mode active — press R-Stick (or tap OFFLINE) to sync online";
        toast_until_ = SDL_GetTicks() + 3500;
        return;
    }
    if (worker_.joinable()) worker_.join();
    cancel_task_ = false;
    task_busy_ = true;

    {
        std::lock_guard<std::mutex> lk(task_mtx_);
        task_ = TaskStatus{true, false, "Syncing Catalog", "Fetching latest Switch ports...", 0, 1};
    }

    worker_ = std::thread([this]() {
        SyncResult res;
        {
            std::lock_guard<std::mutex> nlk(net_mtx_);
            res = catalog_.sync_remote();
        }
        task_busy_ = false;
        bool restart_posters = false;
        {
            std::lock_guard<std::mutex> lk(task_mtx_);
            task_.active = false;
            if (res.ok) {
                update_filtered();
                restart_posters = (res.added > 0);
            }
            toast_msg_ = res.message;
            toast_until_ = SDL_GetTicks() + 4500;
        }
        if (restart_posters) {
            start_poster_loader();
        }
    });
}

void AppUI::uninstall_game(int game_idx) {
    const auto& g = catalog_.games()[game_idx];
    std::error_code ec;
    fs::remove_all(g.install_dir, ec);
    catalog_.mark_uninstalled(g.id);
    update_filtered();
    toast_msg_ = "Uninstalled " + g.title;
    toast_until_ = SDL_GetTicks() + 3000;
}

void AppUI::launch_game(int game_idx) {
    const auto& g = catalog_.games()[game_idx];
    std::string nro = catalog_.get_nro_path(g);
    if (nro.empty()) {
        toast_msg_ = "Error: .nro not found";
        toast_until_ = SDL_GetTicks() + 3000;
        return;
    }
    if (!g.required_file.empty() && !catalog_.is_rom_ready(g)) {
        toast_msg_ = "Missing ROM/assets! Drop in sdmc:/switch/RecompNX/roms/ and press X";
        toast_until_ = SDL_GetTicks() + 4500;
        return;
    }
    if (!launcher::can_launch_nro()) {
        toast_msg_ = "Launch not supported in this hbmenu mode";
        toast_until_ = SDL_GetTicks() + 3500;
        return;
    }
    launch_nro_path_ = nro;
    running_ = false;
}

void AppUI::draw_rect_filled(int x, int y, int w, int h, SDL_Color c) {
    SDL_SetRenderDrawColor(renderer_, c.r, c.g, c.b, c.a);
    SDL_Rect r{x, y, w, h};
    SDL_RenderFillRect(renderer_, &r);
}

void AppUI::draw_rect_outline(int x, int y, int w, int h, SDL_Color c, int thickness) {
    SDL_SetRenderDrawColor(renderer_, c.r, c.g, c.b, c.a);
    for (int i = 0; i < thickness; ++i) {
        SDL_Rect r{x + i, y + i, w - i * 2, h - i * 2};
        SDL_RenderDrawRect(renderer_, &r);
    }
}

void AppUI::draw_text(const std::string& text, int x, int y, TTF_Font* font, SDL_Color color, int max_w) {
    if (!font || text.empty()) return;
    SDL_Surface* surf = max_w > 0
        ? TTF_RenderUTF8_Blended_Wrapped(font, text.c_str(), color, static_cast<Uint32>(max_w))
        : TTF_RenderUTF8_Blended(font, text.c_str(), color);
    if (!surf) return;
    SDL_Texture* tex = SDL_CreateTextureFromSurface(renderer_, surf);
    if (tex) {
        SDL_Rect dst{x, y, surf->w, surf->h};
        SDL_RenderCopy(renderer_, tex, nullptr, &dst);
        SDL_DestroyTexture(tex);
    }
    SDL_FreeSurface(surf);
}

void AppUI::draw_pill(const std::string& label, int x, int y, TTF_Font* font, SDL_Color bg, SDL_Color fg) {
    int tw = 0, th = 0;
    if (font) TTF_SizeUTF8(font, label.c_str(), &tw, &th);
    int pw = tw + 14;
    int ph = th + 6;
    draw_rect_filled(x, y, pw, ph, bg);
    draw_text(label, x + 7, y + 3, font, fg);
}

void AppUI::draw_poster(const GameEntry& g, int x, int y, int w, int h) {
    auto it = posters_.find(g.id);
    if (it != posters_.end() && it->second) {
        SDL_Rect dst{x, y, w, h};
        SDL_RenderCopy(renderer_, it->second, nullptr, &dst);
        draw_rect_outline(x, y, w, h, COL_BORDER, 1);
    } else {
        draw_rect_filled(x, y, w, h, COL_SLATE_BG);
        draw_rect_outline(x, y, w, h, COL_BORDER, 1);
        draw_text(g.system, x + 10, y + h / 2 - 12, font_md_, COL_TEAL);
    }
}

void AppUI::draw() {
    draw_rect_filled(0, 0, SCREEN_W, SCREEN_H, COL_BG);

    // Top bar
    draw_rect_filled(0, 0, SCREEN_W, 76, COL_TOPBAR);
    draw_rect_filled(0, 75, SCREEN_W, 2, COL_TEAL_DIM);
    draw_text("RecompNX", 30, 18, font_title_, COL_TEAL);
    draw_text("v1.2.1", 176, 30, font_sm_, COL_MUTED);

    const char* tab_names[] = {"All", "Recomps", "Decomps", "Wrappers", "No OC", "Installed"};
    for (int t = 0; t < 6; ++t) {
        int tx = 240 + t * 168;
        bool active = (static_cast<int>(tab_) == t);
        draw_rect_filled(tx, 18, 158, 40, active ? COL_TEAL_DIM : COL_SLATE_BG);
        if (active) draw_rect_outline(tx, 18, 158, 40, COL_TEAL, 2);
        draw_text(tab_names[t], tx + 18, 27, font_md_, active ? COL_TEXT : COL_MUTED);
    }

    if (!search_query_.empty()) {
        draw_text("Search: \"" + search_query_ + "\"   (X: Edit   B: Clear)", 44, 80, font_sm_, COL_TEAL);
    } else if (offline_.load()) {
        draw_text("Offline Mode — Press ZR to scan sdmc:/switch/ & roms/   (R-Stick / tap OFFLINE to switch)", 44, 80, font_sm_, COL_AMBER);
    }

    bool is_off = offline_.load();
    draw_pill(is_off ? "OFFLINE MODE" : "ONLINE", 1106, 78, font_sm_,
              is_off ? COL_AMBER_BG : COL_SLATE_BG,
              is_off ? COL_AMBER : COL_TEAL);

    // Cards grid (3 x 2)
    if (filtered_indices_.empty()) {
        draw_text("No games match this filter.", 480, 320, font_lg_, COL_MUTED);
    } else {
        for (int slot = 0; slot < 6; ++slot) {
            int idx = scroll_row_ * 3 + slot;
            if (idx >= static_cast<int>(filtered_indices_.size())) break;

            const auto& g = catalog_.games()[filtered_indices_[idx]];
            bool sel = (idx == selected_);
            int col = slot % 3;
            int row = slot / 3;
            int cx = 44 + col * 404;
            int cy = 104 + row * 276;

            draw_rect_filled(cx, cy, 384, 256, sel ? COL_CARD_SEL : COL_CARD);
            draw_rect_outline(cx, cy, 384, 256, sel ? COL_TEAL : COL_BORDER, sel ? 3 : 1);

            // Poster thumbnail on left
            draw_poster(g, cx + 14, cy + 16, 114, 160);

            // Top badges on right
            draw_pill(g.system, cx + 140, cy + 16, font_sm_, COL_SLATE_BG, COL_TEXT);
            const char* kind_lbl = (g.kind == "recomp") ? "RECOMP" : (g.kind == "wrapper" ? "WRAPPER" : "DECOMP");
            draw_pill(kind_lbl, cx + 206, cy + 16, font_sm_,
                      g.kind == "recomp" ? COL_TEAL_DIM : COL_SLATE_BG,
                      g.kind == "recomp" ? COL_TEAL : COL_MUTED);
            if (g.status == "wip") {
                draw_pill("WIP", cx + 292, cy + 16, font_sm_, COL_AMBER_BG, COL_AMBER);
            } else if (g.oc_status == "oc") {
                draw_pill("OC", cx + 292, cy + 16, font_sm_, COL_AMBER_BG, COL_AMBER);
            } else if (g.oc_status == "no_oc") {
                draw_pill("NO OC", cx + 292, cy + 16, font_sm_, COL_GREEN_BG, COL_GREEN);
            }

            // Title & Project & short summary
            draw_text(g.title, cx + 140, cy + 48, font_lg_, COL_TEXT, 232);
            draw_text(g.project, cx + 140, cy + 98, font_sm_, COL_TEAL, 232);
            std::string short_desc = g.description.size() > 78 ? (g.description.substr(0, 75) + "...") : g.description;
            draw_text(short_desc, cx + 140, cy + 122, font_sm_, COL_MUTED, 232);

            // Bottom status bar
            bool inst = catalog_.is_installed(g);
            bool has_req = catalog_.has_verifiable_assets(g);
            bool ready = catalog_.is_rom_ready(g);
            if (inst && !has_req) {
                draw_pill("INSTALLED", cx + 14, cy + 212, font_sm_, COL_TEAL_DIM, COL_TEAL);
            } else if (inst && ready) {
                draw_pill("READY TO PLAY", cx + 14, cy + 212, font_sm_, COL_GREEN_BG, COL_GREEN);
            } else if (inst && !ready) {
                draw_pill("NEEDS ASSETS", cx + 14, cy + 212, font_sm_, COL_AMBER_BG, COL_AMBER);
            } else if (!g.installable) {
                draw_pill("PC SETUP / BUILD", cx + 14, cy + 212, font_sm_, COL_AMBER_BG, COL_AMBER);
            } else {
                draw_pill("NOT INSTALLED", cx + 14, cy + 212, font_sm_, COL_SLATE_BG, COL_MUTED);
            }

            std::string ver = catalog_.get_installed_version(g);
            if (!ver.empty()) {
                draw_text(ver, cx + 224, cy + 215, font_sm_, COL_MUTED);
            }
        }
    }

    // Detail Modal
    if (in_detail_ && !filtered_indices_.empty()) {
        draw_rect_filled(0, 0, SCREEN_W, SCREEN_H, SDL_Color{0, 0, 0, 180});
        draw_rect_filled(96, 68, 1088, 584, COL_MODAL);
        draw_rect_outline(96, 68, 1088, 584, COL_TEAL, 2);

        const auto& g = catalog_.games()[filtered_indices_[selected_]];
        bool inst = catalog_.is_installed(g);
        bool has_req = catalog_.has_verifiable_assets(g);
        bool ready = catalog_.is_rom_ready(g);

        // Poster + Header
        draw_poster(g, 136, 98, 168, 236);
        draw_text(g.title, 326, 98, font_title_, COL_TEXT, 820);
        draw_text(g.project + "  •  " + g.repo, 326, 138, font_md_, COL_TEAL, 820);

        draw_pill(g.system, 326, 170, font_sm_, COL_SLATE_BG, COL_TEXT);
        if (g.oc_status == "oc") {
            draw_pill("OVERCLOCK RECOMMENDED", 402, 170, font_sm_, COL_AMBER_BG, COL_AMBER);
        } else if (g.oc_status == "no_oc") {
            draw_pill("RUNS AT STOCK CLOCKS (NO OC)", 402, 170, font_sm_, COL_GREEN_BG, COL_GREEN);
        } else {
            draw_pill("CLOCKS: CHECK README", 402, 170, font_sm_, COL_SLATE_BG, COL_MUTED);
        }
        if (g.status == "wip") {
            draw_pill("WIP / EARLY PORT", 650, 170, font_sm_, COL_AMBER_BG, COL_AMBER);
        }

        draw_text(g.description, 326, 206, font_md_, COL_MUTED, 820);

        // Release & Status box
        draw_rect_filled(326, 286, 818, 148, COL_CARD);
        draw_rect_outline(326, 286, 818, 148, COL_BORDER, 1);

        std::string inst_str = inst ? ("Installed (" + catalog_.get_installed_version(g) + ")") : "Not installed";
        draw_text("Status: " + inst_str, 346, 302, font_md_, COL_TEXT);

        std::string remote_str = g.remote.fetched
            ? format_assets_summary(g.remote)
            : (g.remote.error.empty() ? "Not checked yet (press Y)" : g.remote.error);
        draw_text("GitHub Release: " + remote_str, 346, 336, font_sm_, g.remote.fetched ? COL_TEAL : COL_MUTED, 780);
        draw_text("Install Path: " + g.install_dir, 346, 384, font_sm_, COL_MUTED, 780);

        // Asset readiness box
        SDL_Color box_bg = !has_req ? COL_SLATE_BG : (ready ? COL_GREEN_BG : COL_AMBER_BG);
        SDL_Color box_br = !has_req ? COL_BORDER : (ready ? COL_GREEN : COL_AMBER);
        SDL_Color box_fg = !has_req ? COL_TEAL : (ready ? COL_GREEN : COL_AMBER);
        const char* box_hdr = !has_req
            ? "Game Files & Setup Info (Check Port Requirements)"
            : (ready ? "Game Assets Found (Ready to Play)" : "Game Assets Missing (Bring Your Own Copy)");
        draw_rect_filled(136, 456, 1008, 86, box_bg);
        draw_rect_outline(136, 456, 1008, 86, box_br, 1);
        draw_text(box_hdr, 156, 468, font_md_, box_fg);
        draw_text(g.required_hint, 156, 500, font_sm_, COL_TEXT, 960);

        // Action buttons
        const char* labels[4] = {
            inst ? "Play" : (offline_.load() ? "Scan SD" : "Install"),
            offline_.load() ? "Scan ROM" : (inst ? "Update" : "Check GitHub"),
            inst ? "Uninstall" : (offline_.load() ? "Go Online" : "Refresh"),
            "Back"
        };
        for (int b = 0; b < 4; ++b) {
            int bx = 136 + b * 250;
            bool bsel = (detail_btn_ == b);
            SDL_Color bg = bsel ? (b == 0 ? COL_TEAL_DIM : (b == 2 && inst ? COL_RED_BG : COL_CARD_SEL)) : COL_SLATE_BG;
            SDL_Color br = bsel ? (b == 2 && inst ? COL_RED : COL_TEAL) : COL_BORDER;
            draw_rect_filled(bx, 566, 230, 54, bg);
            draw_rect_outline(bx, 566, 230, 54, br, bsel ? 2 : 1);
            draw_text(labels[b], bx + 26, 581, font_md_, COL_TEXT);
        }
    }

    TaskStatus ts;
    {
        std::lock_guard<std::mutex> lk(task_mtx_);
        ts = task_;
    }

    // Self-Update Prompt Modal
    SelfUpdateInfo upd;
    {
        std::lock_guard<std::mutex> ulk(update_mtx_);
        upd = update_info_;
    }
    if (upd.prompt_open && !ts.active) {
        draw_rect_filled(0, 0, SCREEN_W, SCREEN_H, SDL_Color{0, 0, 0, 190});
        draw_rect_filled(290, 220, 700, 280, COL_MODAL);
        draw_rect_outline(290, 220, 700, 280, COL_TEAL, 2);
        draw_text("RecompNX Update Available!", 330, 250, font_title_, COL_TEAL);
        draw_text(std::string("Installed: ") + RECOMPNX_VERSION + "   ->   Latest: " + upd.new_tag +
                  (upd.asset.size_bytes > 0 ? (" (" + format_bytes(upd.asset.size_bytes) + ")") : ""),
                  330, 304, font_md_, COL_TEXT);
        draw_text("Download the new RecompNX.nro from GitHub and restart automatically?",
                  330, 344, font_sm_, COL_MUTED, 620);

        draw_rect_filled(350, 412, 240, 54, update_btn_ == 0 ? COL_TEAL_DIM : COL_SLATE_BG);
        draw_rect_outline(350, 412, 240, 54, update_btn_ == 0 ? COL_TEAL : COL_BORDER, update_btn_ == 0 ? 2 : 1);
        draw_text("Update Now (A)", 392, 428, font_md_, COL_TEXT);

        draw_rect_filled(690, 412, 240, 54, update_btn_ == 1 ? COL_CARD_SEL : COL_SLATE_BG);
        draw_rect_outline(690, 412, 240, 54, update_btn_ == 1 ? COL_TEAL : COL_BORDER, update_btn_ == 1 ? 2 : 1);
        draw_text("Later (B)", 760, 428, font_md_, COL_TEXT);
    }

    // Missing Companion Release Assets Prompt Modal
    if (missing_prompt_.open && !upd.prompt_open && !ts.active &&
        missing_prompt_.game_idx >= 0 &&
        missing_prompt_.game_idx < static_cast<int>(catalog_.games().size())) {
        const auto& mg = catalog_.games()[missing_prompt_.game_idx];
        std::string files_list;
        for (size_t i = 0; i < missing_prompt_.missing.size(); ++i) {
            if (i > 0) files_list += ", ";
            if (i >= 3) { files_list += "..."; break; }
            files_list += missing_prompt_.missing[i].name;
        }

        draw_rect_filled(0, 0, SCREEN_W, SCREEN_H, SDL_Color{0, 0, 0, 190});
        draw_rect_filled(270, 210, 740, 290, COL_MODAL);
        draw_rect_outline(270, 210, 740, 290, COL_AMBER, 2);
        draw_text("Missing Release Files Detected", 310, 240, font_title_, COL_AMBER);
        draw_text(mg.title + " is installed, but its GitHub release includes additional files:",
                  310, 292, font_md_, COL_TEXT, 660);
        draw_text("Missing: " + files_list, 310, 336, font_md_, COL_TEAL, 660);
        draw_text("Download these files next to the .nro now?", 310, 372, font_sm_, COL_MUTED);

        draw_rect_filled(350, 412, 240, 54, missing_prompt_.btn == 0 ? COL_TEAL_DIM : COL_SLATE_BG);
        draw_rect_outline(350, 412, 240, 54, missing_prompt_.btn == 0 ? COL_TEAL : COL_BORDER, missing_prompt_.btn == 0 ? 2 : 1);
        draw_text("Download (A)", 404, 428, font_md_, COL_TEXT);

        draw_rect_filled(690, 412, 240, 54, missing_prompt_.btn == 1 ? COL_CARD_SEL : COL_SLATE_BG);
        draw_rect_outline(690, 412, 240, 54, missing_prompt_.btn == 1 ? COL_TEAL : COL_BORDER, missing_prompt_.btn == 1 ? 2 : 1);
        draw_text("Skip (B)", 766, 428, font_md_, COL_TEXT);
    }

    // Active Task Progress Overlay
    if (ts.active) {
        draw_rect_filled(0, 0, SCREEN_W, SCREEN_H, SDL_Color{0, 0, 0, 190});
        draw_rect_filled(290, 260, 700, 190, COL_MODAL);
        draw_rect_outline(290, 260, 700, 190, COL_TEAL, 2);
        draw_text(ts.title, 324, 286, font_lg_, COL_TEAL);
        draw_text(ts.detail, 324, 326, font_sm_, COL_TEXT, 632);

        draw_rect_filled(324, 370, 632, 22, COL_SLATE_BG);
        if (ts.total > 0) {
            double frac = std::min(1.0, static_cast<double>(ts.current) / static_cast<double>(ts.total));
            draw_rect_filled(324, 370, static_cast<int>(632 * frac), 22, COL_TEAL);
        }
        draw_text("Press B to cancel", 324, 408, font_sm_, COL_MUTED);
    }

    // Toast
    if (!toast_msg_.empty() && SDL_GetTicks() < toast_until_) {
        draw_rect_filled(44, 624, 1192, 40, COL_TOPBAR);
        draw_rect_outline(44, 624, 1192, 40, COL_TEAL_DIM, 1);
        draw_text(toast_msg_, 62, 634, font_sm_, COL_TEXT, 1150);
    }

    // Footer
    draw_rect_filled(0, 676, SCREEN_W, 44, COL_TOPBAR);
    draw_text(in_detail_
        ? "A: Action   B: Back   X: Scan ROM   Y: Check Release   R3: Offline/Online   +: Exit"
        : "A: Select   X: Search   L/R: Tab   ZR: Scan SD+ROMs   -: Sync   R3: Offline   +: Exit",
        44, 688, font_sm_, COL_MUTED);
    if (!filtered_indices_.empty()) {
        char page_buf[64];
        std::snprintf(page_buf, sizeof(page_buf), "%d / %d", selected_ + 1, static_cast<int>(filtered_indices_.size()));
        draw_text(page_buf, 1160, 688, font_sm_, COL_TEAL);
    }

    SDL_RenderPresent(renderer_);

    if (fb_created_ && canvas_) {
        u32 stride = 0;
        u8* dst = static_cast<u8*>(framebufferBegin(&fb_, &stride));
        if (dst) {
            const u8* src = static_cast<const u8*>(canvas_->pixels);
            const size_t row_bytes = static_cast<size_t>(SCREEN_W) * 4;
            for (int y = 0; y < SCREEN_H; ++y) {
                std::memcpy(dst + static_cast<size_t>(y) * stride,
                            src + static_cast<size_t>(y) * canvas_->pitch,
                            row_bytes);
            }
            framebufferEnd(&fb_);
        }
    }
}
