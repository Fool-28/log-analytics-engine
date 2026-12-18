#include "lae/stats.hpp"

#include <algorithm>
#include <cmath>
#include <atomic>
#include <cstring>
#include <thread>

namespace lae {

void SampleBuffer::new_block() {
  blocks_.emplace_back(new uint32_t[kBlockSize]);
  cur_ = blocks_.back().get();
  fill_ = 0;
}

void SampleBuffer::append(SampleBuffer&& o) {
  if (o.empty()) return;
  if (empty()) {
    *this = std::move(o);
    o = SampleBuffer();
    return;
  }
  // Only the last block may be partial, so splice o's blocks in and then
  // re-append our partial tail (at most one block of copying). Sample order
  // doesn't matter for percentiles.
  std::unique_ptr<uint32_t[]> tail = std::move(blocks_.back());
  const size_t tail_fill = fill_;
  blocks_.pop_back();
  for (auto& b : o.blocks_) blocks_.push_back(std::move(b));
  cur_ = o.cur_;
  fill_ = o.fill_;
  for (size_t i = 0; i < tail_fill; ++i) push_back(tail[i]);
  o = SampleBuffer();
}

void SampleBuffer::copy_to(uint32_t* out) const {
  for (size_t i = 0; i < blocks_.size(); ++i) {
    const size_t n = i + 1 == blocks_.size() ? fill_ : kBlockSize;
    std::memcpy(out, blocks_[i].get(), n * sizeof(uint32_t));
    out += n;
  }
}

void ServiceAccumulator::merge(ServiceAccumulator&& o) {
  requests += o.requests;
  server_errors += o.server_errors;
  client_errors += o.client_errors;
  latency_sum_us += o.latency_sum_us;
  latency_min_us = std::min(latency_min_us, o.latency_min_us);
  latency_max_us = std::max(latency_max_us, o.latency_max_us);
  first_ts_ms = std::min(first_ts_ms, o.first_ts_ms);
  last_ts_ms = std::max(last_ts_ms, o.last_ts_ms);
  latencies_us.append(std::move(o.latencies_us));
}

void Aggregate::merge(Aggregate&& o) {
  lines += o.lines;
  malformed += o.malformed;
  filtered_out += o.filtered_out;
  bytes += o.bytes;
  for (auto& [name, acc] : o.services) {
    auto it = services.find(name);
    if (it == services.end()) {
      services.emplace(name, std::move(acc));
    } else {
      it->second.merge(std::move(acc));
    }
  }
  o.services.clear();
}

namespace {
size_t rank_index(size_t n, double p) {
  // Nearest-rank: the smallest value with at least p% of samples <= it.
  size_t r = static_cast<size_t>(std::ceil(p / 100.0 * static_cast<double>(n)));
  if (r < 1) r = 1;
  if (r > n) r = n;
  return r - 1;
}
}  // namespace

uint32_t percentile(std::vector<uint32_t>& v, double p) {
  if (v.empty()) return 0;
  const size_t k = rank_index(v.size(), p);
  std::nth_element(v.begin(), v.begin() + static_cast<std::ptrdiff_t>(k), v.end());
  return v[k];
}

void percentiles_50_95_99(std::vector<uint32_t>& v, uint32_t out[3]) {
  if (v.empty()) {
    out[0] = out[1] = out[2] = 0;
    return;
  }
  const double ps[3] = {50, 95, 99};
  auto lo = v.begin();
  for (int i = 0; i < 3; ++i) {
    // After each pass everything right of the k-th element is >= it, so the
    // next (higher) rank only needs to search that suffix.
    const auto kth = v.begin() + static_cast<std::ptrdiff_t>(rank_index(v.size(), ps[i]));
    std::nth_element(lo, kth, v.end());
    out[i] = *kth;
    lo = kth;
  }
}

void percentiles_50_95_99_parallel(const std::vector<const SampleBuffer*>& buffers, unsigned threads,
                                   uint32_t out[3]) {
  struct Span {
    const uint32_t* p;
    size_t n;
  };
  std::vector<Span> spans;
  size_t total = 0;
  for (const auto* b : buffers) {
    for (size_t i = 0; i < b->block_count(); ++i) {
      spans.push_back({b->block(i), b->block_len(i)});
      total += b->block_len(i);
    }
  }
  if (total == 0) {
    out[0] = out[1] = out[2] = 0;
    return;
  }
  if (threads < 1) threads = 1;
  if (threads > spans.size()) threads = static_cast<unsigned>(spans.size());

  constexpr size_t kBuckets = 1 << 16;
  // Runs fn(thread_index, span) over all spans, then returns per-thread
  // histograms of `width` buckets summed into one.
  auto parallel_histogram = [&](size_t width, auto fn) {
    std::vector<std::vector<uint64_t>> local(threads, std::vector<uint64_t>(width));
    std::atomic<size_t> next{0};
    auto worker = [&](unsigned t) {
      uint64_t* h = local[t].data();
      for (size_t i; (i = next.fetch_add(1, std::memory_order_relaxed)) < spans.size();) fn(h, spans[i]);
    };
    std::vector<std::thread> pool;
    for (unsigned t = 1; t < threads; ++t) pool.emplace_back(worker, t);
    worker(0);
    for (auto& th : pool) th.join();
    for (unsigned t = 1; t < threads; ++t)
      for (size_t i = 0; i < width; ++i) local[0][i] += local[t][i];
    return std::move(local[0]);
  };

  const double ps[3] = {50, 95, 99};
  uint64_t rank[3];
  for (int j = 0; j < 3; ++j) rank[j] = rank_index(total, ps[j]);

  // Pass 1: high 16 bits.
  const auto hi = parallel_histogram(kBuckets, [](uint64_t* h, const Span& s) {
    for (size_t i = 0; i < s.n; ++i) ++h[s.p[i] >> 16];
  });
  uint32_t hi_bucket[3];
  uint64_t residual[3];
  for (int j = 0; j < 3; ++j) {
    uint64_t cum = 0;
    size_t b = 0;
    while (cum + hi[b] <= rank[j]) cum += hi[b++];
    hi_bucket[j] = static_cast<uint32_t>(b);
    residual[j] = rank[j] - cum;
  }

  // Pass 2: low 16 bits, only for samples in the three chosen buckets.
  const auto lo = parallel_histogram(3 * kBuckets, [&](uint64_t* h, const Span& s) {
    for (size_t i = 0; i < s.n; ++i) {
      const uint32_t v = s.p[i];
      const uint32_t top = v >> 16;
      for (int j = 0; j < 3; ++j)
        if (top == hi_bucket[j]) ++h[j * kBuckets + (v & 0xFFFF)];
    }
  });
  for (int j = 0; j < 3; ++j) {
    const uint64_t* h = lo.data() + j * kBuckets;
    uint64_t cum = 0;
    size_t b = 0;
    while (cum + h[b] <= residual[j]) cum += h[b++];
    out[j] = (hi_bucket[j] << 16) | static_cast<uint32_t>(b);
  }
}

ServiceSummary summarize(const std::string& name, const ServiceAccumulator& acc, int64_t span_ms) {
  std::vector<uint32_t> samples(acc.latencies_us.size());
  acc.latencies_us.copy_to(samples.data());
  return summarize(name, acc, samples, span_ms);
}

ServiceSummary summarize(const std::string& name, const ServiceAccumulator& acc, std::vector<uint32_t>& samples,
                         int64_t span_ms) {
  ServiceSummary s;
  s.service = name;
  s.requests = acc.requests;
  s.server_errors = acc.server_errors;
  s.client_errors = acc.client_errors;
  if (acc.requests == 0) return s;
  s.first_ts_ms = acc.first_ts_ms;
  s.last_ts_ms = acc.last_ts_ms;
  s.error_rate = static_cast<double>(acc.server_errors) / static_cast<double>(acc.requests);
  if (span_ms <= 0) span_ms = acc.last_ts_ms - acc.first_ts_ms;
  // A single instant still counts as one second of traffic.
  const double span_s = span_ms > 0 ? static_cast<double>(span_ms) / 1000.0 : 1.0;
  s.throughput_rps = static_cast<double>(acc.requests) / span_s;
  s.latency_min_ms = acc.latency_min_us / 1000.0;
  s.latency_max_ms = acc.latency_max_us / 1000.0;
  s.latency_mean_ms = static_cast<double>(acc.latency_sum_us) / static_cast<double>(acc.requests) / 1000.0;
  uint32_t p[3];
  percentiles_50_95_99(samples, p);
  s.latency_p50_ms = p[0] / 1000.0;
  s.latency_p95_ms = p[1] / 1000.0;
  s.latency_p99_ms = p[2] / 1000.0;
  return s;
}

}  // namespace lae
