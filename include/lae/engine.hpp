#pragma once
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "lae/stats.hpp"

namespace lae {

enum class Aggregation {
  PerThread,    // each worker aggregates privately; merged once at the end
  SharedMutex,  // baseline: all workers update one aggregate under a mutex
};

struct EngineOptions {
  Aggregation aggregation = Aggregation::PerThread;
  unsigned threads = 1;                 // 0 = std::thread::hardware_concurrency()
  std::optional<int64_t> from_ms;       // inclusive lower bound on timestamps
  std::optional<int64_t> to_ms;         // exclusive upper bound on timestamps
  size_t buffer_size = 1 << 20;         // per-worker read buffer
};

struct EngineTimings {
  double scan_seconds = 0;   // read + parse + per-thread aggregation (parallel phase)
  double merge_seconds = 0;  // combining per-thread aggregates
  double stats_seconds = 0;  // percentiles and summaries
  double total_seconds = 0;
};

struct AnalysisResult {
  std::vector<ServiceSummary> services;  // sorted by service name
  ServiceSummary overall;                // all services combined
  uint64_t lines = 0;
  uint64_t malformed = 0;
  uint64_t filtered_out = 0;
  uint64_t bytes = 0;
  unsigned threads_used = 1;
  bool shared_mutex = false;           // true when using Aggregation::SharedMutex
  EngineTimings timings;
};

// Analyzes a log file. The file is split into `threads` byte ranges aligned
// to line boundaries; each worker reads its range with its own buffer and
// aggregates into private state, and the main thread merges at the end.
AnalysisResult analyze_file(const std::string& path, const EngineOptions& opts);

}  // namespace lae
