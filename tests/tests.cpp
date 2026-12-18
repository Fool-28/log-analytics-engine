// Self-contained unit and integration tests (no external framework).
#include <unistd.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <functional>
#include <iostream>
#include <random>
#include <string>
#include <vector>

#include "lae/chunk_reader.hpp"
#include "lae/engine.hpp"
#include "lae/parser.hpp"
#include "lae/stats.hpp"
#include "lae/timestamp.hpp"

namespace {

int g_failures = 0;
int g_checks = 0;

#define CHECK(cond)                                                              \
  do {                                                                           \
    ++g_checks;                                                                  \
    if (!(cond)) {                                                               \
      ++g_failures;                                                              \
      std::cerr << __FILE__ << ":" << __LINE__ << ": CHECK failed: " #cond "\n"; \
    }                                                                            \
  } while (0)

#define CHECK_EQ(a, b)                                                                                    \
  do {                                                                                                    \
    ++g_checks;                                                                                           \
    const auto va = (a);                                                                                  \
    const auto vb = (b);                                                                                  \
    if (!(va == vb)) {                                                                                    \
      ++g_failures;                                                                                       \
      std::cerr << __FILE__ << ":" << __LINE__ << ": CHECK_EQ failed: " #a " == " #b " (" << va << " vs " \
                << vb << ")\n";                                                                           \
    }                                                                                                     \
  } while (0)

#define CHECK_NEAR(a, b, eps) CHECK(std::fabs((a) - (b)) <= (eps))

std::string temp_path(const std::string& tag) {
  const char* dir = std::getenv("TMPDIR");
  return std::string(dir ? dir : "/tmp") + "/lae_test_" + tag + "_" + std::to_string(::getpid()) + ".log";
}

void write_file(const std::string& path, const std::string& content) {
  std::ofstream(path, std::ios::binary) << content;
}

void test_timestamp() {
  CHECK_EQ(*lae::parse_iso8601_ms("1970-01-01T00:00:00Z"), 0);
  CHECK_EQ(*lae::parse_iso8601_ms("1970-01-01T00:00:01.5Z"), 1500);
  CHECK_EQ(*lae::parse_iso8601_ms("2026-10-17T05:15:36.123Z"), 1792214136123LL);
  CHECK_EQ(*lae::parse_iso8601_ms("2026-10-17T05:15:36.123456Z"), 1792214136123LL);
  CHECK_EQ(*lae::parse_iso8601_ms("2026-10-17T05:15:36"), 1792214136000LL);
  CHECK_EQ(*lae::parse_iso8601_ms("2026-10-17T10:45:36+05:30"), 1792214136000LL);
  CHECK_EQ(*lae::parse_iso8601_ms("2026-10-17T00:15:36-05:00"), 1792214136000LL);
  CHECK_EQ(*lae::parse_iso8601_ms("2024-02-29T00:00:00Z"), 1709164800000LL);
  CHECK(!lae::parse_iso8601_ms("2023-02-29T00:00:00Z"));
  CHECK(!lae::parse_iso8601_ms("2026-13-01T00:00:00Z"));
  CHECK(!lae::parse_iso8601_ms("2026-10-17 05:15:36Z"));
  CHECK(!lae::parse_iso8601_ms("2026-10-17T05:15:36Zjunk"));
  CHECK(!lae::parse_iso8601_ms("2026-10-17T05:15"));
  CHECK(!lae::parse_iso8601_ms("2026-10-17T05:15:36."));
  CHECK_EQ(lae::format_iso8601_ms(1792214136123LL), std::string("2026-10-17T05:15:36.123Z"));
  // Round trip across a range of dates.
  std::mt19937_64 rng(1);
  for (int i = 0; i < 1000; ++i) {
    const int64_t t = static_cast<int64_t>(rng() % 4102444800000ULL);  // 1970..2100
    CHECK_EQ(*lae::parse_iso8601_ms(lae::format_iso8601_ms(t)), t);
  }
}

void test_parser() {
  lae::LogRecord r;
  CHECK(lae::parse_line("2026-10-17T05:15:36.123Z checkout 200 12.5", r));
  CHECK_EQ(r.timestamp_ms, 1792214136123LL);
  CHECK(r.service == "checkout");
  CHECK_EQ(r.status, 200);
  CHECK_EQ(r.latency_us, 12500u);

  CHECK(lae::parse_line("2026-10-17T05:15:36Z  auth\t503   7\r", r));
  CHECK(r.service == "auth");
  CHECK_EQ(r.status, 503);
  CHECK_EQ(r.latency_us, 7000u);

  CHECK(lae::parse_line("2026-10-17T05:15:36Z a 200 0.0019", r));
  CHECK_EQ(r.latency_us, 1u);  // truncated to microseconds

  CHECK(!lae::parse_line("", r));
  CHECK(!lae::parse_line("2026-10-17T05:15:36Z checkout 200", r));        // missing latency
  CHECK(!lae::parse_line("2026-10-17T05:15:36Z checkout 2000 1", r));     // bad status
  CHECK(!lae::parse_line("2026-10-17T05:15:36Z checkout 099 1", r));      // bad status
  CHECK(!lae::parse_line("2026-10-17T05:15:36Z checkout 200 -1", r));     // negative latency
  CHECK(!lae::parse_line("2026-10-17T05:15:36Z checkout 200 1ms", r));    // unit suffix
  CHECK(!lae::parse_line("2026-10-17T05:15:36Z checkout 200 1 extra", r));
  CHECK(!lae::parse_line("yesterday checkout 200 1", r));
}

void test_percentiles() {
  std::vector<uint32_t> v;
  for (uint32_t i = 1; i <= 100; ++i) v.push_back(i);
  std::shuffle(v.begin(), v.end(), std::mt19937(3));
  uint32_t p[3];
  lae::percentiles_50_95_99(v, p);
  CHECK_EQ(p[0], 50u);
  CHECK_EQ(p[1], 95u);
  CHECK_EQ(p[2], 99u);

  std::vector<uint32_t> one = {42};
  lae::percentiles_50_95_99(one, p);
  CHECK_EQ(p[0], 42u);
  CHECK_EQ(p[2], 42u);

  // Compare against a full sort on random data.
  std::mt19937 rng(7);
  for (int trial = 0; trial < 50; ++trial) {
    std::vector<uint32_t> x(1 + rng() % 5000);
    for (auto& e : x) e = rng() % 100000;
    std::vector<uint32_t> sorted = x;
    std::sort(sorted.begin(), sorted.end());
    auto nr = [&](double q) { return sorted[static_cast<size_t>(std::ceil(q / 100 * sorted.size())) - 1]; };
    lae::percentiles_50_95_99(x, p);
    CHECK_EQ(p[0], nr(50));
    CHECK_EQ(p[1], nr(95));
    CHECK_EQ(p[2], nr(99));
  }
}

void test_sample_buffer() {
  const size_t B = lae::SampleBuffer::kBlockSize;
  for (size_t na : {size_t{0}, size_t{1}, B - 1, B, B + 7, 3 * B}) {
    for (size_t nb : {size_t{0}, size_t{5}, B, 2 * B + 3}) {
      lae::SampleBuffer a, b;
      std::vector<uint32_t> expect;
      for (size_t i = 0; i < na; ++i) {
        a.push_back(static_cast<uint32_t>(i));
        expect.push_back(static_cast<uint32_t>(i));
      }
      for (size_t i = 0; i < nb; ++i) {
        b.push_back(static_cast<uint32_t>(1000000 + i));
        expect.push_back(static_cast<uint32_t>(1000000 + i));
      }
      a.append(std::move(b));
      CHECK_EQ(a.size(), na + nb);
      CHECK_EQ(b.size(), size_t{0});
      a.push_back(7);  // still appendable after a merge
      expect.push_back(7);
      std::vector<uint32_t> got(a.size());
      a.copy_to(got.data());
      std::sort(got.begin(), got.end());
      std::sort(expect.begin(), expect.end());
      CHECK(got == expect);
    }
  }
}

void test_parallel_percentiles() {
  std::mt19937 rng(9);
  for (int trial = 0; trial < 30; ++trial) {
    // Several buffers of random sizes; values span the full 32-bit range on
    // some trials and cluster in one high-16-bit bucket on others.
    std::vector<lae::SampleBuffer> bufs(1 + rng() % 5);
    std::vector<uint32_t> all;
    const bool narrow = trial % 3 == 0;
    for (auto& b : bufs) {
      const size_t n = rng() % 40000;
      for (size_t i = 0; i < n; ++i) {
        const uint32_t v = narrow ? 0x00050000u + rng() % 300 : static_cast<uint32_t>(rng());
        b.push_back(v);
        all.push_back(v);
      }
    }
    if (all.empty()) continue;
    std::vector<const lae::SampleBuffer*> ptrs;
    for (const auto& b : bufs) ptrs.push_back(&b);
    uint32_t expect[3], got[3];
    lae::percentiles_50_95_99(all, expect);
    for (unsigned t : {1u, 2u, 4u}) {
      lae::percentiles_50_95_99_parallel(ptrs, t, got);
      CHECK_EQ(got[0], expect[0]);
      CHECK_EQ(got[1], expect[1]);
      CHECK_EQ(got[2], expect[2]);
    }
  }
}

// Every line must be read exactly once no matter where range boundaries fall.
void test_chunk_reader_ranges() {
  std::string content;
  std::mt19937 rng(11);
  std::vector<std::string> expected;
  for (int i = 0; i < 500; ++i) {
    std::string line(rng() % 40, 'x');
    line += std::to_string(i);
    expected.push_back(line);
    content += line + "\n";
  }
  content += "\n\nlast-no-newline";
  expected.push_back("");
  expected.push_back("");
  expected.push_back("last-no-newline");
  const std::string path = temp_path("ranges");
  write_file(path, content);
  const uint64_t size = content.size();
  for (unsigned parts : {1u, 2u, 3u, 7u, 64u, 1000u}) {
    for (size_t buf : {size_t{1} << 12, size_t{1} << 20}) {
      std::vector<std::string> got;
      for (unsigned i = 0; i < parts; ++i) {
        lae::ChunkReader r(path, size * i / parts, size * (i + 1) / parts, buf);
        std::string_view line;
        while (r.next_line(line)) got.emplace_back(line);
      }
      CHECK(got == expected);
    }
  }
  // A line longer than the buffer must still come back whole.
  const std::string longline(20000, 'y');
  write_file(path, "a\n" + longline + "\nb\n");
  lae::ChunkReader r(path, 0, lae::file_size(path), 4096);
  std::string_view line;
  std::vector<std::string> got;
  while (r.next_line(line)) got.emplace_back(line);
  CHECK(got == (std::vector<std::string>{"a", longline, "b"}));
  std::remove(path.c_str());
}

const char* kSmallLog =
    "2026-10-17T00:00:00.000Z api 200 10\n"
    "2026-10-17T00:00:01.000Z api 200 20\n"
    "2026-10-17T00:00:02.000Z api 500 30\n"
    "2026-10-17T00:00:03.000Z api 404 40\n"
    "2026-10-17T00:00:04.000Z db 200 1.5\n"
    "not a log line\n"
    "2026-10-17T00:00:05.000Z db 503 2.5\n"
    "\n"
    "2026-10-17T00:00:10.000Z api 200 50\n";

void test_engine_small() {
  const std::string path = temp_path("small");
  write_file(path, kSmallLog);
  lae::EngineOptions o;
  const auto r = lae::analyze_file(path, o);
  CHECK_EQ(r.lines, 8u);
  CHECK_EQ(r.malformed, 1u);
  CHECK_EQ(r.services.size(), size_t{2});
  const auto& api = r.services[0];
  CHECK(api.service == "api");
  CHECK_EQ(api.requests, 5u);
  CHECK_EQ(api.server_errors, 1u);
  CHECK_EQ(api.client_errors, 1u);
  CHECK_NEAR(api.error_rate, 0.2, 1e-12);
  CHECK_NEAR(api.latency_mean_ms, 30.0, 1e-9);
  CHECK_NEAR(api.latency_p50_ms, 30.0, 1e-9);
  CHECK_NEAR(api.latency_p99_ms, 50.0, 1e-9);
  CHECK_NEAR(api.throughput_rps, 0.5, 1e-9);  // 5 requests over 10 s
  const auto& db = r.services[1];
  CHECK(db.service == "db");
  CHECK_EQ(db.requests, 2u);
  CHECK_NEAR(db.latency_min_ms, 1.5, 1e-9);
  CHECK_NEAR(db.latency_max_ms, 2.5, 1e-9);
  CHECK_EQ(r.overall.requests, 7u);
  CHECK_EQ(r.overall.server_errors, 2u);

  // Time window [00:00:01, 00:00:05): api x3, db x1.
  o.from_ms = lae::parse_iso8601_ms("2026-10-17T00:00:01Z");
  o.to_ms = lae::parse_iso8601_ms("2026-10-17T00:00:05Z");
  const auto w = lae::analyze_file(path, o);
  CHECK_EQ(w.overall.requests, 4u);
  CHECK_EQ(w.filtered_out, 3u);
  CHECK_EQ(w.services[0].requests, 3u);
  CHECK_NEAR(w.services[0].throughput_rps, 0.75, 1e-9);  // 3 requests over the 4 s window
  CHECK_EQ(w.services[1].requests, 1u);
  std::remove(path.c_str());
}

bool same(const lae::ServiceSummary& a, const lae::ServiceSummary& b) {
  return a.service == b.service && a.requests == b.requests && a.server_errors == b.server_errors &&
         a.client_errors == b.client_errors && a.first_ts_ms == b.first_ts_ms && a.last_ts_ms == b.last_ts_ms &&
         a.latency_min_ms == b.latency_min_ms && a.latency_max_ms == b.latency_max_ms &&
         a.latency_p50_ms == b.latency_p50_ms && a.latency_p95_ms == b.latency_p95_ms &&
         a.latency_p99_ms == b.latency_p99_ms && std::fabs(a.latency_mean_ms - b.latency_mean_ms) < 1e-9;
}

// Multithreaded and shared-mutex runs must produce exactly the
// single-threaded answer.
void test_engine_thread_equivalence() {
  const std::string path = temp_path("equiv");
  {
    std::ofstream f(path);
    std::mt19937 rng(5);
    const char* svcs[] = {"a", "bb", "ccc", "dddd", "e"};
    const int st[] = {200, 200, 200, 201, 404, 500, 503};
    int64_t t = *lae::parse_iso8601_ms("2026-10-17T00:00:00Z");
    for (int i = 0; i < 300000; ++i) {
      t += rng() % 7;
      if (rng() % 1000 == 0) {
        f << "garbage line\n";
        continue;
      }
      f << lae::format_iso8601_ms(t) << ' ' << svcs[rng() % 5] << ' ' << st[rng() % 7] << ' ' << (rng() % 100000) / 100.0
        << '\n';
    }
  }
  lae::EngineOptions o;
  o.threads = 1;
  const auto base = lae::analyze_file(path, o);
  CHECK(base.lines == 300000u);
  for (unsigned t : {2u, 3u, 4u, 8u, 16u}) {
    for (auto agg : {lae::Aggregation::PerThread, lae::Aggregation::SharedMutex}) {
      o.threads = t;
      o.aggregation = agg;
      o.buffer_size = 4096 * t;  // also vary buffer size
      const auto r = lae::analyze_file(path, o);
      CHECK_EQ(r.threads_used, t);
      CHECK_EQ(r.lines, base.lines);
      CHECK_EQ(r.malformed, base.malformed);
      CHECK_EQ(r.services.size(), base.services.size());
      bool all_same = same(r.overall, base.overall);
      for (size_t i = 0; i < r.services.size() && i < base.services.size(); ++i)
        all_same = all_same && same(r.services[i], base.services[i]);
      CHECK(all_same);
    }
  }
  std::remove(path.c_str());
}

void test_engine_edge_files() {
  const std::string path = temp_path("edge");
  write_file(path, "");
  lae::EngineOptions o;
  o.threads = 4;
  auto r = lae::analyze_file(path, o);
  CHECK_EQ(r.lines, 0u);
  CHECK_EQ(r.overall.requests, 0u);
  write_file(path, "2026-10-17T00:00:00Z only 200 5");  // no trailing newline
  r = lae::analyze_file(path, o);
  CHECK_EQ(r.overall.requests, 1u);
  CHECK_NEAR(r.overall.throughput_rps, 1.0, 1e-9);
  std::remove(path.c_str());
  bool threw = false;
  try {
    lae::analyze_file(path, o);
  } catch (const std::exception&) {
    threw = true;
  }
  CHECK(threw);
}

}  // namespace

int main() {
  const std::vector<std::pair<const char*, std::function<void()>>> tests = {
      {"timestamp", test_timestamp},
      {"parser", test_parser},
      {"percentiles", test_percentiles},
      {"sample_buffer", test_sample_buffer},
      {"parallel_percentiles", test_parallel_percentiles},
      {"chunk_reader_ranges", test_chunk_reader_ranges},
      {"engine_small", test_engine_small},
      {"engine_thread_equivalence", test_engine_thread_equivalence},
      {"engine_edge_files", test_engine_edge_files},
  };
  for (const auto& [name, fn] : tests) {
    const int before = g_failures;
    fn();
    std::cout << (g_failures == before ? "[ OK ] " : "[FAIL] ") << name << "\n";
  }
  std::cout << g_checks << " checks, " << g_failures << " failures\n";
  return g_failures ? 1 : 0;
}
