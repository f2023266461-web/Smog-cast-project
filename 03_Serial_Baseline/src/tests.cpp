// =====================================================================
// tests.cpp  -  verification suite for the serial baseline
// Every test has a known correct answer that does NOT come from the
// code itself (exact maths, conservation, symmetry, the CCP table).
// Build: make tests     Run: ./tests     (exit code 0 = all passed)
// =====================================================================
#include "smogcast.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdint>

using namespace smog;

static int g_pass = 0, g_fail = 0;

static void check(bool ok, const char* name, const char* detail_fmt, double a = 0, double b = 0) {
    std::printf("[%s] %-40s ", ok ? "PASS" : "FAIL", name);
    std::printf(detail_fmt, a, b);
    std::printf("\n");
    (ok ? g_pass : g_fail)++;
}

static double total(const Grid& c) {
    double s = 0.0;
    for (int iy = 1; iy <= c.n; ++iy)
        for (int ix = 1; ix <= c.n; ++ix) s += c.at(iy, ix);
    return s;
}

static void fill_random(Grid& g, uint64_t seed, double lo, double hi) {
    for (auto& x : g.a) {   // simple LCG, fine for test data
        seed = seed * 6364136223846793005ULL + 1442695040888963407ULL;
        x = lo + (hi - lo) * static_cast<double>(seed >> 11) / 9007199254740992.0;
    }
}

// Runs `steps` double-buffered steps with zero-gradient boundaries.
static void run_steps(Grid& c, const Grid& u, const Grid& v, const Grid& s,
                      const Params& p, int steps) {
    Grid cn = c;
    for (int i = 0; i < steps; ++i) {
        apply_boundary(c, nullptr);
        step_stencil(c, cn, u, v, s, p);
        std::swap(c, cn);
    }
}

// T1: the CCP work table
static void test_work_table() {
    struct Row { const char* t; int sph; long long steps; double upd; double mb; };
    const Row rows[] = {{"S", 25, 1200, 1.7e7, 0.1}, {"M", 109, 5232, 1.2e9, 1.8},
                        {"L", 320, 15360, 2.2e10, 11.5}, {"XL", 800, 38400, 2.2e11, 46.0}};
    for (const Row& r : rows) {
        const Tier tr = tier_from_name(r.t);
        const TimeStep ts = compute_timestep(tr.dx);
        const double cells = static_cast<double>(tr.n) * tr.n;
        const double upd = cells * ts.total_steps;
        const double mb = cells * 8.0 / 1e6;
        const bool ok = ts.steps_per_hour == r.sph && ts.total_steps == r.steps &&
                        std::fabs(upd / r.upd - 1.0) < 0.05 && std::fabs(mb - r.mb) < 0.1 &&   // table is rounded
                        ts.dt <= ts.dt_max;
        char name[64];
        std::snprintf(name, sizeof name, "T1 work table tier %s", r.t);
        check(ok, name, "steps=%.0f updates/member=%.3e", static_cast<double>(ts.total_steps), upd);
    }
}

// T2: pure decay has an exact answer C0 * (1 - lambda*dt)^n
static void test_pure_decay() {
    const int n = 16; Params p; p.dx = 1000; p.dt = 100; p.lambda = 1e-4;
    Grid c, u, v, s; c.resize(n, 100.0); u.resize(n); v.resize(n); s.resize(n);
    const int steps = 200;
    run_steps(c, u, v, s, p, steps);
    const double exact = 100.0 * std::pow(1.0 - p.lambda * p.dt, steps);
    double err = 0.0;
    for (int iy = 1; iy <= n; ++iy)
        for (int ix = 1; ix <= n; ++ix)
            err = std::max(err, std::fabs(c.at(iy, ix) - exact) / exact);
    check(err < 1e-12, "T2 pure decay = exact solution", "max rel error %.2e (exact %.6f)", err, exact);
}

// T3: a uniform field stays uniform under advection + diffusion
static void test_uniform_stays_uniform() {
    const int n = 32; Params p; p.dx = 250; p.dt = 30; p.lambda = 0.0;
    Grid c, u, v, s; c.resize(n, 120.0); u.resize(n); v.resize(n); s.resize(n);
    fill_random(u, 7, -3, 3); fill_random(v, 9, -3, 3);
    run_steps(c, u, v, s, p, 100);
    double err = 0.0;
    for (int iy = 1; iy <= n; ++iy)
        for (int ix = 1; ix <= n; ++ix) err = std::max(err, std::fabs(c.at(iy, ix) - 120.0));
    check(err < 1e-12, "T3 uniform field stays uniform", "max abs change %.2e", err);
}

// T4: diffusion only, closed (zero-gradient) box -> total mass conserved
static void test_mass_conservation() {
    const int n = 40; Params p; p.dx = 1000; p.dt = 144; p.lambda = 0.0;
    Grid c, u, v, s; c.resize(n); u.resize(n); v.resize(n); s.resize(n);
    fill_random(c, 42, 0, 300);
    const double m0 = total(c);
    run_steps(c, u, v, s, p, 1000);
    const double rel = std::fabs(total(c) - m0) / m0;
    check(rel < 1e-12, "T4 mass conserved (diffusion only)", "relative drift %.2e", rel);
}

// T5: a centred blob diffusing must stay symmetric
static void test_symmetry() {
    const int n = 21; Params p; p.dx = 1000; p.dt = 144; p.lambda = 0.0;
    Grid c, u, v, s; c.resize(n, 0.0); u.resize(n); v.resize(n); s.resize(n);
    c.at(11, 11) = 1000.0;
    run_steps(c, u, v, s, p, 300);
    double err = 0.0;
    for (int iy = 1; iy <= n; ++iy)
        for (int ix = 1; ix <= n; ++ix) {
            const double a = c.at(iy, ix);
            err = std::max(err, std::fabs(a - c.at(iy, n + 1 - ix)));   // left-right
            err = std::max(err, std::fabs(a - c.at(n + 1 - iy, ix)));   // up-down
            err = std::max(err, std::fabs(a - c.at(ix, iy)));           // transpose
        }
    check(err < 1e-12, "T5 symmetry of centred blob", "max asymmetry %.2e", err);
}

// T6: upwind advection moves the centre of mass at exactly u*t
static void test_advection_direction(double uwind) {
    const int n = 120; Params p; p.dx = 1000; p.dt = 100; p.lambda = 0.0; p.K = 0.0;
    Grid c, u, v, s; c.resize(n, 0.0); u.resize(n, uwind); v.resize(n, 0.0); s.resize(n);
    for (int iy = 55; iy <= 65; ++iy)                // 11 km x 11 km blob in the middle
        for (int ix = 55; ix <= 65; ++ix) c.at(iy, ix) = 100.0;
    auto com_x = [&]() { double sx = 0, sm = 0;
        for (int iy = 1; iy <= n; ++iy) for (int ix = 1; ix <= n; ++ix) {
            sx += (ix - 0.5) * p.dx * c.at(iy, ix); sm += c.at(iy, ix); }
        return sx / sm; };
    const double x0 = com_x();
    const int steps = 100;                       // 2 m/s * 10000 s = 20 km
    run_steps(c, u, v, s, p, steps);
    const double moved = com_x() - x0, expect = uwind * steps * p.dt;
    const double rel = std::fabs(moved - expect) / std::fabs(expect);
    check(rel < 1e-9, uwind > 0 ? "T6 upwind: blob moves east (u>0)" : "T6 upwind: blob moves west (u<0)",
          "moved %.1f m, expected %.1f m", moved, expect);
}

// T7: in-place update gives a DIFFERENT (wrong) answer -> double buffer needed
static void test_inplace_is_wrong() {
    const int n = 30; Params p; p.dx = 1000; p.dt = 144;
    Grid c1, u, v, s; c1.resize(n); u.resize(n); v.resize(n); s.resize(n);
    fill_random(c1, 3, 50, 250); fill_random(u, 5, -3, 3); fill_random(v, 6, -3, 3);
    apply_boundary(c1, nullptr);
    Grid c2 = c1, cn = c1;
    step_stencil(c1, cn, u, v, s, p);            // correct: double buffer
    step_inplace_UNSAFE(c2, u, v, s, p);         // wrong: in-place
    double diff = 0.0;
    for (int iy = 1; iy <= n; ++iy)
        for (int ix = 1; ix <= n; ++ix) diff = std::max(diff, std::fabs(cn.at(iy, ix) - c2.at(iy, ix)));
    check(diff > 1e-6, "T7 in-place update differs (unsafe)", "max difference after 1 step %.3e ug/m3", diff);
}

// T8: never negative; T9: determinism; T10: district bookkeeping
static void test_full_run_properties() {
    Config cfg; cfg.tier = "S"; cfg.members = 3; cfg.seed = 2026;
    Timers t1, t2;
    const Results a = run_forecast(cfg, t1);
    const Results b = run_forecast(cfg, t2);
    double mn = 1e300;
    for (double x : a.member_min) mn = std::min(mn, x);
    check(mn >= 0.0, "T8 full S run: no negative PM2.5", "minimum final value %.4f", mn);
    bool same = a.member_checksum.size() == b.member_checksum.size();
    for (size_t i = 0; same && i < a.member_checksum.size(); ++i)
        same = (a.member_checksum[i] == b.member_checksum[i]);      // bit-for-bit
    check(same, "T9 determinism: 2 runs bit-identical", "checksum member0 = %.17g", a.member_checksum[0]);

    // district bookkeeping: every cell belongs to exactly one district
    long long cells = 0;
    for (int d = 0; d < N_DISTRICTS; ++d) cells += a.district_rows[d].st.cells;
    check(cells == 120LL * 120LL, "T10 districts cover every cell once", "cells counted %.0f", static_cast<double>(cells));
}

// T11: heap-based top-20 equals a full sort
static void test_top20() {
    const int n = 50;
    Grid c; c.resize(n); fill_random(c, 11, 0, 500);
    c.at(10, 10) = c.at(20, 20) = 499.9;          // a deliberate tie
    StaticInputs in = build_static_inputs(n, 2400.0);
    std::array<DistrictStats, N_DISTRICTS> ds; std::vector<Hotspot> top;
    hourly_reduce(c, in, ds, top);
    std::vector<Hotspot> all;
    for (int iy = 1; iy <= n; ++iy) for (int ix = 1; ix <= n; ++ix) all.push_back({c.at(iy, ix), iy, ix});
    std::sort(all.begin(), all.end(), hotspot_better);
    bool ok = top.size() == static_cast<size_t>(TOP_K);
    for (int r = 0; ok && r < TOP_K; ++r)
        ok = top[r].value == all[r].value && top[r].iy == all[r].iy && top[r].ix == all[r].ix;
    check(ok, "T11 top-20 heap == full sort (tie)", "rank-1 value %.3f", top[0].value);
}

int main() {
    std::printf("SmogCast serial baseline - verification suite\n");
    std::printf("------------------------------------------------------------------\n");
    test_work_table();
    test_pure_decay();
    test_uniform_stays_uniform();
    test_mass_conservation();
    test_symmetry();
    test_advection_direction(+2.0);
    test_advection_direction(-2.0);
    test_inplace_is_wrong();
    test_full_run_properties();
    test_top20();
    std::printf("------------------------------------------------------------------\n");
    std::printf("%d passed, %d failed\n", g_pass, g_fail);
    return g_fail == 0 ? 0 : 1;
}
