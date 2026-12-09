#include "ui.hpp"
#include "archive.hpp"
#include "launcher.hpp"
#include "logger.hpp"
#include "net.hpp"
#include "rommgr.hpp"

#include <switch.h>
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <filesystem>

namespace fs = std::filesystem;

namespace {

constexpr int SCREEN_W = 1280;
constexpr int SCREEN_H = 720;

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

// Switch libnx SDL_Joystick button indices
constexpr int BTN_A      = 0;
constexpr int BTN_B      = 1;
constexpr int BTN_X      = 2;
constexpr int BTN_Y      = 3;
constexpr int BTN_L      = 6;
constexpr int BTN_R      = 7;
constexpr int BTN_ZR     = 9;
constexpr int BTN_PLUS   = 10;
constexpr int BTN_MINUS  = 11;
constexpr int BTN_LEFT   = 12;
constexpr int BTN_UP     = 13;
constexpr int BTN_RIGHT  = 14;
constexpr int BTN_DOWN   = 15;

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

} // namespace

AppUI::AppUI() = default;

AppUI::~AppUI() {
    cancel_task_ = true;
    if (worker_.joinable()) {
        worker_.join();
    }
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
        font_title_ = TTF_OpenFontRW(SDL_RWFromConstMem(font_data.address, font_data.size), 1, 30);
        font_lg_    = TTF_OpenFontRW(SDL_RWFromConstMem(font_data.address, font_data.size), 1, 22);
        font_md_    = TTF_OpenFontRW(SDL_RWFromConstMem(font_data.address, font_data.size), 1, 17);
        font_sm_    = TTF_OpenFontRW(SDL_RWFromConstMem(font_data.address, font_data.size), 1, 14);
    }

    catalog_.load();
    update_filtered();
    return true;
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
            case FilterTab::Installed: match = catalog_.is_installed(g); break;
        }
        if (match) filtered_indices_.push_back(i);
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
}

void AppUI::run() {
    while (running_ && appletMainLoop()) {
        padUpdate(&pad_);
        u64 kDown = padGetButtonsDown(&pad_);

        if (kDown & HidNpadButton_A) handle_button(BTN_A);
        if (kDown & HidNpadButton_B) handle_button(BTN_B);
        if (kDown & HidNpadButton_X) handle_button(BTN_X);
        if (kDown & HidNpadButton_Y) handle_button(BTN_Y);
        if (kDown & HidNpadButton_L) handle_button(BTN_L);
        if (kDown & HidNpadButton_R) handle_button(BTN_R);
        if (kDown & HidNpadButton_ZR) handle_button(BTN_ZR);
        if (kDown & HidNpadButton_Plus) handle_button(BTN_PLUS);
        if (kDown & HidNpadButton_Minus) handle_button(BTN_MINUS);
        if (kDown & (HidNpadButton_AnyLeft)) handle_button(BTN_LEFT);
        if (kDown & (HidNpadButton_AnyRight)) handle_button(BTN_RIGHT);
        if (kDown & (HidNpadButton_AnyUp)) handle_button(BTN_UP);
        if (kDown & (HidNpadButton_AnyDown)) handle_button(BTN_DOWN);

        HidTouchScreenState tstate{};
        if (hidGetTouchScreenStates(&tstate, 1) && tstate.count > 0) {
            last_touch_x_ = static_cast<float>(tstate.touches[0].x) / static_cast<float>(SCREEN_W);
            last_touch_y_ = static_cast<float>(tstate.touches[0].y) / static_cast<float>(SCREEN_H);
            prev_touching_ = true;
        } else if (prev_touching_) {
            prev_touching_ = false;
            handle_touch(last_touch_x_, last_touch_y_);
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

    if (!in_detail_) {
        int count = static_cast<int>(filtered_indices_.size());
        if (btn == BTN_L) {
            int t = (static_cast<int>(tab_) + 4) % 5;
            tab_ = static_cast<FilterTab>(t);
            selected_ = 0;
            update_filtered();
        } else if (btn == BTN_R) {
            int t = (static_cast<int>(tab_) + 1) % 5;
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
        } else if (btn == BTN_A && count > 0) {
            in_detail_ = true;
            detail_btn_ = 0;
            int gidx = filtered_indices_[selected_];
            if (!catalog_.games()[gidx].remote.fetched) {
                start_fetch_release(gidx);
            }
        } else if (btn == BTN_Y && count > 0) {
            start_fetch_release(filtered_indices_[selected_]);
        } else if (btn == BTN_MINUS) {
            start_sync_catalog();
        } else if (btn == BTN_ZR) {
            start_scan_all_roms();
        }

        // Keep selection visible (2 rows x 3 cols = 6 cards)
        int row = selected_ / 3;
        if (row < scroll_row_) scroll_row_ = row;
        if (row >= scroll_row_ + 2) scroll_row_ = row - 1;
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
                } else {
                    start_install_game(gidx);
                }
            } else if (detail_btn_ == 1) {
                if (inst) {
                    start_install_game(gidx);
                } else {
                    start_fetch_release(gidx);
                }
            } else if (detail_btn_ == 2) {
                if (inst) {
                    uninstall_game(gidx);
                } else {
                    start_fetch_release(gidx);
                }
            } else if (detail_btn_ == 3) {
                in_detail_ = false;
            }
        } else if (btn == BTN_Y) {
            start_fetch_release(gidx);
        } else if (btn == BTN_X) {
            start_verify_rom(gidx);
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

    if (!in_detail_) {
        // Tabs in topbar
        if (y >= 16 && y <= 60) {
            for (int t = 0; t < 5; ++t) {
                int tx = 450 + t * 158;
                if (x >= tx && x <= tx + 146) {
                    tab_ = static_cast<FilterTab>(t);
                    selected_ = 0;
                    update_filtered();
                    return;
                }
            }
        }
        // Cards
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
                if (!catalog_.games()[gidx].remote.fetched) {
                    start_fetch_release(gidx);
                }
                return;
            }
        }
    } else {
        // Detail modal buttons
        if (x < 120 || x > 1160 || y < 80 || y > 640) {
            in_detail_ = false;
            return;
        }
        int gidx = filtered_indices_[selected_];
        bool inst = catalog_.is_installed(catalog_.games()[gidx]);
        if (y >= 548 && y <= 604) {
            for (int b = 0; b < 4; ++b) {
                int bx = 160 + b * 240;
                if (x >= bx && x <= bx + 220) {
                    detail_btn_ = b;
                    handle_button(BTN_A);
                    return;
                }
            }
        }
        (void)inst;
    }
}

void AppUI::start_fetch_release(int game_idx) {
    if (worker_.joinable()) worker_.join();
    cancel_task_ = false;

    const auto& g = catalog_.games()[game_idx];
    {
        std::lock_guard<std::mutex> lk(task_mtx_);
        task_ = TaskStatus{true, false, "Checking GitHub Release", g.repo, 0, 0};
    }

    worker_ = std::thread([this, game_idx]() {
        auto& game = catalog_.games()[game_idx];
        logger::log("Fetching release for " + game.repo + " (" + game.release_tag + ")");
        ReleaseInfo rel = net::fetch_github_release(game.repo, game.release_tag, game.asset_match);
        game.remote = rel;
        logger::log(rel.fetched
            ? ("Fetched: " + rel.tag + " -> " + rel.asset_name)
            : ("Fetch failed: " + rel.error));

        std::lock_guard<std::mutex> lk(task_mtx_);
        task_.active = false;
        if (!rel.fetched) {
            toast_msg_ = rel.error;
            toast_until_ = SDL_GetTicks() + 3500;
        } else {
            toast_msg_ = "Latest: " + rel.tag + " (" + rel.asset_name + ")";
            toast_until_ = SDL_GetTicks() + 3000;
        }
    });
}

void AppUI::start_install_game(int game_idx) {
    if (!catalog_.games()[game_idx].installable) {
        toast_msg_ = "Requires PC setup or manual build (see GitHub README)";
        toast_until_ = SDL_GetTicks() + 3500;
        return;
    }
    if (worker_.joinable()) worker_.join();
    cancel_task_ = false;

    const auto& g = catalog_.games()[game_idx];
    {
        std::lock_guard<std::mutex> lk(task_mtx_);
        task_ = TaskStatus{true, false, "Installing " + g.title, "Fetching release info...", 0, 0};
    }

    worker_ = std::thread([this, game_idx]() {
        auto& game = catalog_.games()[game_idx];
        if (!game.remote.fetched) {
            game.remote = net::fetch_github_release(game.repo, game.release_tag, game.asset_match);
        }
        if (!game.remote.fetched) {
            std::lock_guard<std::mutex> lk(task_mtx_);
            task_.active = false;
            toast_msg_ = "Install failed: " + game.remote.error;
            toast_until_ = SDL_GetTicks() + 4000;
            return;
        }

        std::string tmp_path = "sdmc:/switch/RecompNX/tmp_" + game.id +
                               (ends_with_ci(game.remote.asset_name, ".zip") ? ".zip" : ".nro");

        {
            std::lock_guard<std::mutex> lk(task_mtx_);
            task_.detail = "Downloading " + game.remote.asset_name;
            task_.total = game.remote.size_bytes;
        }

        std::string err;
        logger::log("Downloading: " + game.remote.download_url + " -> " + tmp_path);
        bool ok = net::download_file(game.remote.download_url, tmp_path,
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

        std::error_code ec;
        fs::create_directories(game.install_dir, ec);
        std::string final_nro;

        if (ends_with_ci(tmp_path, ".zip")) {
            std::string extract_target = archive::zip_has_switch_root(tmp_path) ? "sdmc:/" : game.install_dir;
            {
                std::lock_guard<std::mutex> lk(task_mtx_);
                task_.detail = "Extracting archive...";
                task_.current = 0;
                task_.total = 1;
            }
            ok = archive::extract_zip(tmp_path, extract_target,
                [this](int cur, int tot, const std::string& fname) {
                    std::lock_guard<std::mutex> lk(task_mtx_);
                    task_.detail = "Extracting: " + fname;
                    task_.current = static_cast<std::uint64_t>(cur);
                    task_.total = static_cast<std::uint64_t>(std::max(1, tot));
                }, err);
            fs::remove(tmp_path, ec);

            if (!ok) {
                logger::log("Extract failed: " + err);
                std::lock_guard<std::mutex> lk(task_mtx_);
                task_.active = false;
                toast_msg_ = err;
                toast_until_ = SDL_GetTicks() + 4000;
                return;
            }
            final_nro = archive::find_nro_in_dir(game.install_dir, game.nro_name);
        } else {
            final_nro = game.install_dir + "/" + game.nro_name;
            fs::rename(tmp_path, final_nro, ec);
            if (ec) {
                fs::copy_file(tmp_path, final_nro, fs::copy_options::overwrite_existing, ec);
                fs::remove(tmp_path, ec);
            }
        }

        if (final_nro.empty() || !fs::exists(final_nro, ec)) {
            std::lock_guard<std::mutex> lk(task_mtx_);
            task_.active = false;
            toast_msg_ = "Installed, but .nro not found in " + game.install_dir;
            toast_until_ = SDL_GetTicks() + 4000;
            return;
        }

        catalog_.mark_installed(game.id, game.remote.tag, final_nro);
        logger::log("Installed " + game.id + " (" + game.remote.tag + ") -> " + final_nro);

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
                toast_msg_ = "Installed " + game.title + " | " + rres.message;
            } else {
                toast_msg_ = "Installed " + game.title + " (" + game.remote.tag + ")";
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
            toast_msg_ = "No installed ports yet. Install a port first, then scan ROMs.";
        } else {
            toast_msg_ = "Scanned " + std::to_string(installed_count) + " installed port(s): " +
                         std::to_string(ready_count) + " ready!";
        }
        toast_until_ = SDL_GetTicks() + 4500;
    });
}

void AppUI::start_sync_catalog() {
    if (worker_.joinable()) worker_.join();
    cancel_task_ = false;

    {
        std::lock_guard<std::mutex> lk(task_mtx_);
        task_ = TaskStatus{true, false, "Syncing Catalog", "Fetching latest Switch ports...", 0, 1};
    }

    worker_ = std::thread([this]() {
        SyncResult res = catalog_.sync_remote();
        std::lock_guard<std::mutex> lk(task_mtx_);
        task_.active = false;
        if (res.ok) {
            update_filtered();
        }
        toast_msg_ = res.message;
        toast_until_ = SDL_GetTicks() + 4500;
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
    int pw = tw + 18;
    int ph = th + 8;
    draw_rect_filled(x, y, pw, ph, bg);
    draw_text(label, x + 9, y + 4, font, fg);
}

void AppUI::draw() {
    draw_rect_filled(0, 0, SCREEN_W, SCREEN_H, COL_BG);

    // Top bar
    draw_rect_filled(0, 0, SCREEN_W, 76, COL_TOPBAR);
    draw_rect_filled(0, 75, SCREEN_W, 2, COL_TEAL_DIM);
    draw_text("RecompNX", 36, 18, font_title_, COL_TEAL);
    draw_text("Switch Recomps & Decomps", 218, 30, font_sm_, COL_MUTED);

    const char* tab_names[] = {"All", "Recomps", "Decomps", "Wrappers", "Installed"};
    for (int t = 0; t < 5; ++t) {
        int tx = 450 + t * 158;
        bool active = (static_cast<int>(tab_) == t);
        draw_rect_filled(tx, 18, 146, 40, active ? COL_TEAL_DIM : COL_SLATE_BG);
        if (active) draw_rect_outline(tx, 18, 146, 40, COL_TEAL, 2);
        draw_text(tab_names[t], tx + 18, 27, font_md_, active ? COL_TEXT : COL_MUTED);
    }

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

            // Top badges
            draw_pill(g.system, cx + 18, cy + 18, font_sm_, COL_SLATE_BG, COL_TEXT);
            const char* kind_lbl = (g.kind == "recomp") ? "RECOMP" : (g.kind == "wrapper" ? "WRAPPER" : "DECOMP");
            draw_pill(kind_lbl, cx + 96, cy + 18, font_sm_,
                      g.kind == "recomp" ? COL_TEAL_DIM : COL_SLATE_BG,
                      g.kind == "recomp" ? COL_TEAL : COL_MUTED);

            // Title & Project
            draw_text(g.title, cx + 18, cy + 62, font_lg_, COL_TEXT, 348);
            draw_text(g.project, cx + 18, cy + 94, font_sm_, COL_TEAL);
            draw_text(g.description, cx + 18, cy + 122, font_sm_, COL_MUTED, 348);

            // Bottom status
            bool inst = catalog_.is_installed(g);
            bool ready = catalog_.is_rom_ready(g);
            if (inst && ready) {
                draw_pill("READY TO PLAY", cx + 18, cy + 208, font_sm_, COL_GREEN_BG, COL_GREEN);
            } else if (inst && !ready) {
                draw_pill("NEEDS ASSETS", cx + 18, cy + 208, font_sm_, COL_AMBER_BG, COL_AMBER);
            } else if (!g.installable) {
                draw_pill("PC SETUP / BUILD", cx + 18, cy + 208, font_sm_, COL_AMBER_BG, COL_AMBER);
            } else {
                draw_pill("NOT INSTALLED", cx + 18, cy + 208, font_sm_, COL_SLATE_BG, COL_MUTED);
            }

            std::string ver = catalog_.get_installed_version(g);
            if (!ver.empty()) {
                draw_text(ver, cx + 220, cy + 213, font_sm_, COL_MUTED);
            }
        }
    }

    // Detail Modal
    if (in_detail_ && !filtered_indices_.empty()) {
        draw_rect_filled(0, 0, SCREEN_W, SCREEN_H, SDL_Color{0, 0, 0, 175});
        draw_rect_filled(120, 80, 1040, 560, COL_MODAL);
        draw_rect_outline(120, 80, 1040, 560, COL_TEAL, 2);

        const auto& g = catalog_.games()[filtered_indices_[selected_]];
        bool inst = catalog_.is_installed(g);
        bool ready = catalog_.is_rom_ready(g);

        draw_text(g.title, 160, 112, font_title_, COL_TEXT);
        draw_text(g.project + "  •  " + g.repo, 160, 152, font_md_, COL_TEAL);
        draw_text(g.description, 160, 194, font_md_, COL_MUTED, 960);

        // Info box
        draw_rect_filled(160, 268, 960, 148, COL_CARD);
        draw_rect_outline(160, 268, 960, 148, COL_BORDER, 1);

        std::string inst_str = inst ? ("Installed (" + catalog_.get_installed_version(g) + ")") : "Not installed";
        draw_text("Status: " + inst_str, 184, 286, font_md_, COL_TEXT);

        std::string remote_str = g.remote.fetched
            ? (g.remote.tag + "  —  " + g.remote.asset_name + " (" + format_bytes(g.remote.size_bytes) + ")")
            : (g.remote.error.empty() ? "Not checked yet (press Y)" : g.remote.error);
        draw_text("GitHub Release: " + remote_str, 184, 320, font_md_, g.remote.fetched ? COL_TEAL : COL_MUTED);
        draw_text("Install Path: " + g.install_dir, 184, 354, font_sm_, COL_MUTED);

        // Asset readiness box
        draw_rect_filled(160, 434, 960, 86, ready ? COL_GREEN_BG : COL_AMBER_BG);
        draw_rect_outline(160, 434, 960, 86, ready ? COL_GREEN : COL_AMBER, 1);
        draw_text(ready ? "Game Assets Found (Ready to Play)" : "Game Assets Missing (Bring Your Own Copy)",
                  184, 448, font_md_, ready ? COL_GREEN : COL_AMBER);
        draw_text(g.required_hint, 184, 480, font_sm_, COL_TEXT, 910);

        // Action buttons
        const char* labels[4] = {
            inst ? "Play" : "Install",
            inst ? "Update" : "Check GitHub",
            inst ? "Uninstall" : "Refresh",
            "Back"
        };
        for (int b = 0; b < 4; ++b) {
            int bx = 160 + b * 240;
            bool bsel = (detail_btn_ == b);
            SDL_Color bg = bsel ? (b == 0 ? COL_TEAL_DIM : (b == 2 && inst ? COL_RED_BG : COL_CARD_SEL)) : COL_SLATE_BG;
            SDL_Color br = bsel ? (b == 2 && inst ? COL_RED : COL_TEAL) : COL_BORDER;
            draw_rect_filled(bx, 548, 220, 54, bg);
            draw_rect_outline(bx, 548, 220, 54, br, bsel ? 2 : 1);
            draw_text(labels[b], bx + 26, 563, font_md_, COL_TEXT);
        }
    }

    // Active Task Progress Overlay
    TaskStatus ts;
    {
        std::lock_guard<std::mutex> lk(task_mtx_);
        ts = task_;
    }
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
        draw_rect_filled(44, 622, 1192, 42, COL_TOPBAR);
        draw_rect_outline(44, 622, 1192, 42, COL_TEAL_DIM, 1);
        draw_text(toast_msg_, 62, 632, font_sm_, COL_TEXT);
    }

    // Footer
    draw_rect_filled(0, 676, SCREEN_W, 44, COL_TOPBAR);
    draw_text(in_detail_
        ? "A: Action   B: Back   X: Scan/Verify ROM   Y: Check Release   +: Exit"
        : "A: Select   L/R: Tab   Y: Check   ZR: Scan All ROMs   -: Sync   +: Exit",
        44, 688, font_sm_, COL_MUTED);
    if (!filtered_indices_.empty()) {
        char page_buf[64];
        std::snprintf(page_buf, sizeof(page_buf), "%d / %d", selected_ + 1, static_cast<int>(filtered_indices_.size()));
        draw_text(page_buf, 1150, 688, font_sm_, COL_TEAL);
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
