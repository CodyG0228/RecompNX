#pragma once

#include "catalog.hpp"
#include <functional>
#include <string>
#include <cstdint>

namespace net {

using ProgressCallback = std::function<bool(std::uint64_t downloaded, std::uint64_t total)>;

ReleaseInfo fetch_github_release(const std::string& repo,
                                 const std::string& release_tag,
                                 const std::string& asset_match);

bool fetch_text(const std::string& url, std::string& body_out, std::string& error_out);

bool download_file(const std::string& url,
                   const std::string& dest_path,
                   const ProgressCallback& progress_cb,
                   std::string& error_out,
                   void* reuse_curl_handle = nullptr);

void* create_reusable_handle();
void destroy_reusable_handle(void* handle);

} // namespace net
