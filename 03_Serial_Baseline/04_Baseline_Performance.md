# SmogCast — 04 Baseline Performance

CC425 PDC · CCP-1 · Phase 1, Activity A1.4 (CLO3 → PLO3) · Group: **Rashk-e-Falak (F2023266461), Midhat Akram (F2023266451)** · Prepared by: **Midhat Akram** with the whole team

All numbers below were measured on our own machine by `scripts/benchmark.sh` and turned into tables by `tools/make_report04.py`; nothing was typed by hand. Raw data: `benchmark_DESKTOP-1SLCE9G.csv`.

## 1. Platform and build

| Item | Value |
|---|---|
| Date of measurement | Fri Dec 18 17:32:12 PKT 2026 |
| Operating system | Linux 6.18.58.1-microsoft-standard-WSL2 x86_64 |
| CPU | 11th Gen Intel(R) Core(TM) i7-1185G7 @ 3.00GHz |
| Logical CPUs | 8 |
| Cores per socket / threads per core | 4 / 2 |
| Caches L1d / L2 / L3 | 192 KiB (4 instances) / 5 MiB (4 instances) / 12 MiB (1 instance) |
| RAM | 7.6Gi |
| GPU | not used in Phase 1 (serial baseline) |
| Compiler | g++ (Ubuntu 15.2.0-16ubuntu1) 15.2.0 |
| Flags | -O2 -std=c++17 -Wall -Wextra |
| Single-core memory bandwidth (triad, `./bandwidth`) | 24.8 GB/s |

## 2. Measurement methodology

- **Timer:** `std::chrono::steady_clock` (monotonic wall clock; it never jumps when the system clock changes). Its tick is printed by the program (1 ns on Linux); our shortest timed run is ≈ 1.5 s, so timer resolution is negligible.
- **Timed regions:** (1) TOTAL = from program start to the last output file written — this is the quantity R1 limits; (2) separate sub-timers for setup, hourly inputs, boundary fill, stencil, reductions and output I/O. Only the stencil time is used for ns per cell update.
- **Inputs:** fixed seed 2026, team placeholder generator (assumption A10); tier S with 16 members (full 48 h), tier M with 2 members (full 48 h), tier L with 1 member for 3 simulated hours (enough to measure cost per update outside cache).
- **Repetitions:** one warm-up run (discarded: page faults, cold caches), then 5 runs (S) and 3 runs (M, L). We report the **average execution time** of the timed runs, the **minimum** (best estimate of the true cost, least disturbed by other programs) and the **median** (typical run).
- **Conditions:** same binary, laptop on mains power, other applications closed, no other heavy job running.
- **Determinism check:** the final-field checksum must be identical in every repetition.
- **Build:** `make` → `g++ -O2 -std=c++17 -Wall -Wextra`. No `-march=native`, so the compiler does not fuse multiply-adds; the per-cell arithmetic is therefore identical in our serial and parallel CPU builds.

## 3. Measured timings

| Tier | What was run | Average execution time (s) | Min (s) | Median (s) | Max (s) | Spread | ns / cell update |
|---|---|---|---|---|---|---|---|
| S | 16 members × 48 h, 5 runs | 1.864 | 1.461 | 1.684 | 2.737 | 87.3 % | 3.307 |
| M | 2 members × 48 h, 3 runs | 10.806 | 10.123 | 11.007 | 11.288 | 11.5 % | 3.893 |
| L | 1 member × 3 h, 3 runs | 8.039 | 6.530 | 7.967 | 9.618 | 47.3 % | 4.233 |

Checksums identical across repetitions for every tier: **YES**

Tier M costs **5.06 s per member**, so the full 16-member M product would take about **81 s** serially (members are independent, so time is linear in members).

## 4. Profile: where the time goes

| Tier | Setup | Hourly inputs | Boundary | Stencil | Reductions | Output I/O |
|---|---|---|---|---|---|---|
| S | 0.3 % | 11.1 % | 0.6 % | 62.6 % | 6.2 % | 19.3 % |
| M | 0.5 % | 3.6 % | 0.6 % | 92.7 % | 1.3 % | 1.3 % |
| L | 7.1 % | 1.2 % | 0.4 % | 89.6 % | 0.4 % | 1.3 % |

gprof flat profile, tier M, 1 member (`make profile`):

| % time | Self seconds | Calls | Function |
|---|---|---|---|
| 96.86 | 4.32 | 5232 | smog::step_stencil |
| 1.12 | 0.05 | 48 | smog::hourly_inputs |
| 0.90 | 0.04 | 48 | smog::hourly_reduce |
| 0.67 | 0.03 | 5232 | smog::apply_boundary |
| 0.22 | 0.01 | 57 | std::vector<...> |
| 0.22 | 0.01 | 48 | smog::update_peak_1km |

- **Hotspot:** `step_stencil` takes 92.7 % of the tier-M run. It is the first thing to parallelise.
- **Hourly inputs** (wind and emission fields, one `sin`/`cos` per cell per hour) are visible at tier S because S has only 25 steps per hour; at M (109) and L (320) steps per hour they shrink. gprof under-reports them because time spent inside the shared maths library is not sampled — our manual timers catch it.
- **Reductions** run once per hour, so their share falls as steps per hour rise.
- **Output I/O** is at most 19.3 % of any run; it stays serial and sets the Amdahl ceiling (section 6).

## 5. Work, memory and communication model

Counting the operations in `step_stencil` per cell: diffusion 6, advection 6, bracket 4, update 2 = **18 flops**. Memory per cell: read C, u, v, S (4 × 8 B) + write C_next (8 B) + write-allocate read (8 B) = **48 bytes**. Arithmetic intensity = 18/48 = **0.375 flop/byte**. Modern CPUs can do ≈ 10 or more flops per byte of DRAM bandwidth, so whenever the arrays do not fit in cache this stencil is **memory-bound** (roofline reasoning).

Model: **T_stencil = members × n² × steps × t_u**, where t_u is the cost per cell update.

| Tier | Working set (C, C_next, u, v, S) | ns / update | Achieved GFLOP/s | Achieved GB/s (model bytes) |
|---|---|---|---|---|
| S | 0.6 MB | 3.307 | 5.44 | 14.5 |
| M | 9.3 MB | 3.893 | 4.62 | 12.3 |
| L | 57.8 MB | 4.233 | 4.25 | 11.3 |

Our measured single-core triad bandwidth is **24.8 GB/s**. If a tier's 'achieved GB/s' is close to this value, that tier is limited by DRAM bandwidth, not by arithmetic.

**Prediction test.** We calibrate t_u on tier S (all data in cache: t_u = 3.307 ns) and predict the larger tiers:

| Tier | Cell updates | Predicted stencil time (s) | Measured (s) | Error |
|---|---|---|---|---|
| M | 2.411e+09 | 7.973 | 9.386 | -15.1 % |
| L | 1.382e+09 | 4.572 | 5.852 | -21.9 % |

A negative error means the real run was slower than predicted: the larger working set no longer fits in the fast caches, so each update waits longer for memory. This is the effect our model must include for L and XL.

**Communication model (for Phase 2).** MPI halo exchange with 1-D strips: each step every rank sends and receives one row (8 n bytes) to each neighbour: T_halo = 2(α + 8n/β), assumed α = 2 µs, β = 5 GB/s. Hourly Allreduce of 9 × 7 numbers costs ≈ log₂P · α (latency-bound). CUDA: hourly upload of u, v, S = 3 × 8n² bytes over PCIe ≈ 12 GB/s.

| Tier | Halo bytes per step per rank (P = 4) | Halo time per step | Compute per step per rank | Comm : compute | CUDA upload per hour | GPU compute per hour (300 GB/s) |
|---|---|---|---|---|---|---|
| M | 7.7 KB | 5.5 µs | 244 µs | 2.3 % | 0.5 ms | 4 ms |
| L | 19.2 KB | 7.8 µs | 1524 µs | 0.5 % | 2.9 ms | 74 ms |
| XL | 38.4 KB | 11.7 µs | 6096 µs | 0.2 % | 11.5 ms | 737 ms |

## 6. Amdahl's law: serial-fraction bound

From the tier-M breakdown: if **only the stencil** is parallelised, the serial fraction is f = 0.0727; if stencil, boundary, inputs and reductions are all parallelised and only output stays serial, f = 0.0127. Amdahl: S(p) = 1 / (f + (1 − f)/p), maximum 1/f.

| Processors p | Bound, stencil only | Bound, all grid loops |
|---|---|---|
| 2 | 1.86 | 1.97 |
| 4 | 3.28 | 3.85 |
| 8 | 5.30 | 7.35 |
| 16 | 7.65 | 13.44 |
| 32 | 9.83 | 22.97 |
| ∞ | 13.7 | 78.9 |

Amdahl assumes the parallel part scales perfectly. For a memory-bound stencil the real limit is often lower: once all cores together saturate the memory bus, adding cores stops helping (bandwidth bound).

## 7. Can a serial run meet the deadline? (R1)

Compute budget 50 min (assumption A3). XL uses the L cost per update (both exceed the cache); non-stencil overhead is scaled from the tier-M total/stencil ratio.

| Tier | Members | Cell updates | Predicted serial time | Fits in 50 min? | Speedup needed |
|---|---|---|---|---|---|
| M | 16 | 1.93e+10 | 1.3 min | yes | - |
| M | 32 | 3.86e+10 | 2.7 min | yes | - |
| L | 16 | 3.54e+11 | 26.9 min | yes | - |
| L | 32 | 7.08e+11 | 53.9 min | **NO** | 1.1× |
| XL | 16 | 3.54e+12 | 4.5 h | **NO** | 5.4× |
| XL | 32 | 7.08e+12 | 9.0 h | **NO** | 10.8× |

## 8. Falsifiable predictions for Phase 2

- **OpenMP, 4 threads, tier M:** speedup between 2.9× and 3.9×. Falsified if below 1.9× (would indicate false sharing, too many barriers or bandwidth saturation).
- **OpenMP, tiers L/XL:** speedup flattens before 4× because the stencil becomes memory-bound; falsified if L scales as well as M.
- **MPI ensemble distribution, 4 ranks, 16 members, tier M:** ≥ 3.6× (4 members per rank, one reduction at the end).
- **MPI domain decomposition, 4 ranks, tier M:** about 2 % slower than OpenMP on the same cores (halo exchange ≈ 2 % of compute per step, section 5).
- **CUDA, tier L:** stencil ≈ 26× faster than one CPU core (4.23 ns vs ≈ 0.16 ns per update at 300 GB/s) if fields stay on the GPU; falsified if transfers dominate the profile.
- **CUDA, tier S:** less than 3× (only 14,400 cells → GPU mostly idle; kernel-launch overhead comparable to work) → tier S quick-look should stay serial.

## 9. Bottlenecks and conclusions

- The 5-point stencil is the hotspot and is perfectly data-parallel within a step (A1.2).
- Its arithmetic intensity (0.375 flop/byte) makes it memory-bound when the arrays leave the cache (tiers L, XL).
- On this machine a serial run fits the 50-minute budget for: M×16, M×32, L×16. It does not fit for: L×32 (needs 1.1×), XL×16 (needs 5.4×), XL×32 (needs 10.8×). This is the central trade-off of the project.
- Output I/O (at most 19.3 % of a run) and the final probability map stay serial; they set the Amdahl ceiling.
