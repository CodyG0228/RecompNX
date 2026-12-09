#include "launcher.hpp"
#include "logger.hpp"

#include <switch.h>
#include <filesystem>
#include <unistd.h>

namespace fs = std::filesystem;

namespace launcher {

bool can_launch_nro() {
    return envHasNextLoad();
}

bool schedule_nro_launch(const std::string& nro_path) {
    if (!envHasNextLoad()) {
        logger::log("Launch failed: envHasNextLoad() == false");
        return false;
    }
    std::error_code ec;
    if (!fs::exists(nro_path, ec)) {
        logger::log("Launch failed: NRO not found at " + nro_path);
        return false;
    }

    fs::path parent = fs::path(nro_path).parent_path();
    if (!parent.empty()) {
        ::chdir(parent.string().c_str());
    }

    std::string quoted_arg = "\"" + nro_path + "\"";
    Result rc = envSetNextLoad(nro_path.c_str(), quoted_arg.c_str());
    logger::log("envSetNextLoad(" + nro_path + ") rc=0x" + std::to_string(rc));
    return R_SUCCEEDED(rc);
}

} // namespace launcher
