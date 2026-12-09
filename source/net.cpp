#include "net.hpp"
#include "json.hpp"

#include <curl/curl.h>
#include <algorithm>
#include <cctype>
#include <cstdio>
#include <filesystem>
#include <vector>

namespace fs = std::filesystem;
using json = nlohmann::json;

namespace {

size_t write_string_cb(void* contents, size_t size, size_t nmemb, void* userp) {
    size_t total = size * nmemb;
    auto* str = static_cast<std::string*>(userp);
    str->append(static_cast<const char*>(contents), total);
    return total;
}

size_t write_file_cb(void* contents, size_t size, size_t nmemb, void* userp) {
    auto* fp = static_cast<FILE*>(userp);
    return std::fwrite(contents, size, nmemb, fp);
}

struct DownloadProgressCtx {
    const net::ProgressCallback* cb;
};

int xfer_progress_cb(void* clientp, curl_off_t dltotal, curl_off_t dlnow, curl_off_t, curl_off_t) {
    auto* ctx = static_cast<DownloadProgressCtx*>(clientp);
    if (ctx && ctx->cb && *(ctx->cb)) {
        bool cont = (*(ctx->cb))(
            dlnow > 0 ? static_cast<std::uint64_t>(dlnow) : 0,
            dltotal > 0 ? static_cast<std::uint64_t>(dltotal) : 0
        );
        if (!cont) {
            return 1;
        }
    }
    return 0;
}

bool contains_ci(const std::string& haystack, const std::string& needle) {
    if (needle.empty()) return true;
    auto to_lower = [](unsigned char c) { return static_cast<char>(std::tolower(c)); };
    std::string h(haystack.size(), '\0');
    std::string n(needle.size(), '\0');
    std::transform(haystack.begin(), haystack.end(), h.begin(), to_lower);
    std::transform(needle.begin(), needle.end(), n.begin(), to_lower);
    return h.find(n) != std::string::npos;
}

bool http_get_string(const std::string& url, bool github_api, std::string& body_out, long& code_out, std::string& err_out) {
    CURL* curl = curl_easy_init();
    if (!curl) {
        err_out = "curl_easy_init failed";
        return false;
    }

    struct curl_slist* headers = nullptr;
    if (github_api) {
        headers = curl_slist_append(headers, "Accept: application/vnd.github+json");
    }
    headers = curl_slist_append(headers, "User-Agent: RecompNX/1.0");

    curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
    curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
    curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 0L);
    curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 0L);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, 20L);
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, write_string_cb);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &body_out);

    CURLcode res = curl_easy_perform(curl);
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &code_out);
    curl_slist_free_all(headers);
    curl_easy_cleanup(curl);

    if (res != CURLE_OK) {
        err_out = std::string("Network error: ") + curl_easy_strerror(res);
        return false;
    }
    return true;
}

ReleaseInfo fetch_via_github_html(const std::string& repo, const std::string& asset_match) {
    ReleaseInfo out;
    std::string body, err;
    long code = 0;
    if (!http_get_string("https://github.com/" + repo + "/releases", false, body, code, err) || code != 200) {
        out.error = err.empty() ? ("GitHub HTTP " + std::to_string(code)) : err;
        return out;
    }

    std::string marker = "/" + repo + "/releases/tag/";
    size_t pos = body.find(marker);
    if (pos == std::string::npos) {
        out.error = "No releases found";
        return out;
    }
    pos += marker.size();
    size_t end = body.find('"', pos);
    if (end == std::string::npos) {
        out.error = "Failed parsing release tag";
        return out;
    }
    out.tag = body.substr(pos, end - pos);

    std::string exp_body;
    if (!http_get_string("https://github.com/" + repo + "/releases/expanded_assets/" + out.tag, false, exp_body, code, err) || code != 200) {
        out.error = err.empty() ? ("Assets HTTP " + std::to_string(code)) : err;
        return out;
    }

    std::string dl_prefix = "/" + repo + "/releases/download/";
    size_t search_pos = 0;
    while ((search_pos = exp_body.find(dl_prefix, search_pos)) != std::string::npos) {
        size_t href_end = exp_body.find('"', search_pos);
        if (href_end == std::string::npos) break;
        std::string rel_href = exp_body.substr(search_pos, href_end - search_pos);
        size_t slash = rel_href.rfind('/');
        std::string fname = (slash != std::string::npos) ? rel_href.substr(slash + 1) : rel_href;
        if (contains_ci(fname, asset_match)) {
            out.asset_name = fname;
            out.download_url = "https://github.com" + rel_href;
            out.fetched = true;
            return out;
        }
        search_pos = href_end;
    }

    out.error = "No matching Switch asset found (" + asset_match + ")";
    return out;
}

} // namespace

namespace net {

ReleaseInfo fetch_github_release(const std::string& repo,
                                 const std::string& release_tag,
                                 const std::string& asset_match) {
    ReleaseInfo out;
    std::string url;
    if (release_tag == "latest_any" || release_tag.empty()) {
        url = "https://api.github.com/repos/" + repo + "/releases?per_page=1";
    } else {
        url = "https://api.github.com/repos/" + repo + "/releases/" + release_tag;
    }

    std::string body, err;
    long http_code = 0;
    if (!http_get_string(url, true, body, http_code, err)) {
        out.error = err;
        return out;
    }
    if (http_code == 403 && (release_tag == "latest_any" || release_tag.empty())) {
        return fetch_via_github_html(repo, asset_match);
    }
    if (http_code != 200) {
        out.error = "GitHub API HTTP " + std::to_string(http_code);
        return out;
    }

    try {
        json parsed = json::parse(body);
        json j = parsed.is_array() ? (parsed.empty() ? json::object() : parsed[0]) : parsed;
        if (j.empty()) {
            out.error = "No releases found";
            return out;
        }
        out.tag = j.value("tag_name", "");
        if (j.contains("assets") && j["assets"].is_array()) {
            for (const auto& a : j["assets"]) {
                std::string name = a.value("name", "");
                if (contains_ci(name, asset_match)) {
                    out.asset_name = name;
                    out.download_url = a.value("browser_download_url", "");
                    out.size_bytes = a.value("size", std::uint64_t{0});
                    out.fetched = !out.download_url.empty();
                    break;
                }
            }
        }
        if (!out.fetched) {
            out.error = "No matching Switch asset found (" + asset_match + ")";
        }
    } catch (...) {
        out.error = "Failed to parse GitHub API JSON";
    }

    return out;
}

bool fetch_text(const std::string& url, std::string& body_out, std::string& error_out) {
    long code = 0;
    if (!http_get_string(url, false, body_out, code, error_out)) {
        return false;
    }
    if (code < 200 || code >= 300) {
        error_out = "HTTP " + std::to_string(code);
        return false;
    }
    return true;
}

bool download_file(const std::string& url,
                   const std::string& dest_path,
                   const ProgressCallback& progress_cb,
                   std::string& error_out) {
    std::error_code ec;
    fs::create_directories(fs::path(dest_path).parent_path(), ec);

    FILE* fp = std::fopen(dest_path.c_str(), "wb");
    if (!fp) {
        error_out = "Cannot open file for writing: " + dest_path;
        return false;
    }

    CURL* curl = curl_easy_init();
    if (!curl) {
        std::fclose(fp);
        error_out = "curl_easy_init failed";
        return false;
    }

    DownloadProgressCtx ctx{&progress_cb};
    curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
    curl_easy_setopt(curl, CURLOPT_USERAGENT, "RecompNX/1.0");
    curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(curl, CURLOPT_MAXREDIRS, 10L);
    curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 0L);
    curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 0L);
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 20L);
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, write_file_cb);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, fp);
    curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);
    curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, xfer_progress_cb);
    curl_easy_setopt(curl, CURLOPT_XFERINFODATA, &ctx);

    CURLcode res = curl_easy_perform(curl);
    long http_code = 0;
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &http_code);
    curl_easy_cleanup(curl);
    std::fclose(fp);

    if (res != CURLE_OK) {
        fs::remove(dest_path, ec);
        error_out = std::string("Download failed: ") + curl_easy_strerror(res);
        return false;
    }
    if (http_code < 200 || http_code >= 300) {
        fs::remove(dest_path, ec);
        error_out = "Download HTTP " + std::to_string(http_code);
        return false;
    }
    return true;
}

} // namespace net
