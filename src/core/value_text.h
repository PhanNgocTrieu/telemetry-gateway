#ifndef TG_VALUE_TEXT_H
#define TG_VALUE_TEXT_H

#include <cstdint>
#include <string>

namespace gateway::core {

// Two decimals, which is exact for every signal: 100000 gives "100.00".
std::string value_to_text(std::int64_t value_milli);

}  // namespace gateway::core

#endif  // TG_VALUE_TEXT_H
