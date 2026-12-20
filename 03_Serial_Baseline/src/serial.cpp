// =====================================================================
// serial.cpp  -  SmogCast serial baseline (reference for Phase 2)
//
// Build : g++ -O2 -std=c++17 -o serial src/serial.cpp src/forecast.cpp src/model.cpp
// Run   : ./serial --tier S --members 16 --seed 2026 --out out_S
// Table : ./serial --work-table
// =====================================================================
#include "smogcast.h"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <sys/stat.h>

#ifdef _WIN32
#include <direct.h>
static void make_dir(const std::string& d) { _mkdir(d.c_str()); }
#else
static void make_dir(const std::string& d) { mkdir(d.c_str(), 0755); }
#endif

using namespace smog;

static void usage() {
    std::printf(
        "Usage: serial [--tier S|M|L|XL] [--members N] [--seed X] [--hours H]\n"
        "              [--out DIR] [--quiet] [--work-table]\n"
        "  --tier       grid tier (default S)\n"
        "  --members    ensemble members (default 16)\n"
        "  --seed       ensemble seed (default 2026)\n"
        "  --hours      simulated hours, 1..48 (default 48; <48 for quick tests)\n"
        "  --out        output folder (default out_<tier>)\n"
        "  --work-table print the work table for all tiers and exit\n");
}

static void print_work_table() {
    std::printf("%-4s %8s %11s %9s %8s %9s %9s %14s %10s\n",
                "Tier", "dx(m)", "grid", "dt_max(s)", "steps/h", "dt(s)",
                "steps48h", "updates/member", "field(MB)");
    for (const char* name : {"S", "M", "L", "XL"}) {
        const Tier tr = tier_from_name(name);
        const TimeStep ts = compute_timestep(tr.dx);
        const double cells = static_cast<double>(tr.n) * tr.n;
        std::printf("%-4s %8.0f %5dx%-5d %9.3f %8d %9.3f %9lld %14.3e %10.2f\n",
                    name, tr.dx, tr.n, tr.n, ts.dt_max, ts.steps_per_hour, ts.dt,
                    ts.total_steps, cells * ts.total_steps, cells * 8.0 / 1.0e6);
    }
}

static void write_outputs(const Results& R, const Config& cfg, const std::string& dir) {
    make_dir(dir);
    const char* names[N_DISTRICTS] = {"D1", "D2", "D3", "D4", "D5", "D6", "D7", "D8", "D9"};

    // 1) hourly district statistics (R5)
    FILE* f = std::fopen((dir + "/district_stats.csv").c_str(), "w");
    if (!f) { std::perror("district_stats.csv"); std::exit(1); }
    std::fprintf(f, "member,hour,district,mean,max,pop_weighted_exposure,cells,cells_gt150,cells_gt250\n");
    for (const auto& r : R.district_rows) {
        const DistrictStats& s = r.st;
        std::fprintf(f, "%d,%d,%s,%.17g,%.17g,%.17g,%lld,%lld,%lld\n",
                     r.member, r.hour, names[r.district], s.sum / s.cells, s.max,
                     s.pop_c / s.pop, s.cells, s.gt_t1, s.gt_t2);
    }
    std::fclose(f);

    // 2) hourly top-20 hotspots (R5)
    f = std::fopen((dir + "/hotspots.csv").c_str(), "w");
    if (!f) { std::perror("hotspots.csv"); std::exit(1); }
    std::fprintf(f, "member,hour,rank,row_iy,col_ix,x_km,y_km,value\n");
    const double dx_km = R.tier.dx / 1000.0;
    for (const auto& r : R.hotspot_rows)
        std::fprintf(f, "%d,%d,%d,%d,%d,%.4f,%.4f,%.17g\n", r.member, r.hour, r.rank,
                     r.h.iy, r.h.ix, (r.h.ix - 0.5) * dx_km, (r.h.iy - 0.5) * dx_km, r.h.value);
    std::fclose(f);

    // 3) 1 km exceedance-probability map for the public app (R3, R5)
    f = std::fopen((dir + "/exceedance_prob_1km.csv").c_str(), "w");
    if (!f) { std::perror("exceedance_prob_1km.csv"); std::exit(1); }
    std::fprintf(f, "I,J,x_km,y_km,p_gt150,p_gt250\n");
    for (int J = 0; J < MAP_1KM_N; ++J)
        for (int I = 0; I < MAP_1KM_N; ++I) {
            const size_t i = static_cast<size_t>(J) * MAP_1KM_N + I;
            std::fprintf(f, "%d,%d,%.1f,%.1f,%.6f,%.6f\n", I, J, I + 0.5, J + 0.5,
                         static_cast<double>(R.exceed_t1_count[i]) / cfg.members,
                         static_cast<double>(R.exceed_t2_count[i]) / cfg.members);
        }
    std::fclose(f);

    // 4) per-member checksums (used to compare serial vs parallel)
    f = std::fopen((dir + "/checksums.csv").c_str(), "w");
    if (!f) { std::perror("checksums.csv"); std::exit(1); }
    std::fprintf(f, "member,final_field_sum,final_min,final_max\n");
    for (size_t m = 0; m < R.member_checksum.size(); ++m)
        std::fprintf(f, "%zu,%.17g,%.17g,%.17g\n", m, R.member_checksum[m],
                     R.member_min[m], R.member_max[m]);
    std::fclose(f);
}

int main(int argc, char** argv) {
    Config cfg;
    std::string out;
    bool quiet = false;

    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        auto next = [&](const char* what) -> std::string {
            if (i + 1 >= argc) { std::fprintf(stderr, "missing value for %s\n", what); std::exit(2); }
            return argv[++i];
        };
        if      (a == "--tier")       cfg.tier = next("--tier");
        else if (a == "--members")    cfg.members = std::atoi(next("--members").c_str());
        else if (a == "--seed")       cfg.seed = std::strtoull(next("--seed").c_str(), nullptr, 10);
        else if (a == "--hours")      cfg.hours = std::atoi(next("--hours").c_str());
        else if (a == "--out")        out = next("--out");
        else if (a == "--quiet")      quiet = true;
        else if (a == "--work-table") { print_work_table(); return 0; }
        else if (a == "--help" || a == "-h") { usage(); return 0; }
        else { std::fprintf(stderr, "unknown option %s\n", a.c_str()); usage(); return 2; }
    }
    if (cfg.members < 1 || cfg.hours < 1 || cfg.hours > FORECAST_HOURS) {
        std::fprintf(stderr, "members must be >= 1 and hours in 1..48\n");
        return 2;
    }
    if (out.empty()) out = "out_" + cfg.tier;

    Timers t;
    Results R;
    try {
        R = run_forecast(cfg, t);
    } catch (const std::exception& e) {
        std::fprintf(stderr, "error: %s\n", e.what());
        return 2;
    }

    const double t0 = now_seconds();
    write_outputs(R, cfg, out);
    t.output = now_seconds() - t0;
    t.total += t.output;

    const double ns_per_update = 1e9 * t.stencil / static_cast<double>(R.cell_updates);
    double checksum_all = 0.0;
    for (double x : R.member_checksum) checksum_all += x;

    // Machine-readable one-line summary (used by scripts/benchmark.sh)
    std::printf("RESULT tier=%s members=%d hours=%d n=%d dt=%.6f steps_per_hour=%d "
                "updates=%lld total_s=%.6f setup_s=%.6f inputs_s=%.6f boundary_s=%.6f "
                "stencil_s=%.6f reduce_s=%.6f output_s=%.6f ns_per_update=%.4f checksum=%.17g\n",
                R.tier.name.c_str(), cfg.members, cfg.hours, R.tier.n, R.ts.dt,
                R.ts.steps_per_hour, R.cell_updates, t.total, t.setup, t.hourly_inputs,
                t.boundary, t.stencil, t.reduce, t.output, ns_per_update, checksum_all);

    if (!quiet) {
        std::printf("\nSmogCast serial baseline  |  tier %s (%dx%d, dx=%.0f m)  |  %d member(s), %d h\n",
                    R.tier.name.c_str(), R.tier.n, R.tier.n, R.tier.dx, cfg.members, cfg.hours);
        std::printf("dt_max = %.3f s, dt = %.3f s, %d steps/hour, %lld cell updates\n",
                    R.ts.dt_max, R.ts.dt, R.ts.steps_per_hour, R.cell_updates);
        std::printf("Timing breakdown (wall clock, std::chrono::steady_clock, tick = %.0f ns):\n",
                    1e9 * std::chrono::steady_clock::period::num / std::chrono::steady_clock::period::den);
        auto line = [&](const char* name, double x) {
            std::printf("  %-14s %10.4f s  %6.2f %%\n", name, x, 100.0 * x / t.total);
        };
        line("setup", t.setup);
        line("hourly inputs", t.hourly_inputs);
        line("boundary", t.boundary);
        line("stencil", t.stencil);
        line("reductions", t.reduce);
        line("output I/O", t.output);
        std::printf("  %-14s %10.4f s\n", "TOTAL", t.total);
        std::printf("Stencil cost: %.3f ns per cell update\n", ns_per_update);
        std::printf("Member 0 final field: min %.4f  max %.4f  sum %.10e\n",
                    R.member_min[0], R.member_max[0], R.member_checksum[0]);
        std::printf("Outputs written to %s/\n", out.c_str());
    }
    return 0;
}
