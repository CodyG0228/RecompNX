#pragma once

#include <string>

namespace launcher {

bool can_launch_nro();
bool schedule_nro_launch(const std::string& nro_path);

} // namespace launcher
