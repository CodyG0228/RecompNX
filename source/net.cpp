#include "net.hpp"
#include "json.hpp"
#include "logger.hpp"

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

std::string to_lower_copy(const std::string& s) {
    std::string out(s.size(), '\0');
    std::transform(s.begin(), s.end(), out.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return out;
}

bool contains_ci(const std::string& haystack, const std::string& needle) {
    if (needle.empty()) return true;
    return to_lower_copy(haystack).find(to_lower_copy(needle)) != std::string::npos;
}

bool ends_with_ci(const std::string& s, const std::string& suffix) {
    if (s.size() < suffix.size()) return false;
    return to_lower_copy(s.substr(s.size() - suffix.size())) == to_lower_copy(suffix);
}

bool is_excluded_asset(const std::string& name) {
    static const char* BAD_SUBSTRS[] = {
        "windows", "win64", "win32", "linux", "macos", "mac-arm64", "mac-intel", "osx", "_mac.", "-mac.", "mac.zip",
        "anbernic", "vita", "ps5", "ps4", "3ds", "wiiu", "pgo-profile",
        "extractor", "builder", "-symbols.elf", "nx2.nro", "nx2.zip", "switch2.zip",
        "-source", "_source", "source.", "screenshots",
        "checksums", "sha256", "packaging_commit", "install.md", "third-party", "license"
    };
    std::string low = to_lower_copy(name);
    for (const char* bad : BAD_SUBSTRS) {
        if (low.find(bad) != std::string::npos) return true;
    }
    if (low.find("android") != std::string::npos &&
        low.find("-nx") == std::string::npos &&
        low.find("_nx") == std::string::npos &&
        low.find("switch") == std::string::npos) {
        return true;
    }
    static const char* BAD_EXTS[] = {".apk", ".exe", ".dmg", ".appimage", ".nsp", ".flatpak", ".tar.gz", ".tar.xz"};
    for (const char* ext : BAD_EXTS) {
        if (ends_with_ci(low, ext)) return true;
    }
    return false;
}

bool is_companion_ext(const std::string& name) {
    static const char* EXTS[] = {
        ".bin", ".o2r", ".otr", ".json", ".toml", ".txt", ".ini", ".cfg", ".sealed", ".dat"
    };
    for (const char* ext : EXTS) {
        if (ends_with_ci(name, ext)) return true;
    }
    return false;
}

bool is_regional_alt_nro(const std::string& name) {
    std::string low = to_lower_copy(name);
    static const char* ALTS[] = {"-rus.nro", "-cht.nro", "-jpn.nro", "-kor.nro", "-pal-", "-ru.bin", "remix-nx-eur"};
    for (const char* a : ALTS) {
        if (low.find(a) != std::string::npos) return true;
    }
    return false;
}

std::vector<ReleaseAsset> select_switch_assets(const std::vector<ReleaseAsset>& raw,
                                               const std::string& asset_match) {
    std::vector<ReleaseAsset> zips;
    std::vector<ReleaseAsset> nros;
    std::vector<ReleaseAsset> companions;

    for (const auto& a : raw) {
        if (a.download_url.empty() || is_excluded_asset(a.name)) continue;
        if (ends_with_ci(a.name, ".zip")) {
            zips.push_back(a);
        } else if (ends_with_ci(a.name, ".nro")) {
            nros.push_back(a);
        } else if (is_companion_ext(a.name)) {
            if (!is_regional_alt_nro(a.name)) {
                companions.push_back(a);
            }
        }
    }

    std::vector<ReleaseAsset> chosen;

    // Pick primary ZIP if available
    if (!zips.empty()) {
        const ReleaseAsset* best_zip = nullptr;
        for (const auto& z : zips) {
            if (!asset_match.empty() && contains_ci(z.name, asset_match) && !contains_ci(z.name, "-eur")) {
                best_zip = &z;
                break;
            }
        }
        if (!best_zip) {
            for (const auto& z : zips) {
                if (contains_ci(z.name, "switch") && !contains_ci(z.name, "-eur")) {
                    best_zip = &z;
                    break;
                }
            }
        }
        if (!best_zip && !asset_match.empty()) {
            for (const auto& z : zips) {
                if (contains_ci(z.name, asset_match)) {
                    best_zip = &z;
                    break;
                }
            }
        }
        if (!best_zip) best_zip = &zips[0];
        chosen.push_back(*best_zip);
    }

    // Pick primary NRO (needed when there is no ZIP, or when the ZIP is only a starter/update pack)
    if (!nros.empty()) {
        const ReleaseAsset* best_nro = nullptr;
        for (const auto& n : nros) {
            if (!asset_match.empty() && contains_ci(n.name, asset_match) && !is_regional_alt_nro(n.name)) {
                best_nro = &n;
                break;
            }
        }
        if (!best_nro) {
            for (const auto& n : nros) {
                if (!is_regional_alt_nro(n.name)) {
                    best_nro = &n;
                    break;
                }
            }
        }
        if (!best_nro) best_nro = &nros[0];
        chosen.push_back(*best_nro);
    }

    // Include all companion assets (.bin shaders, .json, .o2r, .toml, etc.)
    for (const auto& c : companions) {
        chosen.push_back(c);
    }

    return chosen;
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
    headers = curl_slist_append(headers, "User-Agent: RecompNX/1.2.1");

    curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
    curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
    curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 0L);
    curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 0L);
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(curl, CURLOPT_IPRESOLVE, CURL_IPRESOLVE_V4);
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 15L);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, 25L);
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, write_string_cb);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &body_out);

    CURLcode res = curl_easy_perform(curl);
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &code_out);
    curl_slist_free_all(headers);
    curl_easy_cleanup(curl);

    if (res != CURLE_OK) {
        err_out = std::string("Network error: ") + curl_easy_strerror(res);
        logger::log("HTTP GET failed (" + url + "): " + err_out);
        return false;
    }
    return true;
}

ReleaseInfo fetch_via_github_html(const std::string& repo, const std::string& asset_match, const std::string& release_tag) {
    ReleaseInfo out;
    std::string body, err;
    long code = 0;

    if (release_tag.rfind("tags/", 0) == 0 && release_tag.size() > 5) {
        out.tag = release_tag.substr(5);
    } else {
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
    }

    std::string exp_body;
    if (!http_get_string("https://github.com/" + repo + "/releases/expanded_assets/" + out.tag, false, exp_body, code, err) || code != 200) {
        out.error = err.empty() ? ("Assets HTTP " + std::to_string(code)) : err;
        return out;
    }

    std::vector<ReleaseAsset> raw;
    std::string dl_prefix = "/" + repo + "/releases/download/";
    size_t search_pos = 0;
    while ((search_pos = exp_body.find(dl_prefix, search_pos)) != std::string::npos) {
        size_t href_end = exp_body.find('"', search_pos);
        if (href_end == std::string::npos) break;
        std::string rel_href = exp_body.substr(search_pos, href_end - search_pos);
        size_t slash = rel_href.rfind('/');
        std::string fname = (slash != std::string::npos) ? rel_href.substr(slash + 1) : rel_href;
        raw.push_back(ReleaseAsset{fname, "https://github.com" + rel_href, 0});
        search_pos = href_end;
    }

    out.assets = select_switch_assets(raw, asset_match);
    out.fetched = !out.assets.empty();
    if (!out.fetched) {
        out.error = "No Switch assets found";
    }
    return out;
}

} // namespace

namespace net {

ReleaseInfo fetch_github_release(const std::string& repo,
                                 const std::string& release_tag,
                                 const std::string& asset_match) {
    ReleaseInfo out;
    if (release_tag.rfind("direct:", 0) == 0 && release_tag.size() > 7) {
        std::string direct_url = release_tag.substr(7);
        size_t slash = direct_url.rfind('/');
        std::string fname = (slash != std::string::npos) ? direct_url.substr(slash + 1) : "boot.nro";
        out.fetched = true;
        out.tag = "repo";
        out.assets.push_back(ReleaseAsset{fname, direct_url, 0});
        return out;
    }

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
    if (http_code == 403 || http_code == 429) {
        return fetch_via_github_html(repo, asset_match, release_tag);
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
        std::vector<ReleaseAsset> raw;
        if (j.contains("assets") && j["assets"].is_array()) {
            for (const auto& a : j["assets"]) {
                ReleaseAsset ra;
                ra.name = a.value("name", "");
                ra.download_url = a.value("browser_download_url", "");
                ra.size_bytes = a.value("size", std::uint64_t{0});
                raw.push_back(std::move(ra));
            }
        }
        out.assets = select_switch_assets(raw, asset_match);
        out.fetched = !out.assets.empty();
        if (!out.fetched) {
            out.error = "No Switch assets found";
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

void* create_reusable_handle() {
    return curl_easy_init();
}

void destroy_reusable_handle(void* handle) {
    if (handle) {
        curl_easy_cleanup(static_cast<CURL*>(handle));
    }
}

bool download_file(const std::string& url,
                   const std::string& dest_path,
                   const ProgressCallback& progress_cb,
                   std::string& error_out,
                   void* reuse_curl_handle) {
    std::error_code ec;
    fs::create_directories(fs::path(dest_path).parent_path(), ec);

    std::string tmp_dest = dest_path + ".part";
    FILE* fp = std::fopen(tmp_dest.c_str(), "wb");
    if (!fp) {
        error_out = "Cannot open file for writing: " + dest_path;
        return false;
    }

    CURL* curl = reuse_curl_handle ? static_cast<CURL*>(reuse_curl_handle) : curl_easy_init();
    if (!curl) {
        std::fclose(fp);
        fs::remove(tmp_dest, ec);
        error_out = "curl_easy_init failed";
        return false;
    }
    if (reuse_curl_handle) {
        curl_easy_reset(curl);
    }

    DownloadProgressCtx ctx{&progress_cb};
    curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
    curl_easy_setopt(curl, CURLOPT_USERAGENT, "RecompNX/1.2.1 (https://github.com/CodyG0228/RecompNX)");
    curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(curl, CURLOPT_MAXREDIRS, 10L);
    curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 0L);
    curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 0L);
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(curl, CURLOPT_IPRESOLVE, CURL_IPRESOLVE_V4);
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 15L);
    curl_easy_setopt(curl, CURLOPT_LOW_SPEED_LIMIT, 1024L);
    curl_easy_setopt(curl, CURLOPT_LOW_SPEED_TIME, 20L);
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, write_file_cb);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, fp);
    curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);
    curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, xfer_progress_cb);
    curl_easy_setopt(curl, CURLOPT_XFERINFODATA, &ctx);

    CURLcode res = curl_easy_perform(curl);
    long http_code = 0;
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &http_code);
    if (!reuse_curl_handle) {
        curl_easy_cleanup(curl);
    }
    std::fclose(fp);

    if (res != CURLE_OK) {
        fs::remove(tmp_dest, ec);
        error_out = std::string("Download failed: ") + curl_easy_strerror(res);
        logger::log("Download failed (" + url + "): " + error_out);
        return false;
    }
    if (http_code < 200 || http_code >= 300) {
        fs::remove(tmp_dest, ec);
        error_out = "Download HTTP " + std::to_string(http_code);
        return false;
    }

    fs::remove(dest_path, ec);
    fs::rename(tmp_dest, dest_path, ec);
    if (ec) {
        fs::remove(tmp_dest, ec);
        error_out = "Failed finalizing download: " + dest_path;
        return false;
    }
    return true;
}

} // namespace net
