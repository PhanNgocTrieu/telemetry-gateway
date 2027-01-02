#include "core/value_text.h"

#include <cstdint>
#include <iomanip>
#include <sstream>
#include <string>

namespace gateway::core {

std::string value_to_text(std::int64_t value_milli) {
    constexpr std::int64_t MILLI = 1000;
    constexpr std::int64_t MILLI_PER_CENTI = 10;
    const bool is_negative = value_milli < 0;
    const std::int64_t magnitude = is_negative ? -value_milli : value_milli;
    std::ostringstream text{};
    text << (is_negative ? "-" : "") << (magnitude / MILLI) << '.' << std::setfill('0')
         << std::setw(2) << ((magnitude % MILLI) / MILLI_PER_CENTI);
    return text.str();
}

}  // namespace gateway::core
