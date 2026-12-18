#include "lae/timestamp.hpp"

#include <cstdio>

namespace lae {
namespace {

// Howard Hinnant's days_from_civil: days since 1970-01-01 for a proleptic
// Gregorian date.
constexpr int64_t days_from_civil(int64_t y, unsigned m, unsigned d) {
  y -= m <= 2;
  const int64_t era = (y >= 0 ? y : y - 399) / 400;
  const unsigned yoe = static_cast<unsigned>(y - era * 400);
  const unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
  const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
  return era * 146097 + static_cast<int64_t>(doe) - 719468;
}

constexpr void civil_from_days(int64_t z, int64_t& y, unsigned& m, unsigned& d) {
  z += 719468;
  const int64_t era = (z >= 0 ? z : z - 146096) / 146097;
  const unsigned doe = static_cast<unsigned>(z - era * 146097);
  const unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
  y = static_cast<int64_t>(yoe) + era * 400;
  const unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
  const unsigned mp = (5 * doy + 2) / 153;
  d = doy - (153 * mp + 2) / 5 + 1;
  m = mp < 10 ? mp + 3 : mp - 9;
  y += m <= 2;
}

inline bool digits(const char* p, int n, int& out) {
  int v = 0;
  for (int i = 0; i < n; ++i) {
    const unsigned c = static_cast<unsigned char>(p[i]) - '0';
    if (c > 9) return false;
    v = v * 10 + static_cast<int>(c);
  }
  out = v;
  return true;
}

constexpr bool is_leap(int64_t y) { return (y % 4 == 0 && y % 100 != 0) || y % 400 == 0; }

}  // namespace

std::optional<int64_t> parse_iso8601_ms(std::string_view s) {
  // Fixed-width prefix: YYYY-MM-DDTHH:MM:SS (19 chars).
  if (s.size() < 19) return std::nullopt;
  const char* p = s.data();
  int year, mon, day, hh, mm, ss;
  if (!digits(p, 4, year) || p[4] != '-' || !digits(p + 5, 2, mon) || p[7] != '-' ||
      !digits(p + 8, 2, day) || (p[10] != 'T' && p[10] != 't') || !digits(p + 11, 2, hh) ||
      p[13] != ':' || !digits(p + 14, 2, mm) || p[16] != ':' || !digits(p + 17, 2, ss)) {
    return std::nullopt;
  }
  static constexpr unsigned kDaysIn[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
  if (mon < 1 || mon > 12 || day < 1) return std::nullopt;
  const unsigned max_day = kDaysIn[mon - 1] + (mon == 2 && is_leap(year) ? 1 : 0);
  if (static_cast<unsigned>(day) > max_day || hh > 23 || mm > 59 || ss > 60) return std::nullopt;

  size_t i = 19;
  int64_t millis = 0;
  if (i < s.size() && (s[i] == '.' || s[i] == ',')) {
    ++i;
    int scale = 100;
    size_t start = i;
    while (i < s.size() && static_cast<unsigned>(s[i] - '0') <= 9) {
      if (scale > 0) {
        millis += (s[i] - '0') * scale;
        scale /= 10;
      }
      ++i;
    }
    if (i == start) return std::nullopt;
  }

  int64_t offset_sec = 0;
  if (i < s.size()) {
    if (s[i] == 'Z' || s[i] == 'z') {
      ++i;
    } else if (s[i] == '+' || s[i] == '-') {
      const int sign = s[i] == '-' ? -1 : 1;
      ++i;
      int oh, om = 0;
      if (i + 2 > s.size() || !digits(s.data() + i, 2, oh)) return std::nullopt;
      i += 2;
      if (i < s.size() && s[i] == ':') ++i;
      if (i + 2 <= s.size() && digits(s.data() + i, 2, om)) i += 2;
      if (oh > 23 || om > 59) return std::nullopt;
      offset_sec = sign * (oh * 3600 + om * 60);
    }
  }
  if (i != s.size()) return std::nullopt;

  const int64_t days = days_from_civil(year, static_cast<unsigned>(mon), static_cast<unsigned>(day));
  const int64_t secs = days * 86400 + hh * 3600 + mm * 60 + ss - offset_sec;
  return secs * 1000 + millis;
}

std::string format_iso8601_ms(int64_t epoch_ms) {
  int64_t secs = epoch_ms / 1000;
  int64_t ms = epoch_ms % 1000;
  if (ms < 0) {
    ms += 1000;
    secs -= 1;
  }
  int64_t days = secs / 86400;
  int64_t rem = secs % 86400;
  if (rem < 0) {
    rem += 86400;
    days -= 1;
  }
  int64_t y;
  unsigned m, d;
  civil_from_days(days, y, m, d);
  char buf[40];
  std::snprintf(buf, sizeof buf, "%04lld-%02u-%02uT%02d:%02d:%02d.%03dZ", static_cast<long long>(y), m, d,
                static_cast<int>(rem / 3600), static_cast<int>(rem % 3600 / 60), static_cast<int>(rem % 60),
                static_cast<int>(ms));
  return buf;
}

}  // namespace lae
