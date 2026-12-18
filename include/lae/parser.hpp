#pragma once
#include <cstdint>
#include <string_view>

namespace lae {

// One parsed request line. `service` points into the caller's buffer and is
// only valid while that buffer is.
struct LogRecord {
  int64_t timestamp_ms = 0;
  std::string_view service;
  uint16_t status = 0;
  uint32_t latency_us = 0;  // latency in microseconds (input is milliseconds)
};

// Parses one line of the form
//   <ISO8601-timestamp> <service> <status> <latency_ms>
// Fields are separated by one or more spaces or tabs; trailing whitespace
// (including '\r') is ignored. Returns false for malformed lines.
bool parse_line(std::string_view line, LogRecord& out);

}  // namespace lae
