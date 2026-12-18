#pragma once
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace lae {

// Parses an ISO-8601 timestamp of the form
//   YYYY-MM-DDTHH:MM:SS[.fraction][Z|+HH:MM|-HH:MM]
// into milliseconds since the Unix epoch (UTC). A missing zone means UTC.
std::optional<int64_t> parse_iso8601_ms(std::string_view s);

// Formats epoch milliseconds as YYYY-MM-DDTHH:MM:SS.mmmZ.
std::string format_iso8601_ms(int64_t epoch_ms);

}  // namespace lae
