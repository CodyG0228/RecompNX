#pragma once

#include "catalog.hpp"
#include <SDL.h>
#include <SDL_ttf.h>
#include <switch.h>
#include <atomic>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

enum class FilterTab {
    All = 0,
    Recomps,
    Decomps,
    Wrappers,
    Installed
};

struct TaskStatus {
    bool active = false;
    bool is_error = false;
    std::string title;
    std::string detail;
    std::uint64_t current = 0;
    std::uint64_t total = 0;
};

class AppUI {
public:
    AppUI();
    ~AppUI();

    bool init();
    void run();
    std::string pending_launch_nro() const { return launch_nro_path_; }

private:
    void handle_button(int btn);
    void handle_touch(float nx, float ny);
    void update_filtered();
    void draw();
    void draw_text(const std::string& text, int x, int y, TTF_Font* font, SDL_Color color, int max_w = 0);
    void draw_rect_filled(int x, int y, int w, int h, SDL_Color color);
    void draw_rect_outline(int x, int y, int w, int h, SDL_Color color, int thickness = 2);
    void draw_pill(const std::string& label, int x, int y, TTF_Font* font, SDL_Color bg, SDL_Color fg);

    void start_fetch_release(int game_idx);
    void start_install_game(int game_idx);
    void start_verify_rom(int game_idx);
    void start_scan_all_roms();
    void start_sync_catalog();
    void uninstall_game(int game_idx);
    void launch_game(int game_idx);

    NWindow* nwin_ = nullptr;
    Framebuffer fb_{};
    bool fb_created_ = false;
    SDL_Surface* canvas_ = nullptr;
    SDL_Renderer* renderer_ = nullptr;
    PadState pad_{};
    bool prev_touching_ = false;
    float last_touch_x_ = 0.0f;
    float last_touch_y_ = 0.0f;

    TTF_Font* font_title_ = nullptr;
    TTF_Font* font_lg_ = nullptr;
    TTF_Font* font_md_ = nullptr;
    TTF_Font* font_sm_ = nullptr;

    Catalog catalog_;
    FilterTab tab_ = FilterTab::All;
    std::vector<int> filtered_indices_;
    int selected_ = 0;
    int scroll_row_ = 0;
    bool in_detail_ = false;
    int detail_btn_ = 0; // 0=Primary (Play/Install), 1=Update/Check, 2=Uninstall, 3=Back
    bool running_ = true;
    std::string launch_nro_path_;
    std::string toast_msg_;
    Uint32 toast_until_ = 0;

    std::mutex task_mtx_;
    TaskStatus task_;
    std::atomic<bool> cancel_task_{false};
    std::thread worker_;
};
