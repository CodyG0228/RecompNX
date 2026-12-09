#pragma once

#include <string>
#include <vector>
#include <unordered_map>
#include <cstdint>

struct ReleaseInfo {
    bool fetched = false;
    std::string tag;
    std::string asset_name;
    std::string download_url;
    std::uint64_t size_bytes = 0;
    std::string error;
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
    SyncResult sync_remote();

    std::vector<GameEntry>& games() { return games_; }
    const std::vector<GameEntry>& games() const { return games_; }

    bool is_installed(const GameEntry& g) const;
    bool is_rom_ready(const GameEntry& g) const;
    std::string get_nro_path(const GameEntry& g) const;
    std::string get_required_file_path(const GameEntry& g) const;
    std::string get_installed_version(const GameEntry& g) const;

    void mark_installed(const std::string& id, const std::string& version, const std::string& nro_path);
    void mark_uninstalled(const std::string& id);

private:
    std::vector<GameEntry> games_;
    std::unordered_map<std::string, InstalledInfo> installed_;
};
