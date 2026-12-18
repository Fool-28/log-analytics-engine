// lae_bench: times the engine on existing log files across thread counts.
//
//   lae_bench [--threads 1,2,4,8] [--reps 5] [--shared] [--csv out.csv] FILE...
//
// Each configuration runs once untimed (to warm the page cache) and then
// `reps` timed runs; the median run is reported.
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

#include "lae/engine.hpp"

namespace {

struct Row {
  std::string file;
  std::string mode;
  unsigned threads;
  uint64_t lines;
  double mib;
  lae::EngineTimings t;
};

std::vector<unsigned> parse_list(const std::string& s) {
  std::vector<unsigned> v;
  std::stringstream ss(s);
  std::string item;
  while (std::getline(ss, item, ',')) v.push_back(static_cast<unsigned>(std::stoul(item)));
  return v;
}

Row run(const std::string& file, unsigned threads, lae::Aggregation agg, int reps) {
  lae::EngineOptions o;
  o.threads = threads;
  o.aggregation = agg;
  lae::analyze_file(file, o);  // warm-up
  std::vector<lae::AnalysisResult> runs;
  for (int i = 0; i < reps; ++i) runs.push_back(lae::analyze_file(file, o));
  std::sort(runs.begin(), runs.end(), [](const auto& a, const auto& b) {
    return a.timings.total_seconds < b.timings.total_seconds;
  });
  const auto& m = runs[runs.size() / 2];
  return {file, agg == lae::Aggregation::PerThread ? "per-thread" : "shared-mutex", m.threads_used, m.lines,
          static_cast<double>(m.bytes) / (1024.0 * 1024.0), m.timings};
}

}  // namespace

int main(int argc, char** argv) {
  std::vector<unsigned> threads = {1, 2, 4, 8};
  int reps = 5;
  bool shared = false;
  std::string csv;
  std::vector<std::string> files;
  for (int i = 1; i < argc; ++i) {
    const std::string a = argv[i];
    if (a == "--threads" && i + 1 < argc) threads = parse_list(argv[++i]);
    else if (a == "--reps" && i + 1 < argc) reps = std::max(1, std::atoi(argv[++i]));
    else if (a == "--shared") shared = true;
    else if (a == "--csv" && i + 1 < argc) csv = argv[++i];
    else files.push_back(a);
  }
  if (files.empty()) {
    std::cerr << "usage: lae_bench [--threads 1,2,4,8] [--reps N] [--shared] [--csv FILE] LOGFILE...\n";
    return 2;
  }

  std::vector<Row> rows;
  for (const auto& f : files) {
    double base = 0;
    std::printf("\n%s\n", f.c_str());
    std::printf("%-13s %7s %11s %9s %9s %9s %9s %10s %9s %8s\n", "mode", "threads", "lines", "MiB", "total_s",
                "scan_s", "merge_s", "stats_s", "Mlines/s", "speedup");
    std::vector<lae::Aggregation> modes = {lae::Aggregation::PerThread};
    if (shared) modes.push_back(lae::Aggregation::SharedMutex);
    for (auto mode : modes) {
      for (unsigned t : threads) {
        Row r = run(f, t, mode, reps);
        if (mode == lae::Aggregation::PerThread && t == 1) base = r.t.total_seconds;
        std::printf("%-13s %7u %11llu %9.1f %9.3f %9.3f %9.3f %10.3f %9.2f %7.2fx\n", r.mode.c_str(), r.threads,
                    static_cast<unsigned long long>(r.lines), r.mib, r.t.total_seconds, r.t.scan_seconds,
                    r.t.merge_seconds, r.t.stats_seconds, r.lines / r.t.total_seconds / 1e6,
                    base > 0 ? base / r.t.total_seconds : 1.0);
        std::fflush(stdout);
        rows.push_back(r);
      }
    }
  }
  if (!csv.empty()) {
    std::ofstream out(csv);
    out << "file,mode,threads,lines,mib,total_s,scan_s,merge_s,stats_s,mlines_per_s\n";
    for (const auto& r : rows) {
      out << r.file << ',' << r.mode << ',' << r.threads << ',' << r.lines << ',' << r.mib << ','
          << r.t.total_seconds << ',' << r.t.scan_seconds << ',' << r.t.merge_seconds << ','
          << r.t.stats_seconds << ',' << r.lines / r.t.total_seconds / 1e6 << '\n';
    }
  }
  return 0;
}
