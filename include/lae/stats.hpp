#pragma once
#include <cstdint>
#include <limits>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#include "lae/parser.hpp"

namespace lae {

// Append-only store of latency samples in fixed 64 KiB blocks.
//
// A growing std::vector reallocates and copies, and once it is large each
// reallocation is an mmap/munmap pair; munmap forces TLB shootdowns on every
// core running the process, which serializes the workers. Fixed blocks are
// served from each thread's malloc arena, are never moved, and two buffers
// merge by splicing block pointers.
class SampleBuffer {
 public:
  static constexpr size_t kBlockSize = 16 * 1024;  // samples per block

  void push_back(uint32_t v) {
    if (fill_ == kBlockSize) new_block();
    cur_[fill_++] = v;
  }
  size_t size() const { return blocks_.empty() ? 0 : (blocks_.size() - 1) * kBlockSize + fill_; }
  bool empty() const { return size() == 0; }

  // Moves all of `other`'s samples into this buffer (O(number of blocks)).
  void append(SampleBuffer&& other);

  // Copies every sample to `out`, which must have room for size() values.
  void copy_to(uint32_t* out) const;

  // Read access to the raw blocks: block i holds block_len(i) samples.
  size_t block_count() const { return blocks_.size(); }
  const uint32_t* block(size_t i) const { return blocks_[i].get(); }
  size_t block_len(size_t i) const { return i + 1 == blocks_.size() ? fill_ : kBlockSize; }

 private:
  void new_block();

  // Invariant: every block but the last is full; the last holds fill_ samples.
  std::vector<std::unique_ptr<uint32_t[]>> blocks_;
  uint32_t* cur_ = nullptr;
  size_t fill_ = kBlockSize;
};

// Running totals for one service. Each worker owns its own instances, so
// add() takes no locks; workers' results are combined with merge().
struct ServiceAccumulator {
  uint64_t requests = 0;
  uint64_t server_errors = 0;  // 5xx
  uint64_t client_errors = 0;  // 4xx
  uint64_t latency_sum_us = 0;
  uint32_t latency_min_us = std::numeric_limits<uint32_t>::max();
  uint32_t latency_max_us = 0;
  int64_t first_ts_ms = std::numeric_limits<int64_t>::max();
  int64_t last_ts_ms = std::numeric_limits<int64_t>::min();
  SampleBuffer latencies_us;  // every sample, for exact percentiles

  void add(const LogRecord& r) {
    ++requests;
    server_errors += r.status >= 500 && r.status <= 599;
    client_errors += r.status >= 400 && r.status <= 499;
    latency_sum_us += r.latency_us;
    if (r.latency_us < latency_min_us) latency_min_us = r.latency_us;
    if (r.latency_us > latency_max_us) latency_max_us = r.latency_us;
    if (r.timestamp_ms < first_ts_ms) first_ts_ms = r.timestamp_ms;
    if (r.timestamp_ms > last_ts_ms) last_ts_ms = r.timestamp_ms;
    latencies_us.push_back(r.latency_us);
  }

  void merge(ServiceAccumulator&& other);
};

// Per-worker aggregation state: one accumulator per service seen.
struct Aggregate {
  std::unordered_map<std::string, ServiceAccumulator> services;
  uint64_t lines = 0;
  uint64_t malformed = 0;
  uint64_t filtered_out = 0;  // parsed but outside the time window
  uint64_t bytes = 0;

  ServiceAccumulator& service(std::string_view name) {
    lookup_key_.assign(name.data(), name.size());  // reuses capacity: no allocation per line
    auto it = services.find(lookup_key_);
    if (it == services.end()) it = services.emplace(lookup_key_, ServiceAccumulator{}).first;
    return it->second;
  }

  void merge(Aggregate&& other);

 private:
  std::string lookup_key_;
};

// Final statistics for one service (or for all services combined).
struct ServiceSummary {
  std::string service;
  uint64_t requests = 0;
  uint64_t server_errors = 0;
  uint64_t client_errors = 0;
  double error_rate = 0;       // server_errors / requests
  double throughput_rps = 0;   // requests per second of log time
  int64_t first_ts_ms = 0;
  int64_t last_ts_ms = 0;
  double latency_min_ms = 0;
  double latency_mean_ms = 0;
  double latency_p50_ms = 0;
  double latency_p95_ms = 0;
  double latency_p99_ms = 0;
  double latency_max_ms = 0;
};

// Nearest-rank percentile; `p` in (0, 100]. Reorders `v`.
uint32_t percentile(std::vector<uint32_t>& v, double p);

// Computes p50/p95/p99 with three successive nth_element passes. Reorders `v`.
void percentiles_50_95_99(std::vector<uint32_t>& v, uint32_t out[3]);

// Exact p50/p95/p99 (same nearest-rank definition) over the union of several
// buffers, without copying them, using `threads` threads. Two-pass radix
// select: count samples by their high 16 bits to find the bucket holding each
// rank, then count low 16 bits within just those buckets. O(n) and parallel,
// versus a serial copy + nth_element over every sample.
void percentiles_50_95_99_parallel(const std::vector<const SampleBuffer*>& buffers, unsigned threads,
                                   uint32_t out[3]);

// Turns an accumulator into a summary. `span_ms` is the time span used for throughput; when <= 0 the span between
// the first and last request is used.
ServiceSummary summarize(const std::string& name, const ServiceAccumulator& acc, int64_t span_ms = 0);

// Same, but takes the latency samples separately (reordered in place) instead
// of from acc.latencies_us; used when samples are gathered from several places.
ServiceSummary summarize(const std::string& name, const ServiceAccumulator& acc, std::vector<uint32_t>& samples,
                         int64_t span_ms);

}  // namespace lae
