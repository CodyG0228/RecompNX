#pragma once

#include "catalog.hpp"
#include <functional>
#include <string>

namespace rommgr {

struct RomCheckResult {
    bool ok = false;
    bool converted = false;
    std::string message;
    std::string actual_md5;
};

using RomProgressCb = std::function<void(std::uint64_t done, std::uint64_t total, const std::string& status)>;

// Computes MD5 of a file; if n64_normalize is true, computes MD5 as big-endian .z64
// and sets out_endian ("z64", "v64", "n64", or "unknown").
bool compute_md5(const std::string& path,
                 bool n64_normalize,
                 std::string& out_md5,
                 std::string& out_endian,
                 std::string& out_err);

// Verifies existing required_file or scans sdmc:/switch/RecompNX/roms/ and game.install_dir
// to find, byte-swap (if needed), verify MD5, and place the ROM at target_required_file.
RomCheckResult provision_or_verify_rom(const GameEntry& game,
                                       const std::string& target_required_file,
                                       const RomProgressCb& cb = nullptr);

} // namespace rommgr
