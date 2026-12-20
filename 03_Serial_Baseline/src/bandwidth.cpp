// =====================================================================
// bandwidth.cpp - single-core memory bandwidth (STREAM-like "triad")
// a[i] = b[i] + s * c[i] on arrays much larger than the cache.
// Used in A1.4 to decide whether the stencil is memory-bound.
// Build: make bandwidth     Run: ./bandwidth
// =====================================================================
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <vector>

int main() {
    const size_t N = 16u * 1024u * 1024u;          // 16 M doubles = 128 MB per array
    std::vector<double> a(N, 0.0), b(N, 1.0), c(N, 2.0);
    const double s = 3.0;
    double best = 1e300;
    for (int rep = 0; rep < 6; ++rep) {
        const auto t0 = std::chrono::steady_clock::now();
        for (size_t i = 0; i < N; ++i) a[i] = b[i] + s * c[i];
        const auto t1 = std::chrono::steady_clock::now();
        const double t = std::chrono::duration<double>(t1 - t0).count();
        if (rep > 0) best = std::min(best, t);      // rep 0 = warm-up (page faults)
    }
    // triad moves 3 x 8 bytes per element (+8 write-allocate on most CPUs)
    const double gbs_3 = 24.0 * N / best / 1e9;
    const double gbs_4 = 32.0 * N / best / 1e9;
    std::printf("BANDWIDTH triad_best_s=%.6f gbs_counting_3_streams=%.2f gbs_with_write_allocate=%.2f check=%.1f\n",
                best, gbs_3, gbs_4, a[N / 2]);
    return 0;
}
