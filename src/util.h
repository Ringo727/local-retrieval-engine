#pragma once

#include <chrono>
#include <cstdint>
#include <string>
#include <vector>

namespace lre {

// Wall-clock stopwatch based on a monotonic clock.
class Timer {
public:
    Timer() : start_(std::chrono::steady_clock::now()) {}
    void reset() { start_ = std::chrono::steady_clock::now(); }
    double seconds() const {
        return std::chrono::duration<double>(std::chrono::steady_clock::now() - start_).count();
    }
    double millis() const { return seconds() * 1000.0; }

private:
    std::chrono::steady_clock::time_point start_;
};

// Peak resident set size of this process so far, in bytes (0 if unavailable).
uint64_t peak_rss_bytes();

// page faults this process has taken so far (from getrusage). minor means the
// page was already in memory and just had to get mapped in, major means it
// actually had to be read from disk
struct PageFaults {
    uint64_t minor = 0;
    uint64_t major = 0;
};
PageFaults page_faults();

uint64_t file_size(const std::string& path);
// Total size of the regular files directly inside `dir`.
uint64_t dir_size(const std::string& dir);

// e.g. 1536 -> "1.5 KiB"
std::string human_bytes(uint64_t bytes);

// Nearest-rank percentile (p in [0, 100]) of `values`. Returns 0 if empty.
double percentile(std::vector<double> values, double p);

}  // namespace lre
