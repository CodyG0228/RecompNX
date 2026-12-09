#include "rommgr.hpp"
#include "logger.hpp"

#include <mbedtls/md5.h>
#include <algorithm>
#include <cctype>
#include <cstdio>
#include <filesystem>
#include <vector>

namespace fs = std::filesystem;

namespace {

constexpr const char* DROPBOX_DIR = "sdmc:/switch/RecompNX/roms";

std::string detect_n64_endian(const unsigned char hdr[4]) {
    if (hdr[0] == 0x80 && hdr[1] == 0x37 && hdr[2] == 0x12 && hdr[3] == 0x40) return "z64";
    if (hdr[0] == 0x37 && hdr[1] == 0x80 && hdr[2] == 0x40 && hdr[3] == 0x12) return "v64";
    if (hdr[0] == 0x40 && hdr[1] == 0x12 && hdr[2] == 0x37 && hdr[3] == 0x80) return "n64";
    return "unknown";
}

void swap_buffer_to_z64(std::vector<unsigned char>& buf, size_t n, const std::string& endian) {
    if (endian == "v64") {
        for (size_t i = 0; i + 1 < n; i += 2) {
            std::swap(buf[i], buf[i + 1]);
        }
    } else if (endian == "n64") {
        for (size_t i = 0; i + 3 < n; i += 4) {
            std::swap(buf[i], buf[i + 3]);
            std::swap(buf[i + 1], buf[i + 2]);
        }
    }
}

std::string to_hex(const unsigned char digest[16]) {
    static const char hex[] = "0123456789abcdef";
    std::string out(32, '0');
    for (int i = 0; i < 16; ++i) {
        out[i * 2] = hex[(digest[i] >> 4) & 0xF];
        out[i * 2 + 1] = hex[digest[i] & 0xF];
    }
    return out;
}

bool equals_ci(const std::string& a, const std::string& b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i) {
        if (std::tolower(static_cast<unsigned char>(a[i])) !=
            std::tolower(static_cast<unsigned char>(b[i]))) {
            return false;
        }
    }
    return true;
}

bool md5_matches(const std::string& actual, const std::string& expected_list) {
    if (expected_list.empty()) return true;
    size_t start = 0;
    while (start <= expected_list.size()) {
        size_t comma = expected_list.find(',', start);
        std::string token = (comma == std::string::npos)
            ? expected_list.substr(start)
            : expected_list.substr(start, comma - start);
        if (!token.empty() && equals_ci(actual, token)) {
            return true;
        }
        if (comma == std::string::npos) break;
        start = comma + 1;
    }
    return false;
}

bool is_n64_ext(const fs::path& p) {
    std::string ext = p.extension().string();
    return equals_ci(ext, ".z64") || equals_ci(ext, ".v64") || equals_ci(ext, ".n64");
}

bool is_gc_disc_ext(const fs::path& p) {
    std::string ext = p.extension().string();
    return equals_ci(ext, ".iso") || equals_ci(ext, ".gcm") ||
           equals_ci(ext, ".ciso") || equals_ci(ext, ".rvz");
}

bool is_generic_disc_ext(const fs::path& p) {
    std::string ext = p.extension().string();
    return equals_ci(ext, ".iso") || equals_ci(ext, ".xiso") ||
           equals_ci(ext, ".bin") || equals_ci(ext, ".cue") ||
           equals_ci(ext, ".chd") || equals_ci(ext, ".cso") ||
           equals_ci(ext, ".wbfs") || equals_ci(ext, ".rvz") ||
           equals_ci(ext, ".apk") || equals_ci(ext, ".obb");
}

std::string norm_alnum(const std::string& s) {
    std::string out;
    for (unsigned char c : s) {
        if (std::isalnum(c)) out.push_back(static_cast<char>(std::tolower(c)));
    }
    return out;
}

std::vector<std::string> title_words(const std::string& s) {
    std::vector<std::string> words;
    std::string cur;
    for (unsigned char c : s) {
        if (std::isalnum(c)) {
            cur.push_back(static_cast<char>(std::tolower(c)));
        } else if (!cur.empty()) {
            if (cur.size() >= 3 && cur != "the" && cur != "and" && cur != "for" && cur != "edition" && cur != "switch") {
                words.push_back(cur);
            }
            cur.clear();
        }
    }
    if (cur.size() >= 3 && cur != "the" && cur != "and" && cur != "for" && cur != "edition" && cur != "switch") {
        words.push_back(cur);
    }
    return words;
}

bool name_matches_game(const std::string& candidate_name, const GameEntry& game) {
    std::string cand = norm_alnum(candidate_name);
    if (cand.empty()) return false;

    std::string id_n = norm_alnum(game.id);
    std::string dir_n = norm_alnum(fs::path(game.install_dir).filename().string());
    std::string proj_n = norm_alnum(game.project);
    std::string title_n = norm_alnum(game.title);

    if (!id_n.empty() && cand == id_n) return true;
    if (!dir_n.empty() && cand == dir_n) return true;
    if (!proj_n.empty() && cand == proj_n) return true;
    if (!title_n.empty() && (cand == title_n || (title_n.size() >= 6 && cand.find(title_n) != std::string::npos))) return true;

    auto words = title_words(game.title);
    if (!words.empty()) {
        int hits = 0;
        for (const auto& w : words) {
            if (cand.find(w) != std::string::npos) hits++;
        }
        if (hits == static_cast<int>(words.size())) return true;
    }
    return false;
}

bool copy_as_z64(const std::string& src,
                 const std::string& dst,
                 const std::string& endian,
                 const rommgr::RomProgressCb& cb,
                 std::string& err_out);

bool copy_directory_contents(const fs::path& src_dir,
                             const fs::path& dst_dir,
                             const rommgr::RomProgressCb& cb,
                             std::uint64_t& files_copied,
                             std::string& err_out) {
    std::error_code ec;
    fs::create_directories(dst_dir, ec);
    for (auto it = fs::recursive_directory_iterator(src_dir, ec);
         it != fs::recursive_directory_iterator(); it.increment(ec)) {
        if (ec) continue;
        fs::path rel = fs::relative(it->path(), src_dir, ec);
        if (ec) continue;
        fs::path out_p = dst_dir / rel;
        if (it->is_directory(ec)) {
            fs::create_directories(out_p, ec);
        } else if (it->is_regular_file(ec)) {
            if (cb) cb(0, 1, "Copying " + rel.filename().string() + "...");
            if (!copy_as_z64(it->path().string(), out_p.string(), "raw", cb, err_out)) {
                return false;
            }
            files_copied++;
        }
    }
    return true;
}

std::string read_gc_disc_id(const std::string& path) {
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return "";
    unsigned char head[0x60]{};
    size_t n = std::fread(head, 1, sizeof(head), f);
    if (n < 0x20) {
        std::fclose(f);
        return "";
    }

    auto valid_id6 = [](const unsigned char* p) {
        for (int i = 0; i < 6; ++i) {
            if (!std::isalnum(p[i])) return false;
        }
        return true;
    };

    // RVZ / WIA: magic "RVZ\x01" at 0x00, uncompressed disc header at 0x58
    if (head[0] == 'R' && head[1] == 'V' && head[2] == 'Z' && n >= 0x5E && valid_id6(head + 0x58)) {
        std::fclose(f);
        return std::string(reinterpret_cast<const char*>(head + 0x58), 6);
    }

    // CISO: magic "CISO" at 0x00, disc header at 0x8000
    if (head[0] == 'C' && head[1] == 'I' && head[2] == 'S' && head[3] == 'O') {
        if (std::fseek(f, 0x8000, SEEK_SET) == 0) {
            unsigned char chdr[0x20]{};
            if (std::fread(chdr, 1, sizeof(chdr), f) == sizeof(chdr) &&
                chdr[0x1C] == 0xC2 && chdr[0x1D] == 0x33 && chdr[0x1E] == 0x9F && chdr[0x1F] == 0x3D &&
                valid_id6(chdr)) {
                std::fclose(f);
                return std::string(reinterpret_cast<const char*>(chdr), 6);
            }
        }
        std::fclose(f);
        return "";
    }

    std::fclose(f);
    // Raw ISO / GCM: GameCube magic 0xC2339F3D at 0x1C, 6-char ID at 0x00
    if (head[0x1C] == 0xC2 && head[0x1D] == 0x33 && head[0x1E] == 0x9F && head[0x1F] == 0x3D &&
        valid_id6(head)) {
        return std::string(reinterpret_cast<const char*>(head), 6);
    }
    return "";
}

bool copy_as_z64(const std::string& src,
                 const std::string& dst,
                 const std::string& endian,
                 const rommgr::RomProgressCb& cb,
                 std::string& err_out) {
    std::error_code ec;
    fs::create_directories(fs::path(dst).parent_path(), ec);
    std::uint64_t total = fs::file_size(src, ec);

    FILE* in = std::fopen(src.c_str(), "rb");
    if (!in) {
        err_out = "Cannot open source ROM: " + src;
        return false;
    }

    std::string tmp_dst = dst + ".tmp";
    FILE* out = std::fopen(tmp_dst.c_str(), "wb");
    if (!out) {
        std::fclose(in);
        err_out = "Cannot write target ROM: " + dst;
        return false;
    }

    std::vector<unsigned char> buf(65536);
    std::uint64_t done = 0;
    size_t n = 0;
    while ((n = std::fread(buf.data(), 1, buf.size(), in)) > 0) {
        if (endian == "v64" || endian == "n64") {
            swap_buffer_to_z64(buf, n, endian);
        }
        if (std::fwrite(buf.data(), 1, n, out) != n) {
            std::fclose(in);
            std::fclose(out);
            fs::remove(tmp_dst, ec);
            err_out = "Disk write error";
            return false;
        }
        done += n;
        if (cb) cb(done, total, "Copying & normalizing ROM...");
    }

    std::fclose(in);
    std::fclose(out);

    fs::remove(dst, ec);
    fs::rename(tmp_dst, dst, ec);
    if (ec) {
        err_out = "Failed moving ROM into place";
        return false;
    }
    return true;
}

} // namespace

namespace rommgr {

bool compute_md5(const std::string& path,
                 bool n64_normalize,
                 std::string& out_md5,
                 std::string& out_endian,
                 std::string& out_err) {
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) {
        out_err = "Cannot open " + path;
        return false;
    }

    unsigned char hdr[4]{};
    size_t hread = std::fread(hdr, 1, 4, f);
    std::rewind(f);

    out_endian = (n64_normalize && hread == 4) ? detect_n64_endian(hdr) : "raw";

    mbedtls_md5_context ctx;
    mbedtls_md5_init(&ctx);
    mbedtls_md5_starts_ret(&ctx);

    std::vector<unsigned char> buf(65536);
    size_t n = 0;
    while ((n = std::fread(buf.data(), 1, buf.size(), f)) > 0) {
        if (n64_normalize && (out_endian == "v64" || out_endian == "n64")) {
            swap_buffer_to_z64(buf, n, out_endian);
        }
        mbedtls_md5_update_ret(&ctx, buf.data(), n);
    }

    unsigned char digest[16]{};
    mbedtls_md5_finish_ret(&ctx, digest);
    mbedtls_md5_free(&ctx);
    std::fclose(f);

    out_md5 = to_hex(digest);
    return true;
}

RomCheckResult provision_or_verify_rom(const GameEntry& game,
                                       const std::string& target_required_file,
                                       const RomProgressCb& cb) {
    RomCheckResult res;
    std::error_code ec;
    fs::create_directories(DROPBOX_DIR, ec);

    const std::string& req_file = target_required_file.empty() ? game.required_file : target_required_file;
    bool is_n64 = (game.rom_format == "n64");
    bool is_gc = (game.rom_format == "gc_disc");

    // Universal fallback for ports without a specific required_file / hash:
    // check sdmc:/switch/RecompNX/roms/ for a matching subfolder or disc/asset file.
    if (req_file.empty() && !is_n64 && !is_gc) {
        fs::path target_dir = game.install_dir;
        if (fs::exists(DROPBOX_DIR, ec)) {
            for (auto it = fs::directory_iterator(DROPBOX_DIR, ec);
                 it != fs::directory_iterator(); it.increment(ec)) {
                if (ec) continue;
                fs::path p = it->path();
                if (!name_matches_game(p.stem().string(), game) &&
                    !name_matches_game(p.filename().string(), game)) {
                    continue;
                }
                if (it->is_directory(ec)) {
                    std::uint64_t count = 0;
                    std::string cerr;
                    if (!copy_directory_contents(p, target_dir, cb, count, cerr)) {
                        res.message = cerr;
                        return res;
                    }
                    res.ok = true;
                    res.message = "Copied " + std::to_string(count) + " file(s) from " + p.filename().string() + "!";
                    logger::log("Auto-provisioned folder for " + game.id + ": " + p.string() + " -> " + target_dir.string());
                    return res;
                } else if (it->is_regular_file(ec) && is_generic_disc_ext(p)) {
                    std::string dst_file = (target_dir / p.filename()).string();
                    std::string cerr;
                    if (!copy_as_z64(p.string(), dst_file, "raw", cb, cerr)) {
                        res.message = cerr;
                        return res;
                    }
                    res.ok = true;
                    res.message = "Auto-installed " + p.filename().string() + "!";
                    logger::log("Auto-provisioned asset for " + game.id + ": " + p.string() + " -> " + dst_file);
                    return res;
                }
            }
        }
        res.ok = false;
        res.message = "Place game folder or disc in sdmc:/switch/RecompNX/roms/" + game.id + "/";
        return res;
    }

    if (is_gc) {
        fs::path target_dir = fs::path(req_file).parent_path();
        if (!target_dir.empty() && fs::exists(target_dir, ec)) {
            for (auto it = fs::directory_iterator(target_dir, ec); it != fs::directory_iterator(); it.increment(ec)) {
                if (ec || !it->is_regular_file(ec)) continue;
                if (!is_gc_disc_ext(it->path())) continue;
                std::string gid = read_gc_disc_id(it->path().string());
                if (!gid.empty() && md5_matches(gid, game.required_md5)) {
                    res.ok = true;
                    res.actual_md5 = gid;
                    res.message = "Disc verified! (" + gid + " - " + it->path().filename().string() + ")";
                    return res;
                }
            }
        }

        std::vector<std::string> gc_scan = { DROPBOX_DIR, game.install_dir };
        std::string last_gid, last_name;
        for (const auto& dir : gc_scan) {
            if (dir.empty() || !fs::exists(dir, ec)) continue;
            for (auto it = fs::recursive_directory_iterator(dir, ec);
                 it != fs::recursive_directory_iterator(); it.increment(ec)) {
                if (ec || !it->is_regular_file(ec)) continue;
                fs::path p = it->path();
                if (!is_gc_disc_ext(p)) continue;

                std::string gid = read_gc_disc_id(p.string());
                logger::log("Scanned GC disc " + p.string() + " id=" + (gid.empty() ? "unknown" : gid));
                if (!gid.empty()) {
                    last_gid = gid;
                    last_name = p.filename().string();
                }
                if (!gid.empty() && md5_matches(gid, game.required_md5)) {
                    std::string dst_file = (target_dir / (gid + p.extension().string())).string();
                    std::string cerr;
                    if (!copy_as_z64(p.string(), dst_file, "raw", cb, cerr)) {
                        res.message = cerr;
                        return res;
                    }
                    res.ok = true;
                    res.actual_md5 = gid;
                    res.message = "Auto-installed " + p.filename().string() + " (" + gid + ")!";
                    logger::log("Auto-provisioned GC disc for " + game.id + ": " + p.string() + " -> " + dst_file);
                    return res;
                }
            }
        }

        res.ok = false;
        if (!last_gid.empty() && !game.required_md5.empty()) {
            res.message = "Wrong disc: " + last_name + " is " + last_gid + " (need " + game.required_md5 + ")";
        } else {
            res.message = "No matching GameCube disc (.iso/.rvz) found in RecompNX/roms/";
        }
        return res;
    }

    // 1. Check if req_file already exists
    if (fs::exists(req_file, ec)) {
        if (cb) cb(0, 1, "Verifying existing file MD5...");
        std::string md5, endian, err;
        if (!compute_md5(req_file, is_n64, md5, endian, err)) {
            res.message = err;
            return res;
        }
        res.actual_md5 = md5;

        if (is_n64 && (endian == "v64" || endian == "n64")) {
            if (md5_matches(md5, game.required_md5)) {
                std::string cerr;
                if (copy_as_z64(req_file, req_file, endian, cb, cerr)) {
                    res.ok = true;
                    res.converted = true;
                    res.message = "Converted " + endian + " -> .z64 & verified! (MD5 OK)";
                    logger::log("ROM converted in-place (" + endian + "->z64): " + req_file);
                    return res;
                }
            }
        }

        if (!md5_matches(md5, game.required_md5)) {
            res.ok = false;
            res.message = "Wrong ROM version! MD5 " + md5.substr(0, 8) + "... (expected " +
                          game.required_md5.substr(0, 8) + "...)";
            logger::log("ROM MD5 mismatch for " + game.id + ": got " + md5 + ", expected " + game.required_md5);
            return res;
        }

        res.ok = true;
        res.message = game.required_md5.empty()
            ? "Asset file found at target path."
            : "ROM verified! (MD5 " + md5.substr(0, 8) + "... OK)";
        return res;
    }

    // 2. Scan dropbox (sdmc:/switch/RecompNX/roms/) and game.install_dir for matching ROMs
    std::vector<std::string> scan_dirs = { DROPBOX_DIR, game.install_dir };
    fs::path expected_name = fs::path(req_file).filename();
    std::string last_seen_name;
    std::string last_seen_md5;

    for (const auto& dir : scan_dirs) {
        if (dir.empty() || !fs::exists(dir, ec)) continue;
        for (auto it = fs::recursive_directory_iterator(dir, ec);
             it != fs::recursive_directory_iterator(); it.increment(ec)) {
            if (ec || !it->is_regular_file(ec)) continue;
            fs::path p = it->path();

            bool candidate = is_n64 ? is_n64_ext(p) : equals_ci(p.filename().string(), expected_name.string());
            if (!candidate) continue;

            if (cb) cb(0, 1, "Checking " + p.filename().string() + "...");
            std::string md5, endian, err;
            if (!compute_md5(p.string(), is_n64, md5, endian, err)) continue;

            logger::log("Scanned " + p.string() + " (" + endian + ") md5=" + md5);
            last_seen_name = p.filename().string();
            last_seen_md5 = md5;

            bool match = false;
            if (!game.required_md5.empty()) {
                match = md5_matches(md5, game.required_md5);
            } else {
                match = equals_ci(p.filename().string(), expected_name.string());
            }

            if (match) {
                std::string cerr;
                if (!copy_as_z64(p.string(), req_file, endian, cb, cerr)) {
                    res.message = cerr;
                    return res;
                }
                res.ok = true;
                res.converted = (endian == "v64" || endian == "n64");
                res.actual_md5 = md5;
                res.message = "Auto-installed " + p.filename().string() +
                              (res.converted ? (" (" + endian + "->z64)") : "") + "!";
                logger::log("Auto-provisioned ROM for " + game.id + " from " + p.string() + " -> " + req_file);
                return res;
            }
        }
    }

    res.ok = false;
    if (!last_seen_name.empty() && !game.required_md5.empty()) {
        res.message = "No match. Saw " + last_seen_name + " (" + last_seen_md5.substr(0, 8) +
                      "...) != " + game.required_md5.substr(0, 8) + "...";
    } else {
        res.message = "No matching ROM found. Drop it in sdmc:/switch/RecompNX/roms/";
    }
    return res;
}

} // namespace rommgr
