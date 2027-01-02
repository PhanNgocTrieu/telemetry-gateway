#ifndef TG_MONITOR_TEXT_H
#define TG_MONITOR_TEXT_H

#include "app/telemetry_view.h"

#include <cstdint>
#include <string>
#include <vector>

namespace gateway::app {

// The lines of the monitor screen. The number of lines is always the same.
std::vector<std::string> monitor_lines(const CL_Telemetry_View& view, std::uint64_t now_ns);

}  // namespace gateway::app

#endif  // TG_MONITOR_TEXT_H
