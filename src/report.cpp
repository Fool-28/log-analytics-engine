#include "lae/report.hpp"

#include <cstdarg>
#include <cstdio>
#include <string>

#include "lae/timestamp.hpp"

namespace lae {
namespace {

std::string fmt(const char* f, ...) __attribute__((format(printf, 1, 2)));
std::string fmt(const char* f, ...) {
  char buf[512];
  va_list ap;
  va_start(ap, f);
  std::vsnprintf(buf, sizeof buf, f, ap);
  va_end(ap);
  return buf;
}

std::string row(const ServiceSummary& s) {
  return fmt("%-18s %12llu %9llu %8.3f%% %9llu %12.1f %9.3f %9.3f %9.3f %9.3f %9.3f %10.3f\n", s.service.c_str(),
             static_cast<unsigned long long>(s.requests), static_cast<unsigned long long>(s.server_errors),
             s.error_rate * 100.0, static_cast<unsigned long long>(s.client_errors), s.throughput_rps,
             s.latency_min_ms, s.latency_mean_ms, s.latency_p50_ms, s.latency_p95_ms, s.latency_p99_ms,
             s.latency_max_ms);
}

std::string json_escape(const std::string& s) {
  std::string o;
  for (char c : s) {
    if (c == '"' || c == '\\') {
      o += '\\';
      o += c;
    } else if (static_cast<unsigned char>(c) < 0x20) {
      o += fmt("\\u%04x", c);
    } else {
      o += c;
    }
  }
  return o;
}

std::string json_service(const ServiceSummary& s) {
  return fmt(
      "{\"service\":\"%s\",\"requests\":%llu,\"server_errors\":%llu,\"client_errors\":%llu,"
      "\"error_rate\":%.6f,\"throughput_rps\":%.3f,\"first\":\"%s\",\"last\":\"%s\","
      "\"latency_ms\":{\"min\":%.3f,\"mean\":%.3f,\"p50\":%.3f,\"p95\":%.3f,\"p99\":%.3f,\"max\":%.3f}}",
      json_escape(s.service).c_str(), static_cast<unsigned long long>(s.requests),
      static_cast<unsigned long long>(s.server_errors), static_cast<unsigned long long>(s.client_errors),
      s.error_rate, s.throughput_rps, s.requests ? format_iso8601_ms(s.first_ts_ms).c_str() : "",
      s.requests ? format_iso8601_ms(s.last_ts_ms).c_str() : "", s.latency_min_ms, s.latency_mean_ms,
      s.latency_p50_ms, s.latency_p95_ms, s.latency_p99_ms, s.latency_max_ms);
}

}  // namespace

void print_text_report(std::ostream& os, const AnalysisResult& r) {
  const double mb = static_cast<double>(r.bytes) / (1024.0 * 1024.0);
  os << fmt("lines: %llu  malformed: %llu  outside window: %llu  bytes: %.1f MiB  threads: %u  mode: %s\n",
            static_cast<unsigned long long>(r.lines), static_cast<unsigned long long>(r.malformed),
            static_cast<unsigned long long>(r.filtered_out), mb, r.threads_used,
            r.shared_mutex ? "shared-mutex" : "per-thread");
  if (r.overall.requests) {
    os << "time range: " << format_iso8601_ms(r.overall.first_ts_ms) << " .. "
       << format_iso8601_ms(r.overall.last_ts_ms) << "\n";
  }
  os << "\n"
     << fmt("%-18s %12s %9s %9s %9s %12s %9s %9s %9s %9s %9s %10s\n", "service", "requests", "5xx", "err%", "4xx",
            "req/s", "min_ms", "mean_ms", "p50_ms", "p95_ms", "p99_ms", "max_ms");
  for (const auto& s : r.services) os << row(s);
  os << row(r.overall);
  const double t = r.timings.total_seconds;
  os << "\n"
     << fmt("processing: %.3f s total (scan %.3f, merge %.3f, stats %.3f)  %.2f M lines/s  %.1f MiB/s\n", t,
            r.timings.scan_seconds, r.timings.merge_seconds, r.timings.stats_seconds,
            t > 0 ? static_cast<double>(r.lines) / t / 1e6 : 0.0, t > 0 ? mb / t : 0.0);
}

void print_json_report(std::ostream& os, const AnalysisResult& r) {
  os << "{\"lines\":" << r.lines << ",\"malformed\":" << r.malformed << ",\"filtered_out\":" << r.filtered_out
     << ",\"bytes\":" << r.bytes << ",\"threads\":" << r.threads_used << ",\"mode\":\""
     << (r.shared_mutex ? "shared-mutex" : "per-thread") << "\",\"services\":[";
  for (size_t i = 0; i < r.services.size(); ++i) os << (i ? "," : "") << json_service(r.services[i]);
  os << "],\"overall\":" << json_service(r.overall)
     << fmt(",\"timings\":{\"total_s\":%.6f,\"scan_s\":%.6f,\"merge_s\":%.6f,\"stats_s\":%.6f}}\n",
            r.timings.total_seconds, r.timings.scan_seconds, r.timings.merge_seconds, r.timings.stats_seconds);
}

}  // namespace lae
