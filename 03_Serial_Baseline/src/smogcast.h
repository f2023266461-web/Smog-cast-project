// =====================================================================
// smogcast.h  -  shared declarations for the SmogCast serial baseline
// CC425 PDC, CCP-1 SmogCast, Phase 1
//
// Everything that Phase 2 (OpenMP / MPI / CUDA) will reuse lives here:
// the grid layout, the problem tiers, the time-step rule, the inputs and
// the hourly reductions. Only step_stencil() and hourly_reduce() are
// expected to change when the code is parallelised.
// =====================================================================
#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace smog {

// ---------------- Constants given in the CCP brief -------------------
constexpr double DOMAIN_M       = 120000.0; // 120 km x 120 km region
constexpr double K_DIFF         = 50.0;     // diffusion coefficient K (m^2/s)
constexpr double UV_MAX         = 3.0;      // |u|, |v| <= 3 m/s
constexpr double CFL_SAFETY     = 0.9;      // the 0.9 in the stability rule
constexpr int    FORECAST_HOURS = 48;       // 48-hour forecast
constexpr int    START_CLOCK_HR = 18;       // run starts at 6:00 pm
constexpr int    N_DISTRICTS    = 9;        // 9-district mask
constexpr int    TOP_K          = 20;       // top-20 hotspots
constexpr double THRESH_1       = 150.0;    // client threshold (ug/m3)
constexpr double THRESH_2       = 250.0;    // client threshold (ug/m3)
constexpr int    MAP_1KM_N      = 120;      // 1 km public map = 120 x 120

// ---------------- Problem tiers (S, M, L, XL) ------------------------
struct Tier {
    std::string name;
    double dx;   // grid spacing in metres
    int    n;    // interior cells per side (n x n grid)
};
Tier tier_from_name(const std::string& name);   // "S", "M", "L", "XL"

// ---------------- Stable time step -----------------------------------
// dt_max = 0.9 / ((|u|max + |v|max)/dx + 4K/dx^2), then rounded DOWN so
// that a whole number of steps fills each hour.
struct TimeStep {
    double    dt_max;          // stability limit (s)
    int       steps_per_hour;  // ceil(3600 / dt_max)
    double    dt;              // 3600 / steps_per_hour  (<= dt_max)
    long long total_steps;     // steps_per_hour * 48
};
TimeStep compute_timestep(double dx);

// ---------------- Grid with a one-cell halo --------------------------
// Storage is (n+2) x (n+2), row-major. Interior cells are 1..n in both
// directions; row 0, row n+1, column 0 and column n+1 are the halo
// (ghost) cells that hold boundary values. iy = row = y (south->north),
// ix = column = x (west->east). The SAME layout is used for every field
// so one flat index k = iy*stride + ix works for C, u, v, S and the masks.
struct Grid {
    int n = 0;
    int stride = 0;                 // n + 2
    std::vector<double> a;

    void resize(int n_, double value = 0.0) {
        n = n_;
        stride = n_ + 2;
        a.assign(static_cast<size_t>(stride) * stride, value);
    }
    size_t idx(int iy, int ix) const { return static_cast<size_t>(iy) * stride + ix; }
    double&       at(int iy, int ix)       { return a[idx(iy, ix)]; }
    const double& at(int iy, int ix) const { return a[idx(iy, ix)]; }
};

// ---------------- Model parameters -----------------------------------
struct Params {
    double dx      = 1000.0;
    double dt      = 144.0;
    double K       = K_DIFF;
    double lambda  = 1.0 / 86400.0;  // ASSUMPTION A6: decay e-folding time 24 h
    double c_init  = 80.0;           // ASSUMPTION A7: uniform initial PM2.5 (ug/m3)
};

// ---------------- Inputs ---------------------------------------------
// TEAM PLACEHOLDER GENERATOR. The CCP says all data come from an
// instructor-supplied synthetic generator. Until that file/format is
// announced on LMS, build_static_inputs() and hourly_inputs() create
// deterministic synthetic fields with the same roles. Replace ONLY
// these two functions when the instructor's generator is available.
struct StaticInputs {
    std::vector<int> district;   // district id 0..8 per cell (same layout as Grid)
    Grid   population;           // persons per cell
    Grid   road_shape;           // traffic emission pattern   (ug/m3/s at factor 1)
    Grid   kiln_shape;           // kilns + point industries   (ug/m3/s)
    Grid   crop_shape;           // crop-burning band near the eastern edge
    double total_population = 0.0;
};

struct MemberPerturbation {      // one ensemble member = one perturbed wind/smoke scenario
    double speed_offset;         // m/s added to the base wind speed
    double dir_offset;           // radians added to the base wind direction
    double inflow_factor;        // scales the eastern boundary inflow
    double crop_factor;          // scales crop-burning emission
};

StaticInputs       build_static_inputs(int n, double dx);
MemberPerturbation member_perturbation(uint64_t seed, int member);
// Fills winds u, v, source S and the eastern inflow profile for one hour.
void hourly_inputs(int hour, const MemberPerturbation& mp, const StaticInputs& in,
                   double dx, Grid& u, Grid& v, Grid& s, std::vector<double>& c_east);

// ---------------- Numerics -------------------------------------------
// Fill halo cells. east_inflow != nullptr : east halo = prescribed inflow
// (Dirichlet). West, north and south use zero-gradient (ghost = neighbour).
// east_inflow == nullptr : zero-gradient on all four sides (used in tests).
void apply_boundary(Grid& c, const std::vector<double>* east_inflow);

// One explicit time step: READS only c, WRITES only c_next (double buffer).
void step_stencil(const Grid& c, Grid& c_next, const Grid& u, const Grid& v,
                  const Grid& s, const Params& p);

// WRONG ON PURPOSE - in-place update, kept only so tests can show why
// double buffering is required. Never used by the forecast.
void step_inplace_UNSAFE(Grid& c, const Grid& u, const Grid& v,
                         const Grid& s, const Params& p);

// ---------------- Hourly reductions ----------------------------------
struct DistrictStats {
    double    sum = 0.0;        // sum of C over cells   -> mean = sum / cells
    double    max = 0.0;        // maximum C
    double    pop_c = 0.0;      // sum of population * C
    double    pop = 0.0;        // sum of population      -> exposure = pop_c / pop
    long long cells = 0;
    long long gt_t1 = 0;        // cells with C > 150
    long long gt_t2 = 0;        // cells with C > 250
};
struct Hotspot { double value; int iy; int ix; };

// Deterministic ordering: higher value first; ties broken by smaller row,
// then smaller column. Parallel versions must use the same rule.
bool hotspot_better(const Hotspot& a, const Hotspot& b);

void hourly_reduce(const Grid& c, const StaticInputs& in,
                   std::array<DistrictStats, N_DISTRICTS>& ds,
                   std::vector<Hotspot>& top);

// Mean of C over each 1 km x 1 km block; keeps the running maximum
// (peak hourly value) per block in peak_1km (size 120*120).
void update_peak_1km(const Grid& c, double dx, std::vector<double>& peak_1km);

// ---------------- Whole forecast (all members, 48 h) -----------------
struct Config {
    std::string tier = "S";
    int      members = 16;
    uint64_t seed    = 2026;
    int      hours   = FORECAST_HOURS;   // < 48 only for quick tests
};

struct DistrictRow { int member, hour, district; DistrictStats st; };
struct HotspotRow  { int member, hour, rank; Hotspot h; };

struct Results {
    Tier      tier;
    TimeStep  ts;
    Params    params;
    std::vector<DistrictRow> district_rows;
    std::vector<HotspotRow>  hotspot_rows;
    std::vector<int>    exceed_t1_count;   // per 1 km cell: members whose peak > 150
    std::vector<int>    exceed_t2_count;   // per 1 km cell: members whose peak > 250
    std::vector<double> member_checksum;   // sum of final interior field per member
    std::vector<double> member_min, member_max;
    long long cell_updates = 0;
};

struct Timers {   // wall-clock seconds, steady_clock
    double setup = 0, hourly_inputs = 0, boundary = 0, stencil = 0,
           reduce = 0, output = 0, total = 0;
};

Results run_forecast(const Config& cfg, Timers& t);

double now_seconds();   // steady_clock wall time

} // namespace smog
