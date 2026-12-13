#pragma once

#include <mutex>
#include <string>
#include <vector>
#include <unordered_map>
#include <cstdint>

struct ReleaseAsset {
    std::string name;
    std::string download_url;
    std::uint64_t size_bytes = 0;
};

struct ReleaseInfo {
    bool fetched = false;
    std::string tag;
    std::vector<ReleaseAsset> assets;
    std::string error;

    std::string primary_name() const {
        return assets.empty() ? "" : assets[0].name;
    }

    std::uint64_t total_size() const {
        std::uint64_t sum = 0;
        for (const auto& a : assets) sum += a.size_bytes;
        return sum;
    }
};

struct InstalledInfo {
    std::string version;
    std::string nro_path;
};

struct GameEntry {
    std::string id;
    std::string title;
    std::string project;
    std::string system;
    std::string kind; // "recomp" or "decomp"
    std::string repo;
    std::string release_tag; // "latest" or "tags/8.0.6"
    std::string asset_match;
    std::string install_dir;
    std::string nro_name;
    std::string required_file;
    std::string required_md5;
    std::string rom_format; // "n64" or "file"
    std::string required_hint;
    std::string description;
    std::string poster_url;
    bool oc_recommended = false;
    std::string oc_status = "unknown"; // "no_oc", "oc", "unknown"
    std::string status = "released";   // "released" or "wip"
    bool installable = true;

    ReleaseInfo remote;
};

struct SyncResult {
    bool ok = false;
    int added = 0;
    int total = 0;
    std::string message;
};

class Catalog {
public:
    bool load();
    void load_installed_state();
    void save_installed_state() const;
    int scan_sd_ports();
    int installed_count() const;
    std::string load_offline_pref() const;
    void save_offline_pref(const std::string& pref) const;
    SyncResult sync_remote();

    std::vector<GameEntry>& games() { return games_; }
    const std::vector<GameEntry>& games() const { return games_; }

    bool is_installed(const GameEntry& g) const;
    bool has_verifiable_assets(const GameEntry& g) const;
    bool is_rom_ready(const GameEntry& g) const;
    std::string get_nro_path(const GameEntry& g) const;
    std::string get_required_file_path(const GameEntry& g) const;
    std::string get_installed_version(const GameEntry& g) const;

    void mark_installed(const std::string& id, const std::string& version, const std::string& nro_path);
    void mark_uninstalled(const std::string& id);

    static bool is_valid_nro(const std::string& path);

private:
    std::vector<GameEntry> games_;
    mutable std::mutex inst_mtx_;
    std::unordered_map<std::string, InstalledInfo> installed_;
};
