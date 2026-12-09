#pragma once

#include <functional>
#include <string>

namespace archive {

using ExtractProgressCallback = std::function<void(int current_file, int total_files, const std::string& filename)>;

bool zip_has_switch_root(const std::string& zip_path);

bool extract_zip(const std::string& zip_path,
                 const std::string& dest_dir,
                 const ExtractProgressCallback& progress_cb,
                 std::string& error_out);

std::string find_nro_in_dir(const std::string& dir, const std::string& preferred_name);

} // namespace archive
