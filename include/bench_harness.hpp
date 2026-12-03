#ifndef BENCH_HARNESS_HPP
#define BENCH_HARNESS_HPP

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <functional>
#include <string>
#include <unistd.h>
#include <vector>

#include <sys/resource.h>

namespace bench {

inline std::string target() {
  const char* t = std::getenv("BENCH_TARGET");
  return (t && *t) ? std::string(t) : std::string("unknown");
}

// BENCH_QUICK=1 shrinks configurations and repetitions for smoke tests.
inline bool quick() {
  const char* q = std::getenv("BENCH_QUICK");
  return q && *q && std::string(q) != "0";
}

inline int reps(int n) { return quick() ? std::max(2, n / 10) : n; }

// ru_maxrss is the process peak RSS, reported in KB on Linux.
inline long peak_rss_kb() {
  struct rusage ru{};
  getrusage(RUSAGE_SELF, &ru);
  return ru.ru_maxrss;
}

// Instantaneous resident set size from /proc/self/statm (second field is
// resident pages). Unlike peak_rss_kb this reflects the footprint at call time.
inline long current_rss_kb() {
  std::ifstream statm("/proc/self/statm");
  long total_pages = 0, resident_pages = 0;
  if (statm >> total_pages >> resident_pages) {
    return resident_pages * (sysconf(_SC_PAGESIZE) / 1024);
  }
  return -1;
}

struct TimeStats {
  double mean_ms = 0, median_ms = 0, min_ms = 0, max_ms = 0, stddev_ms = 0;
  double cpu_user_ms = 0, cpu_sys_ms = 0;
  int repeats = 0;
};

inline double timeval_ms(const struct timeval& tv) {
  return tv.tv_sec * 1000.0 + tv.tv_usec / 1000.0;
}

inline TimeStats measure(const std::function<void()>& fn, int repeats = 20,
                         int warmup = 3) {
  using clk = std::chrono::steady_clock;
  repeats = reps(repeats);
  if (quick()) warmup = std::min(warmup, 1);
  for (int i = 0; i < warmup; ++i) fn();

  struct rusage ru0{};
  getrusage(RUSAGE_SELF, &ru0);

  std::vector<double> ms;
  ms.reserve(repeats);
  for (int i = 0; i < repeats; ++i) {
    auto t0 = clk::now();
    fn();
    auto t1 = clk::now();
    ms.push_back(std::chrono::duration<double, std::milli>(t1 - t0).count());
  }

  struct rusage ru1{};
  getrusage(RUSAGE_SELF, &ru1);
  std::sort(ms.begin(), ms.end());

  TimeStats s;
  s.repeats = repeats;
  s.min_ms = ms.front();
  s.max_ms = ms.back();
  s.median_ms = ms[ms.size() / 2];
  double sum = 0;
  for (double v : ms) sum += v;
  s.mean_ms = sum / ms.size();
  double acc = 0;
  for (double v : ms) acc += (v - s.mean_ms) * (v - s.mean_ms);
  s.stddev_ms = std::sqrt(acc / ms.size());
  s.cpu_user_ms = (timeval_ms(ru1.ru_utime) - timeval_ms(ru0.ru_utime)) / repeats;
  s.cpu_sys_ms = (timeval_ms(ru1.ru_stime) - timeval_ms(ru0.ru_stime)) / repeats;
  return s;
}

class CsvWriter {
 public:
  explicit CsvWriter(const std::string& path) : out_(path) {
    out_ << "target,scheme,ring_dim,mult_depth,scale_bits,batch_slots,"
            "operation,mean_ms,median_ms,min_ms,max_ms,stddev_ms,"
            "cpu_user_ms,cpu_sys_ms,repeats,peak_rss_kb,current_rss_kb,"
            "artifact_bytes\n";
  }
  void row(const std::string& scheme, uint32_t ring_dim, uint32_t mult_depth,
           uint32_t scale_bits, uint32_t batch_slots, const std::string& op,
           const TimeStats& ts, long artifact_bytes = -1) {
    out_ << target() << ',' << scheme << ',' << ring_dim << ',' << mult_depth
         << ',' << scale_bits << ',' << batch_slots << ',' << op << ','
         << ts.mean_ms << ',' << ts.median_ms << ',' << ts.min_ms << ','
         << ts.max_ms << ',' << ts.stddev_ms << ',' << ts.cpu_user_ms << ','
         << ts.cpu_sys_ms << ',' << ts.repeats << ',' << peak_rss_kb() << ','
         << current_rss_kb() << ',' << artifact_bytes << '\n';
    out_.flush();
  }

 private:
  std::ofstream out_;
};

}  // namespace bench

#endif  // BENCH_HARNESS_HPP
