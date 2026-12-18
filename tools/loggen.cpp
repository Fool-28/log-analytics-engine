// loggen: writes synthetic request logs in the engine's input format.
//
// Each service gets its own log-normal latency distribution and error rate,
// and timestamps advance at a steady average rate with random jitter.
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <iostream>
#include <random>
#include <string>
#include <vector>

#include "lae/timestamp.hpp"

namespace {

struct Service {
  std::string name;
  double median_ms;
  double sigma;
  double error_rate;  // probability of a 5xx
};

void usage(const char* argv0) {
  std::cerr << "usage: " << argv0
            << " -n LINES -o FILE [options]\n"
               "  -n, --lines N        number of lines to write\n"
               "  -o, --out FILE       output path ('-' for stdout)\n"
               "  -s, --services N     number of services (default 8)\n"
               "      --rps N          average requests per second of log time (default 2000)\n"
               "      --start TS       first timestamp (default 2026-10-17T00:00:00Z)\n"
               "      --malformed P    fraction of deliberately malformed lines (default 0)\n"
               "      --seed N         RNG seed (default 42)\n";
}

}  // namespace

int main(int argc, char** argv) {
  uint64_t lines = 0;
  std::string out;
  int nservices = 8;
  double rps = 2000;
  double malformed = 0;
  uint64_t seed = 42;
  int64_t start_ms = *lae::parse_iso8601_ms("2026-10-17T00:00:00Z");
  for (int i = 1; i < argc; ++i) {
    const std::string a = argv[i];
    auto value = [&]() -> const char* {
      if (i + 1 >= argc) {
        usage(argv[0]);
        std::exit(2);
      }
      return argv[++i];
    };
    if (a == "-n" || a == "--lines") lines = std::strtoull(value(), nullptr, 10);
    else if (a == "-o" || a == "--out") out = value();
    else if (a == "-s" || a == "--services") nservices = std::atoi(value());
    else if (a == "--rps") rps = std::atof(value());
    else if (a == "--malformed") malformed = std::atof(value());
    else if (a == "--seed") seed = std::strtoull(value(), nullptr, 10);
    else if (a == "--start") {
      const auto t = lae::parse_iso8601_ms(value());
      if (!t) {
        std::cerr << "invalid --start\n";
        return 2;
      }
      start_ms = *t;
    } else {
      usage(argv[0]);
      return a == "-h" || a == "--help" ? 0 : 2;
    }
  }
  if (lines == 0 || out.empty() || nservices < 1 || rps <= 0) {
    usage(argv[0]);
    return 2;
  }

  static const char* kNames[] = {"auth", "checkout", "search", "catalog", "payments", "inventory",
                                 "users", "orders", "shipping", "reviews", "cart", "gateway"};
  std::mt19937_64 rng(seed);
  std::vector<Service> services;
  std::uniform_real_distribution<double> median_d(5.0, 120.0), sigma_d(0.3, 0.9), err_d(0.001, 0.05);
  for (int i = 0; i < nservices; ++i) {
    std::string name = kNames[i % 12];
    if (i >= 12) name += "-" + std::to_string(i / 12);
    services.push_back({name, median_d(rng), sigma_d(rng), err_d(rng)});
  }

  FILE* f = out == "-" ? stdout : std::fopen(out.c_str(), "w");
  if (!f) {
    std::perror("fopen");
    return 1;
  }
  static char iobuf[1 << 20];
  std::setvbuf(f, iobuf, _IOFBF, sizeof iobuf);

  // Skewed traffic: service i gets weight 1/(i+1).
  std::vector<double> weights;
  for (int i = 0; i < nservices; ++i) weights.push_back(1.0 / (i + 1));
  std::discrete_distribution<int> pick(weights.begin(), weights.end());
  std::exponential_distribution<double> gap_ms(rps / 1000.0);
  std::normal_distribution<double> normal(0.0, 1.0);
  std::uniform_real_distribution<double> u01(0.0, 1.0);
  static const int kOk[] = {200, 200, 200, 200, 201, 204, 304};
  static const int k4xx[] = {400, 401, 403, 404, 404, 429};
  static const int k5xx[] = {500, 502, 503, 503, 504};

  double t = static_cast<double>(start_ms);
  for (uint64_t n = 0; n < lines; ++n) {
    t += gap_ms(rng);
    const Service& s = services[pick(rng)];
    if (malformed > 0 && u01(rng) < malformed) {
      std::fprintf(f, "%s %s garbage\n", lae::format_iso8601_ms(static_cast<int64_t>(t)).c_str(), s.name.c_str());
      continue;
    }
    int status;
    const double r = u01(rng);
    if (r < s.error_rate) status = k5xx[rng() % 5];
    else if (r < s.error_rate + 0.02) status = k4xx[rng() % 6];
    else status = kOk[rng() % 7];
    double lat = s.median_ms * std::exp(s.sigma * normal(rng));
    if (status >= 500) lat *= 3;  // errors tend to be slow (timeouts)
    std::fprintf(f, "%s %s %d %.3f\n", lae::format_iso8601_ms(static_cast<int64_t>(t)).c_str(), s.name.c_str(),
                 status, lat);
  }
  if (f != stdout) std::fclose(f);
  return 0;
}
