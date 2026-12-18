#include "lae/engine.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <exception>
#include <mutex>
#include <thread>

#include "lae/chunk_reader.hpp"

namespace lae {
namespace {

using Clock = std::chrono::steady_clock;

double seconds_since(Clock::time_point t0) {
  return std::chrono::duration<double>(Clock::now() - t0).count();
}

// `shared`/`shared_mu` are set only for Aggregation::SharedMutex.
void scan_range(const std::string& path, uint64_t begin, uint64_t end, const EngineOptions& opts, Aggregate& out,
                Aggregate* shared, std::mutex* shared_mu) {
  // Aggregate on this thread's stack, not in `out`: the workers' output slots
  // sit next to each other in one vector, and the counters and lookup key
  // written for every line would false-share cache lines between threads.
  Aggregate agg;
  ChunkReader reader(path, begin, end, opts.buffer_size);
  const int64_t from = opts.from_ms.value_or(std::numeric_limits<int64_t>::min());
  const int64_t to = opts.to_ms.value_or(std::numeric_limits<int64_t>::max());
  std::string_view line;
  LogRecord rec;
  while (reader.next_line(line)) {
    if (line.empty() || (line.size() == 1 && line[0] == '\r')) continue;
    ++agg.lines;
    if (!parse_line(line, rec)) {
      ++agg.malformed;
      continue;
    }
    if (rec.timestamp_ms < from || rec.timestamp_ms >= to) {
      ++agg.filtered_out;
      continue;
    }
    if (shared) {
      std::lock_guard<std::mutex> lock(*shared_mu);
      shared->service(rec.service).add(rec);
    } else {
      agg.service(rec.service).add(rec);
    }
  }
  agg.bytes = reader.bytes_consumed();
  out = std::move(agg);
}

}  // namespace

AnalysisResult analyze_file(const std::string& path, const EngineOptions& opts) {
  const auto t_start = Clock::now();
  const uint64_t size = file_size(path);

  unsigned threads = opts.threads ? opts.threads : std::max(1u, std::thread::hardware_concurrency());
  // Don't hand out ranges smaller than 64 KiB; the thread overhead isn't worth it.
  const uint64_t max_useful = std::max<uint64_t>(1, size / (64 * 1024));
  if (threads > max_useful) threads = static_cast<unsigned>(max_useful);

  std::vector<Aggregate> partials(threads);
  Aggregate shared;
  std::mutex shared_mu;
  const bool use_shared = opts.aggregation == Aggregation::SharedMutex;
  std::vector<std::exception_ptr> errors(threads);
  {
    std::vector<std::thread> workers;
    workers.reserve(threads);
    for (unsigned i = 0; i < threads; ++i) {
      const uint64_t begin = size * i / threads;
      const uint64_t end = size * (i + 1) / threads;
      auto work = [&, i, begin, end] {
        try {
          scan_range(path, begin, end, opts, partials[i], use_shared ? &shared : nullptr, &shared_mu);
        } catch (...) {
          errors[i] = std::current_exception();
        }
      };
      if (threads == 1) {
        work();  // single-threaded path runs on the calling thread
      } else {
        workers.emplace_back(work);
      }
    }
    for (auto& w : workers) w.join();
  }
  for (auto& e : errors) {
    if (e) std::rethrow_exception(e);
  }
  AnalysisResult result;
  result.threads_used = threads;
  result.shared_mutex = use_shared;
  result.timings.scan_seconds = seconds_since(t_start);

  const auto t_merge = Clock::now();
  Aggregate total = std::move(use_shared ? shared : partials[0]);
  if (use_shared) total.merge(std::move(partials[0]));  // line/malformed counters only
  for (unsigned i = 1; i < threads; ++i) total.merge(std::move(partials[i]));
  result.timings.merge_seconds = seconds_since(t_merge);

  const auto t_stats = Clock::now();
  result.lines = total.lines;
  result.malformed = total.malformed;
  result.filtered_out = total.filtered_out;
  result.bytes = total.bytes;

  // Throughput over an explicit window uses the window length when both
  // bounds are given; otherwise each service's observed span.
  int64_t window_ms = 0;
  if (opts.from_ms && opts.to_ms) window_ms = *opts.to_ms - *opts.from_ms;

  std::vector<std::pair<std::string, const ServiceAccumulator*>> items;
  items.reserve(total.services.size());
  for (const auto& kv : total.services) items.emplace_back(kv.first, &kv.second);
  std::sort(items.begin(), items.end(), [](const auto& a, const auto& b) { return a.first < b.first; });

  // Totals across services; its samples are gathered by the stats task below.
  ServiceAccumulator all;
  for (const auto& [name, acc] : items) {
    all.requests += acc->requests;
    all.server_errors += acc->server_errors;
    all.client_errors += acc->client_errors;
    all.latency_sum_us += acc->latency_sum_us;
    all.latency_min_us = std::min(all.latency_min_us, acc->latency_min_us);
    all.latency_max_us = std::max(all.latency_max_us, acc->latency_max_us);
    all.first_ts_ms = std::min(all.first_ts_ms, acc->first_ts_ms);
    all.last_ts_ms = std::max(all.last_ts_ms, acc->last_ts_ms);
  }

  // Percentile selection is the expensive part of this phase.
  // Overall row: parallel radix select across every service's samples.
  {
    std::vector<const SampleBuffer*> buffers;
    for (const auto& kv : items) buffers.push_back(&kv.second->latencies_us);
    std::vector<uint32_t> no_samples;
    result.overall = summarize("ALL", all, no_samples, window_ms);
    uint32_t p[3];
    percentiles_50_95_99_parallel(buffers, threads, p);
    result.overall.latency_p50_ms = p[0] / 1000.0;
    result.overall.latency_p95_ms = p[1] / 1000.0;
    result.overall.latency_p99_ms = p[2] / 1000.0;
  }
  // Per-service rows: independent tasks pulled from a shared counter.
  result.services.resize(items.size());
  std::atomic<size_t> next{0};
  auto stats_worker = [&] {
    for (size_t i; (i = next.fetch_add(1)) < items.size();) {
      result.services[i] = summarize(items[i].first, *items[i].second, window_ms);
    }
  };
  {
    std::vector<std::thread> workers;
    const size_t n = std::min<size_t>(threads, items.size());
    for (size_t i = 1; i < n; ++i) workers.emplace_back(stats_worker);
    stats_worker();
    for (auto& w : workers) w.join();
  }
  result.timings.stats_seconds = seconds_since(t_stats);
  result.timings.total_seconds = seconds_since(t_start);
  return result;
}

}  // namespace lae
