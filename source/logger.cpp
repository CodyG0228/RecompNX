#include "logger.hpp"

#include <cstdio>
#include <ctime>
#include <filesystem>
#include <mutex>

namespace fs = std::filesystem;

namespace {
std::mutex g_log_mtx;
constexpr const char* LOG_PATH = "sdmc:/switch/RecompNX/recompnx.log";
constexpr const char* PREV_LOG_PATH = "sdmc:/switch/RecompNX/recompnx.prev.log";
}

namespace logger {

void init() {
    std::error_code ec;
    fs::create_directories("sdmc:/switch/RecompNX", ec);
    std::lock_guard<std::mutex> lk(g_log_mtx);
    if (fs::exists(LOG_PATH, ec)) {
        fs::remove(PREV_LOG_PATH, ec);
        fs::rename(LOG_PATH, PREV_LOG_PATH, ec);
    }
    FILE* f = std::fopen(LOG_PATH, "w");
    if (f) {
        std::fprintf(f, "=== RecompNX Log Started ===\n");
        std::fclose(f);
    }
}

void log(const std::string& msg) {
    std::lock_guard<std::mutex> lk(g_log_mtx);
    FILE* f = std::fopen(LOG_PATH, "a");
    if (!f) return;
    std::time_t now = std::time(nullptr);
    struct tm tm_now{};
    localtime_r(&now, &tm_now);
    std::fprintf(f, "[%02d:%02d:%02d] %s\n", tm_now.tm_hour, tm_now.tm_min, tm_now.tm_sec, msg.c_str());
    std::fclose(f);
}

} // namespace logger
