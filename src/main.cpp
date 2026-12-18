// lae: analyze a structured request log and print per-service statistics.
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <string>

#include "lae/engine.hpp"
#include "lae/report.hpp"
#include "lae/timestamp.hpp"

namespace {

void usage(const char* argv0) {
  std::cerr << "usage: " << argv0
            << " [options] <logfile>\n"
               "  -t, --threads N     worker threads (default: all cores; 1 = single-threaded)\n"
               "      --from TS       only requests at or after this ISO-8601 timestamp\n"
               "      --to TS         only requests before this ISO-8601 timestamp\n"
               "      --buffer KiB    per-thread read buffer size (default 1024)\n"
               "      --shared        use shared-mutex aggregation (baseline for comparison)\n"
               "      --json          print JSON instead of a table\n"
               "\n"
               "log format, one request per line:\n"
               "  2026-10-17T05:15:36.123Z checkout 200 12.5\n"
               "  <timestamp> <service> <status> <latency_ms>\n";
}

int64_t parse_ts_arg(const char* flag, const char* v) {
  const auto t = lae::parse_iso8601_ms(v);
  if (!t) {
    std::cerr << "invalid timestamp for " << flag << ": " << v << "\n";
    std::exit(2);
  }
  return *t;
}

}  // namespace

int main(int argc, char** argv) {
  lae::EngineOptions opts;
  opts.threads = 0;
  bool json = false;
  std::string path;
  for (int i = 1; i < argc; ++i) {
    const std::string a = argv[i];
    auto value = [&]() -> const char* {
      if (i + 1 >= argc) {
        std::cerr << "missing value for " << a << "\n";
        std::exit(2);
      }
      return argv[++i];
    };
    if (a == "-t" || a == "--threads") {
      opts.threads = static_cast<unsigned>(std::strtoul(value(), nullptr, 10));
    } else if (a == "--from") {
      opts.from_ms = parse_ts_arg("--from", value());
    } else if (a == "--to") {
      opts.to_ms = parse_ts_arg("--to", value());
    } else if (a == "--buffer") {
      opts.buffer_size = std::strtoul(value(), nullptr, 10) * 1024;
    } else if (a == "--shared") {
      opts.aggregation = lae::Aggregation::SharedMutex;
    } else if (a == "--json") {
      json = true;
    } else if (a == "-h" || a == "--help") {
      usage(argv[0]);
      return 0;
    } else if (!a.empty() && a[0] == '-') {
      std::cerr << "unknown option " << a << "\n";
      usage(argv[0]);
      return 2;
    } else {
      path = a;
    }
  }
  if (path.empty()) {
    usage(argv[0]);
    return 2;
  }
  try {
    const auto result = lae::analyze_file(path, opts);
    if (json) {
      lae::print_json_report(std::cout, result);
    } else {
      lae::print_text_report(std::cout, result);
    }
  } catch (const std::exception& e) {
    std::cerr << "error: " << e.what() << "\n";
    return 1;
  }
  return 0;
}
