#include "lae/parser.hpp"

#include "lae/timestamp.hpp"

namespace lae {
namespace {

inline bool is_space(char c) { return c == ' ' || c == '\t' || c == '\r'; }

// Returns the next whitespace-delimited token starting at `pos`, advancing it.
inline std::string_view next_token(std::string_view s, size_t& pos) {
  while (pos < s.size() && is_space(s[pos])) ++pos;
  const size_t start = pos;
  while (pos < s.size() && !is_space(s[pos])) ++pos;
  return s.substr(start, pos - start);
}

inline bool parse_status(std::string_view t, uint16_t& out) {
  if (t.size() != 3) return false;
  unsigned v = 0;
  for (char c : t) {
    const unsigned d = static_cast<unsigned char>(c) - '0';
    if (d > 9) return false;
    v = v * 10 + d;
  }
  if (v < 100) return false;
  out = static_cast<uint16_t>(v);
  return true;
}

// Parses a non-negative decimal number of milliseconds into microseconds.
// Digits beyond microsecond precision are truncated; values saturate at
// UINT32_MAX microseconds (~71 minutes).
inline bool parse_latency_us(std::string_view t, uint32_t& out) {
  if (t.empty()) return false;
  size_t i = 0;
  uint64_t whole = 0;
  bool any = false;
  while (i < t.size() && static_cast<unsigned>(t[i] - '0') <= 9) {
    if (whole < 100000000) whole = whole * 10 + static_cast<unsigned>(t[i] - '0');
    ++i;
    any = true;
  }
  uint64_t frac = 0;
  if (i < t.size() && t[i] == '.') {
    ++i;
    int scale = 100;
    while (i < t.size() && static_cast<unsigned>(t[i] - '0') <= 9) {
      if (scale > 0) {
        frac += static_cast<unsigned>(t[i] - '0') * scale;
        scale /= 10;
      }
      ++i;
      any = true;
    }
  }
  if (!any || i != t.size()) return false;
  const uint64_t us = whole * 1000 + frac;
  out = us > UINT32_MAX ? UINT32_MAX : static_cast<uint32_t>(us);
  return true;
}

}  // namespace

bool parse_line(std::string_view line, LogRecord& out) {
  size_t pos = 0;
  const std::string_view ts = next_token(line, pos);
  const std::string_view svc = next_token(line, pos);
  const std::string_view status = next_token(line, pos);
  const std::string_view latency = next_token(line, pos);
  if (latency.empty()) return false;
  if (!next_token(line, pos).empty()) return false;  // trailing garbage

  const auto t = parse_iso8601_ms(ts);
  if (!t) return false;
  if (!parse_status(status, out.status)) return false;
  if (!parse_latency_us(latency, out.latency_us)) return false;
  out.timestamp_ms = *t;
  out.service = svc;
  return true;
}

}  // namespace lae
