#include "archive.hpp"
#include "logger.hpp"

#include <minizip/unzip.h>
#include <cstdio>
#include <filesystem>
#include <vector>

namespace fs = std::filesystem;

namespace archive {

bool zip_has_switch_root(const std::string& zip_path) {
    unzFile uf = unzOpen64(zip_path.c_str());
    if (!uf) return false;

    unz_global_info64 gi{};
    if (unzGetGlobalInfo64(uf, &gi) != UNZ_OK || gi.number_entry == 0) {
        unzClose(uf);
        return false;
    }

    bool all_switch = true;
    for (uLong i = 0; i < gi.number_entry; ++i) {
        char fname[512]{};
        if (unzGetCurrentFileInfo64(uf, nullptr, fname, sizeof(fname), nullptr, 0, nullptr, 0) != UNZ_OK) {
            all_switch = false;
            break;
        }
        std::string s(fname);
        if (s != "switch" && s.rfind("switch/", 0) != 0 && s.rfind("switch\\", 0) != 0) {
            all_switch = false;
            break;
        }
        if (i + 1 < gi.number_entry && unzGoToNextFile(uf) != UNZ_OK) {
            break;
        }
    }
    unzClose(uf);
    return all_switch;
}

bool extract_zip(const std::string& zip_path,
                 const std::string& dest_dir,
                 const ExtractProgressCallback& progress_cb,
                 std::string& error_out) {
    unzFile uf = unzOpen64(zip_path.c_str());
    if (!uf) {
        error_out = "Failed to open ZIP archive";
        return false;
    }

    unz_global_info64 gi{};
    if (unzGetGlobalInfo64(uf, &gi) != UNZ_OK) {
        unzClose(uf);
        error_out = "Failed to read ZIP header";
        return false;
    }

    std::error_code ec;
    fs::create_directories(dest_dir, ec);

    std::vector<char> buf(65536);
    int total = static_cast<int>(gi.number_entry);

    for (uLong i = 0; i < gi.number_entry; ++i) {
        unz_file_info64 file_info{};
        char filename_inzip[512]{};
        if (unzGetCurrentFileInfo64(uf, &file_info, filename_inzip, sizeof(filename_inzip), nullptr, 0, nullptr, 0) != UNZ_OK) {
            unzClose(uf);
            error_out = "Failed reading ZIP entry info";
            return false;
        }

        std::string rel(filename_inzip);
        if (progress_cb) {
            progress_cb(static_cast<int>(i + 1), total, rel);
        }

        // Guard against zip-slip
        if (rel.find("..") != std::string::npos) {
            if (i + 1 < gi.number_entry && unzGoToNextFile(uf) != UNZ_OK) break;
            continue;
        }

        fs::path out_path = fs::path(dest_dir) / rel;
        if (!rel.empty() && (rel.back() == '/' || rel.back() == '\\')) {
            fs::create_directories(out_path, ec);
        } else {
            fs::create_directories(out_path.parent_path(), ec);
            if (unzOpenCurrentFile(uf) != UNZ_OK) {
                unzClose(uf);
                error_out = "Failed opening ZIP entry: " + rel;
                return false;
            }

            std::string tmp_path = out_path.string() + ".tmp";
            FILE* out = std::fopen(tmp_path.c_str(), "wb");
            if (!out) {
                unzCloseCurrentFile(uf);
                unzClose(uf);
                error_out = "Failed creating file: " + out_path.string();
                return false;
            }

            std::uint64_t written = 0;
            int err = UNZ_OK;
            do {
                err = unzReadCurrentFile(uf, buf.data(), static_cast<unsigned>(buf.size()));
                if (err < 0) {
                    std::fclose(out);
                    fs::remove(tmp_path, ec);
                    unzCloseCurrentFile(uf);
                    unzClose(uf);
                    error_out = "Error decompressing: " + rel;
                    return false;
                }
                if (err > 0) {
                    if (std::fwrite(buf.data(), 1, static_cast<size_t>(err), out) != static_cast<size_t>(err)) {
                        std::fclose(out);
                        fs::remove(tmp_path, ec);
                        unzCloseCurrentFile(uf);
                        unzClose(uf);
                        error_out = "Disk write error: " + out_path.string();
                        return false;
                    }
                    written += static_cast<std::uint64_t>(err);
                }
            } while (err > 0);

            std::fclose(out);
            unzCloseCurrentFile(uf);
            fs::remove(out_path, ec);
            fs::rename(tmp_path, out_path, ec);
            if (ec) {
                fs::remove(tmp_path, ec);
                unzClose(uf);
                error_out = "Failed finalizing file: " + out_path.string();
                return false;
            }
            logger::log("Extracted " + rel + " (" + std::to_string(written) + " bytes)");
        }

        if (i + 1 < gi.number_entry) {
            if (unzGoToNextFile(uf) != UNZ_OK) {
                unzClose(uf);
                error_out = "Failed advancing ZIP archive";
                return false;
            }
        }
    }

    unzClose(uf);
    return true;
}

std::string find_nro_in_dir(const std::string& dir, const std::string& preferred_name) {
    std::error_code ec;
    if (!fs::exists(dir, ec)) return "";

    std::string fallback;
    for (auto it = fs::recursive_directory_iterator(dir, ec); it != fs::recursive_directory_iterator(); it.increment(ec)) {
        if (ec) continue;
        if (!it->is_regular_file(ec)) continue;
        const auto& p = it->path();
        if (p.extension() == ".nro") {
            if (!preferred_name.empty() && p.filename() == preferred_name) {
                return p.string();
            }
            if (fallback.empty()) {
                fallback = p.string();
            }
        }
    }
    return fallback;
}

} // namespace archive
