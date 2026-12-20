// =====================================================================
// forecast.cpp  -  the serial driver: members -> hours -> time steps
// =====================================================================
#include "smogcast.h"

#include <algorithm>
#include <utility>

namespace smog {

Results run_forecast(const Config& cfg, Timers& t) {
    const double t_start = now_seconds();

    Results R;
    R.tier = tier_from_name(cfg.tier);
    R.ts   = compute_timestep(R.tier.dx);
    R.params.dx = R.tier.dx;
    R.params.dt = R.ts.dt;
    const int n = R.tier.n;
    const Params& p = R.params;

    // -------- setup: static inputs and work arrays (allocated once) --------
    double t0 = now_seconds();
    const StaticInputs in = build_static_inputs(n, R.tier.dx);
    Grid c, c_next, u, v, s;
    c.resize(n); c_next.resize(n); u.resize(n); v.resize(n); s.resize(n);
    std::vector<double> c_east;
    const size_t map_cells = static_cast<size_t>(MAP_1KM_N) * MAP_1KM_N;
    R.exceed_t1_count.assign(map_cells, 0);
    R.exceed_t2_count.assign(map_cells, 0);
    std::vector<double> peak_1km(map_cells);
    std::array<DistrictStats, N_DISTRICTS> ds;
    std::vector<Hotspot> top;
    t.setup += now_seconds() - t0;

    // -------- ensemble loop: members are completely independent --------
    for (int m = 0; m < cfg.members; ++m) {
        const MemberPerturbation mp = member_perturbation(cfg.seed, m);
        std::fill(c.a.begin(), c.a.end(), p.c_init);
        std::fill(c_next.a.begin(), c_next.a.end(), p.c_init);
        std::fill(peak_1km.begin(), peak_1km.end(), -1e300);

        for (int hour = 0; hour < cfg.hours; ++hour) {
            t0 = now_seconds();
            hourly_inputs(hour, mp, in, R.tier.dx, u, v, s, c_east);
            t.hourly_inputs += now_seconds() - t0;

            for (int step = 0; step < R.ts.steps_per_hour; ++step) {
                t0 = now_seconds();
                apply_boundary(c, &c_east);            // 1) fill halo
                const double t1 = now_seconds();
                step_stencil(c, c_next, u, v, s, p);   // 2) read c, write c_next
                std::swap(c, c_next);                  // 3) swap buffers (O(1), no copy)
                const double t2 = now_seconds();
                t.boundary += t1 - t0;
                t.stencil  += t2 - t1;
            }
            R.cell_updates += static_cast<long long>(R.ts.steps_per_hour) * n * n;

            // -------- end of simulated hour: reductions --------
            t0 = now_seconds();
            hourly_reduce(c, in, ds, top);
            for (int d = 0; d < N_DISTRICTS; ++d)
                R.district_rows.push_back({m, hour + 1, d, ds[d]});
            for (int r = 0; r < static_cast<int>(top.size()); ++r)
                R.hotspot_rows.push_back({m, hour + 1, r + 1, top[r]});
            update_peak_1km(c, R.tier.dx, peak_1km);
            t.reduce += now_seconds() - t0;
        }

        // -------- per-member products --------
        t0 = now_seconds();
        for (size_t i = 0; i < map_cells; ++i) {
            R.exceed_t1_count[i] += (peak_1km[i] > THRESH_1);
            R.exceed_t2_count[i] += (peak_1km[i] > THRESH_2);
        }
        double sum = 0.0, mn = 1e300, mx = -1e300;
        for (int iy = 1; iy <= n; ++iy)
            for (int ix = 1; ix <= n; ++ix) {
                const double val = c.at(iy, ix);
                sum += val; mn = std::min(mn, val); mx = std::max(mx, val);
            }
        R.member_checksum.push_back(sum);
        R.member_min.push_back(mn);
        R.member_max.push_back(mx);
        t.reduce += now_seconds() - t0;
    }

    t.total += now_seconds() - t_start;   // output time is added by the caller
    return R;
}

} // namespace smog
