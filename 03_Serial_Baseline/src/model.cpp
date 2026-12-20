// =====================================================================
// model.cpp  -  tiers, time step, inputs, stencil, boundaries, reductions
// =====================================================================
#include "smogcast.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <stdexcept>

namespace smog {

constexpr double PI = 3.14159265358979323846;

double now_seconds() {
    using clock = std::chrono::steady_clock;   // monotonic: never jumps backwards
    return std::chrono::duration<double>(clock::now().time_since_epoch()).count();
}

// ---------------------------------------------------------------------
// Tiers from the CCP data table
// ---------------------------------------------------------------------
Tier tier_from_name(const std::string& s) {
    if (s == "S")  return {"S",  1000.0,  120};
    if (s == "M")  return {"M",   250.0,  480};
    if (s == "L")  return {"L",   100.0, 1200};
    if (s == "XL") return {"XL",   50.0, 2400};
    throw std::invalid_argument("unknown tier '" + s + "' (use S, M, L or XL)");
}

// ---------------------------------------------------------------------
// Stability-limited time step, rounded down to fill each hour exactly.
// Example tier S: dt_max = 0.9 / (6/1000 + 200/1e6) = 145.16 s
//                 steps/hour = ceil(3600/145.16) = 25  ->  dt = 144 s
// ---------------------------------------------------------------------
TimeStep compute_timestep(double dx) {
    TimeStep t{};
    t.dt_max = CFL_SAFETY / ((UV_MAX + UV_MAX) / dx + 4.0 * K_DIFF / (dx * dx));
    // The tiny 1e-9 guard stops a value like 320.00000000001 (pure
    // round-off) from becoming 321 steps.
    t.steps_per_hour = static_cast<int>(std::ceil(3600.0 / t.dt_max - 1e-9));
    t.dt = 3600.0 / t.steps_per_hour;
    t.total_steps = static_cast<long long>(t.steps_per_hour) * FORECAST_HOURS;
    return t;
}

// ---------------------------------------------------------------------
// Portable random numbers. std::uniform_real_distribution may give
// different numbers on different compilers, which would break
// reproducibility, so we use SplitMix64 and our own [0,1) conversion.
// ---------------------------------------------------------------------
static uint64_t splitmix64(uint64_t& state) {
    uint64_t z = (state += 0x9E3779B97F4A7C15ULL);
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
    return z ^ (z >> 31);
}
static double uniform01(uint64_t& state) {
    return static_cast<double>(splitmix64(state) >> 11) * (1.0 / 9007199254740992.0);
}
static double uniform(uint64_t& state, double lo, double hi) {
    return lo + (hi - lo) * uniform01(state);
}

// ---------------------------------------------------------------------
// TEAM PLACEHOLDER INPUT GENERATOR (replace with the instructor's data)
// Coordinates: x, y in km, cell centres, origin at the south-west corner.
// City centre (Lahore core) placed at (60, 60) km.
// ---------------------------------------------------------------------
StaticInputs build_static_inputs(int n, double dx) {
    StaticInputs in;
    in.district.assign(static_cast<size_t>(n + 2) * (n + 2), -1);
    in.population.resize(n, 0.0);
    in.road_shape.resize(n, 0.0);
    in.kiln_shape.resize(n, 0.0);
    in.crop_shape.resize(n, 0.0);

    const double dx_km   = dx / 1000.0;
    const double area_km = dx_km * dx_km;

    // Fixed kiln / industry locations (same for every member and tier).
    uint64_t rs = 12345;
    struct Point { double x, y, q; };
    std::vector<Point> kilns;
    for (int k = 0; k < 15; ++k) {
        Point p;
        p.x = uniform(rs, 20.0, 110.0);
        p.y = uniform(rs, 8.0, 50.0);      // mostly south and south-east outskirts
        p.q = uniform(rs, 0.010, 0.022);   // ug/m3/s at the kiln centre
        kilns.push_back(p);
    }

    in.total_population = 0.0;
    for (int iy = 1; iy <= n; ++iy) {
        for (int ix = 1; ix <= n; ++ix) {
            const double x = (ix - 0.5) * dx_km;
            const double y = (iy - 0.5) * dx_km;
            const size_t k = in.population.idx(iy, ix);

            // 9 districts as a 3 x 3 arrangement of 40 km x 40 km blocks
            const int dxi = std::min(2, static_cast<int>(x / 40.0));
            const int dyi = std::min(2, static_cast<int>(y / 40.0));
            in.district[k] = dyi * 3 + dxi;

            // Population: dense core, rural floor
            const double r2 = (x - 60.0) * (x - 60.0) + (y - 60.0) * (y - 60.0);
            const double density = 25000.0 * std::exp(-r2 / (2.0 * 12.0 * 12.0)) + 300.0;
            in.population.a[k] = density * area_km;
            in.total_population += in.population.a[k];

            // Roads: N-S and E-W arteries through the core + a 15 km ring road
            const double d_ns   = std::fabs(x - 60.0);
            const double d_ew   = std::fabs(y - 60.0);
            const double d_ring = std::fabs(std::sqrt(r2) - 15.0);
            const double road = std::exp(-d_ns * d_ns / (2.0 * 0.8 * 0.8))
                              + std::exp(-d_ew * d_ew / (2.0 * 0.8 * 0.8))
                              + std::exp(-d_ring * d_ring / (2.0 * 0.8 * 0.8));
            const double urban = std::exp(-r2 / (2.0 * 20.0 * 20.0));   // traffic is heavier in town
            in.road_shape.a[k] = 0.0070 * road * (0.3 + 0.7 * urban);

            // Kilns and point industries
            double kiln = 0.0;
            for (const Point& p : kilns) {
                const double d2 = (x - p.x) * (x - p.x) + (y - p.y) * (y - p.y);
                kiln += p.q * std::exp(-d2 / (2.0 * 1.2 * 1.2));
            }
            in.kiln_shape.a[k] = kiln;

            // Crop-burning band: strongest in the eastern 10 km
            const double de = DOMAIN_M / 1000.0 - x;   // distance from eastern edge (km)
            in.crop_shape.a[k] = 0.0040 * std::exp(-de * de / (2.0 * 5.0 * 5.0));
        }
    }
    return in;
}

MemberPerturbation member_perturbation(uint64_t seed, int member) {
    // Member 0 is the unperturbed "control" run.
    MemberPerturbation mp{0.0, 0.0, 1.0, 1.0};
    if (member == 0) return mp;
    uint64_t s = seed * 1000003ULL + static_cast<uint64_t>(member) * 7919ULL;
    mp.speed_offset  = uniform(s, -0.5, 0.5);
    mp.dir_offset    = uniform(s, -25.0, 25.0) * PI / 180.0;
    mp.inflow_factor = uniform(s, 0.75, 1.25);
    mp.crop_factor   = uniform(s, 0.6, 1.4);
    return mp;
}

void hourly_inputs(int hour, const MemberPerturbation& mp, const StaticInputs& in,
                   double dx, Grid& u, Grid& v, Grid& s, std::vector<double>& c_east) {
    const int n = u.n;
    const double dx_km = dx / 1000.0;
    const int clock = (START_CLOCK_HR + hour) % 24;     // local clock hour

    // Winter pattern: light winds blowing from the east towards the west,
    // slowly turning through the day.  theta = direction the wind blows TO.
    const double speed = std::max(0.3, 1.6 + 0.6 * std::sin(2.0 * PI * (clock - 9) / 24.0)
                                        + mp.speed_offset);
    const double theta = PI + (20.0 * PI / 180.0) * std::sin(2.0 * PI * hour / 24.0) + mp.dir_offset;
    const double u0 = speed * std::cos(theta);
    const double v0 = speed * std::sin(theta);

    // Traffic peaks at 8-9 am and 6-7 pm; crop burning peaks in the evening.
    const bool rush  = (clock >= 7 && clock <= 10) || (clock >= 17 && clock <= 20);
    const double traffic = rush ? 1.6 : ((clock >= 23 || clock <= 5) ? 0.4 : 1.0);
    const double crop = mp.crop_factor * (0.6 + 0.4 * std::cos(2.0 * PI * (clock - 21) / 24.0));

    for (int iy = 1; iy <= n; ++iy) {
        const double y = (iy - 0.5) * dx_km;
        for (int ix = 1; ix <= n; ++ix) {
            const double x = (ix - 0.5) * dx_km;
            const size_t k = u.idx(iy, ix);
            double uu = u0 + 0.30 * std::sin(2.0 * PI * y / 120.0);
            double vv = v0 + 0.30 * std::cos(2.0 * PI * x / 120.0);
            u.a[k] = std::max(-UV_MAX, std::min(UV_MAX, uu));   // keep |u| <= 3
            v.a[k] = std::max(-UV_MAX, std::min(UV_MAX, vv));
            s.a[k] = traffic * in.road_shape.a[k] + in.kiln_shape.a[k] + crop * in.crop_shape.a[k];
        }
    }

    // Smog arriving across the eastern boundary (one value per row)
    c_east.assign(static_cast<size_t>(n + 2), 0.0);
    const double base = 190.0 * mp.inflow_factor * (0.7 + 0.3 * std::cos(2.0 * PI * (clock - 22) / 24.0));
    for (int iy = 1; iy <= n; ++iy) {
        const double y = (iy - 0.5) * dx_km;
        c_east[iy] = base * (1.0 + 0.25 * std::sin(2.0 * PI * y / 120.0));
    }
}

// ---------------------------------------------------------------------
// Boundary conditions (fill the halo). Corners are never read by the
// 5-point stencil, so they are left untouched.
// ---------------------------------------------------------------------
void apply_boundary(Grid& c, const std::vector<double>* east_inflow) {
    const int n = c.n;
    for (int iy = 1; iy <= n; ++iy) {
        c.at(iy, 0) = c.at(iy, 1);                                   // west: zero-gradient
        c.at(iy, n + 1) = east_inflow ? (*east_inflow)[iy] : c.at(iy, n); // east: inflow
    }
    for (int ix = 1; ix <= n; ++ix) {
        c.at(0, ix)     = c.at(1, ix);                               // south: zero-gradient
        c.at(n + 1, ix) = c.at(n, ix);                               // north: zero-gradient
    }
}

// ---------------------------------------------------------------------
// THE KERNEL (about 95% of the run time).
//   C_new = C + dt * [ K*(E + W + N + S - 4C)/dx^2  - A  - lambda*C + S ]
//   A = u*dC/dx + v*dC/dy with FIRST-ORDER UPWIND differences:
//       u > 0 (wind blows east)  -> use (C - C_west)/dx
//       u <= 0 (wind blows west) -> use (C_east - C)/dx
// Every cell reads ONLY the old field c and writes ONLY c_next, so the
// cells of one step are independent -> safe to run in any order/parallel.
// ---------------------------------------------------------------------
void step_stencil(const Grid& c, Grid& c_next, const Grid& u, const Grid& v,
                  const Grid& s, const Params& p) {
    const int n = c.n;
    const int W = c.stride;
    const double inv_dx = 1.0 / p.dx;
    const double k_dx2  = p.K / (p.dx * p.dx);
    const double* C  = c.a.data();
    double*       CN = c_next.a.data();
    const double* U  = u.a.data();
    const double* V  = v.a.data();
    const double* S  = s.a.data();

    for (int iy = 1; iy <= n; ++iy) {
        for (int ix = 1; ix <= n; ++ix) {
            const size_t k = static_cast<size_t>(iy) * W + ix;
            const double cc = C[k];
            const double cE = C[k + 1], cWst = C[k - 1];   // east / west neighbours
            const double cN = C[k + W], cS   = C[k - W];   // north / south neighbours

            const double diffusion = k_dx2 * (cE + cWst + cN + cS - 4.0 * cc);

            const double uu = U[k], vv = V[k];
            const double dcdx = (uu > 0.0) ? (cc - cWst) : (cE - cc);
            const double dcdy = (vv > 0.0) ? (cc - cS)   : (cN - cc);
            const double advection = (uu * dcdx + vv * dcdy) * inv_dx;

            CN[k] = cc + p.dt * (diffusion - advection - p.lambda * cc + S[k]);
        }
    }
}

// Same formula, but writes back into c while other cells still need the
// old values. West and south neighbours are already "new" when read ->
// wrong answer serially and a data race in parallel.  TEST USE ONLY.
void step_inplace_UNSAFE(Grid& c, const Grid& u, const Grid& v,
                         const Grid& s, const Params& p) {
    const int n = c.n;
    const double inv_dx = 1.0 / p.dx;
    const double k_dx2  = p.K / (p.dx * p.dx);
    for (int iy = 1; iy <= n; ++iy) {
        for (int ix = 1; ix <= n; ++ix) {
            const double cc = c.at(iy, ix);
            const double cE = c.at(iy, ix + 1), cWst = c.at(iy, ix - 1);
            const double cN = c.at(iy + 1, ix), cS   = c.at(iy - 1, ix);
            const double diffusion = k_dx2 * (cE + cWst + cN + cS - 4.0 * cc);
            const double uu = u.at(iy, ix), vv = v.at(iy, ix);
            const double dcdx = (uu > 0.0) ? (cc - cWst) : (cE - cc);
            const double dcdy = (vv > 0.0) ? (cc - cS)   : (cN - cc);
            const double advection = (uu * dcdx + vv * dcdy) * inv_dx;
            c.at(iy, ix) = cc + p.dt * (diffusion - advection - p.lambda * cc + s.at(iy, ix));
        }
    }
}

// ---------------------------------------------------------------------
// Hourly reductions
// ---------------------------------------------------------------------
bool hotspot_better(const Hotspot& a, const Hotspot& b) {
    if (a.value != b.value) return a.value > b.value;
    if (a.iy != b.iy) return a.iy < b.iy;
    return a.ix < b.ix;
}

void hourly_reduce(const Grid& c, const StaticInputs& in,
                   std::array<DistrictStats, N_DISTRICTS>& ds,
                   std::vector<Hotspot>& top) {
    for (auto& d : ds) d = DistrictStats{};
    for (auto& d : ds) d.max = -1e300;
    top.clear();
    top.reserve(TOP_K + 1);

    const int n = c.n;
    for (int iy = 1; iy <= n; ++iy) {
        for (int ix = 1; ix <= n; ++ix) {
            const size_t k = c.idx(iy, ix);
            const double val = c.a[k];
            const double pop = in.population.a[k];
            DistrictStats& d = ds[in.district[k]];
            d.sum   += val;
            d.max    = std::max(d.max, val);
            d.pop_c += pop * val;
            d.pop   += pop;
            d.cells += 1;
            d.gt_t1 += (val > THRESH_1);
            d.gt_t2 += (val > THRESH_2);

            // Top-20 with a heap whose front is the WORST kept hotspot.
            const Hotspot h{val, iy, ix};
            if (static_cast<int>(top.size()) < TOP_K) {
                top.push_back(h);
                std::push_heap(top.begin(), top.end(), hotspot_better);
            } else if (hotspot_better(h, top.front())) {
                std::pop_heap(top.begin(), top.end(), hotspot_better);
                top.back() = h;
                std::push_heap(top.begin(), top.end(), hotspot_better);
            }
        }
    }
    std::sort(top.begin(), top.end(), hotspot_better);   // rank 1 = highest
}

void update_peak_1km(const Grid& c, double dx, std::vector<double>& peak_1km) {
    const int b = static_cast<int>(std::lround(1000.0 / dx));   // cells per km: 1, 4, 10, 20
    const double inv = 1.0 / (static_cast<double>(b) * b);
    for (int J = 0; J < MAP_1KM_N; ++J) {
        for (int I = 0; I < MAP_1KM_N; ++I) {
            double sum = 0.0;
            for (int jy = 0; jy < b; ++jy)
                for (int jx = 0; jx < b; ++jx)
                    sum += c.at(1 + J * b + jy, 1 + I * b + jx);
            const double mean = sum * inv;
            double& pk = peak_1km[static_cast<size_t>(J) * MAP_1KM_N + I];
            pk = std::max(pk, mean);
        }
    }
}

} // namespace smog
