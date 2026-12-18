# Log Analytics Engine

[![CI](https://github.com/Fool-28/log-analytics-engine/actions/workflows/ci.yml/badge.svg)](https://github.com/Fool-28/log-analytics-engine/actions/workflows/ci.yml)
[![License](https://img.shields.io/github/license/Fool-28/log-analytics-engine)](LICENSE)
[![C++17](https://img.shields.io/badge/c%2B%2B-17-blue)](https://en.cppreference.com/w/cpp/17)
[![Linux](https://img.shields.io/badge/os-Linux%20|%20WSL-yellow)](.)

A high-performance C++17 tool that reads large request log files and reports,
per service: **request count, error rate, throughput, and latency percentiles**
(p50 / p95 / p99). It splits the file across several threads with per-thread
aggregation to scale nearly linearly with cores.

```
processing: 0.260 s total (scan 0.213, merge 0.000, stats 0.046)  38.48 M lines/s
```

## Quick demo

```bash
# Generate 1M log lines → analyze → run tests
./build/loggen -n 1000000 -o logs.log
./build/lae logs.log
./build/lae_tests        # 1623 checks, 0 failures

# Compare per-thread vs shared-mutex aggregation
./build/lae -t 4 logs.log              # default:  per-thread (fast)
./build/lae --shared -t 4 logs.log     # baseline: shared mutex (slow)
```

## 1. Requirements

* Linux (or **WSL** on Windows; macOS untested)
* `g++` / `clang++` with C++17 (GCC 9+)
* CMake 3.14+

```bash
sudo apt update
sudo apt install -y build-essential cmake
```

## 2. Build

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
```

This produces four binaries:

| program     | what it does                                              |
|-------------|-----------------------------------------------------------|
| `lae`       | the log analyzer                                          |
| `loggen`    | creates a fake log file for testing / benchmarking        |
| `lae_bench` | measures speedup across thread counts                     |
| `lae_tests` | runs the test suite (1623 checks)                         |

Verify the build:

```bash
ctest --test-dir build --output-on-failure
```

## 3. Generate a test log

```bash
./build/loggen -n 1000000 -o logs.log
```

Writes 1 million lines (~41 MB) to `logs.log`. Use `-n 10000000` for a
410 MB, 10 million line file.

Each line:
```
2026-10-17T00:00:00.000Z auth 200 68.414
```

## 4. Run the analyzer

```bash
./build/lae logs.log
```

Options:

| flag | effect |
|------|--------|
| `-t N` | use N threads (default: all cores) |
| `--from TS` / `--to TS` | time-window filter |
| `--shared` | use shared-mutex aggregation (baseline) |
| `--json` | JSON output instead of table |
| `--buffer KiB` | per-thread read buffer size |

Example output (1M lines, 4 threads):

```
service                requests       5xx      err%       4xx        req/s    min_ms   mean_ms    p50_ms    p95_ms    p99_ms     max_ms
auth                     368313     13975    3.794%      7404        736.4     4.065   124.954    94.663   316.458   555.774   5896.608
checkout                 183649       974    0.530%      3679        367.2     0.419    29.661    20.697    83.477   149.632   1014.743
...
ALL                     1000000     25979    2.598%     20114       1999.5     0.419    86.768    59.979   250.465   462.221   5896.608

processing: 0.260 s total (scan 0.213, merge 0.000, stats 0.046)  38.48 M lines/s
```

`5xx` = errors; `4xx` = client errors (shown separately).

## 5. Benchmark

```bash
# Quick comparison
./build/lae_bench --threads 1,2,4 logs.log

# Full suite (generates ~3 GB of logs)
scripts/run_benchmarks.sh
```

### Measured results (4-vCPU machine, 10M lines)

| threads | time | lines/s | speedup |
|--------:|-----:|--------:|--------:|
| 1 | 1.004 s | 9.96 M/s | 1.00× |
| 2 | 0.496 s | 20.14 M/s | 2.02× |
| **4** | **0.260 s** | **38.48 M/s** | **3.86×** |
| 8 | 0.285 s | 35.08 M/s | 3.52× |

4 threads is the sweet spot on a 4-core machine — 8 threads is slower due to
oversubscription. Full results in [`bench/results/`](bench/results).

### Per-thread vs shared-mutex (10M lines, 4 threads)

| mode | time | lines/s |
|------|-----:|--------:|
| per-thread | **0.260 s** | **38.48 M/s** |
| shared-mutex | ~2.2 s | ~4.5 M/s |

The shared-mutex version is ~8× slower — each line acquires a lock, turning
parallelism into serialization. This is the baseline that motivated the
per-thread aggregation design.

## Project layout

```
src/        engine (reader, parser, statistics, threading, output)
include/    public headers
tools/      loggen — synthetic log generator
bench/      benchmark harness + saved results
tests/      unit & integration tests (1623 checks)
scripts/    run_benchmarks.sh
docs/
├── DETAILS.md         design notes, bottlenecks, methodology
└── INTERVIEW_PREP.md  interview Q&A for resume defense
```

## Further reading

- [docs/DETAILS.md](docs/DETAILS.md) — full design rationale, benchmark
  methodology, and analysis of every bottleneck found and fixed
- [docs/INTERVIEW_PREP.md](docs/INTERVIEW_PREP.md) — answers to the deep-dive
  questions interviewers ask about this project
