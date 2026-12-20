#!/usr/bin/env python3
"""
make_report04.py - build 04_Baseline_Performance from YOUR OWN measurements.

Usage (run automatically at the end of scripts/benchmark.sh;
set GROUP="..." AUTHOR="..." in the environment to fill the header):
    python3 tools/make_report04.py results/benchmark_<host>.csv results/platform_<host>.txt \
            profile/gprof_M_1member.txt  results/04_Baseline_Performance
Writes  <out>.md   (renders on GitHub)  and  <out>.html  (open in a browser -> Print -> Save as PDF).
Only the Python standard library is used. Every number in the report comes from the input files.
"""
import csv
import html
import os
import re
import statistics
import sys

FLOPS = 18          # per cell update, counted in step_stencil (see section 5)
BYTES = 48          # per cell update: read C,u,v,S (32 B) + write C_next (8 B) + write-allocate (8 B)
TIERS = {"S": (1000, 120, 25), "M": (250, 480, 109), "L": (100, 1200, 320), "XL": (50, 2400, 800)}
BUDGET_S = 50 * 60  # assumption A3
ALPHA, BETA, PCIE, GPU_BW = 2e-6, 5e9, 12e9, 300e9


def updates(t, hours=48.0, members=1):
    dx, n, sph = TIERS[t]
    return n * n * sph * hours * members


class Doc:
    def __init__(self):
        self.blocks = []

    def h(self, level, text): self.blocks.append(("h", level, text))
    def p(self, text): self.blocks.append(("p", text))
    def ul(self, items): self.blocks.append(("ul", items))
    def pre(self, text): self.blocks.append(("pre", text))
    def table(self, head, rows): self.blocks.append(("table", head, rows))
    def img(self, path, caption): self.blocks.append(("img", path, caption))

    def md(self):
        out = []
        for b in self.blocks:
            if b[0] == "h": out.append("#" * b[1] + " " + b[2] + "\n")
            elif b[0] == "p": out.append(b[1] + "\n")
            elif b[0] == "ul": out.append("\n".join("- " + i for i in b[1]) + "\n")
            elif b[0] == "pre": out.append("```text\n" + b[1].rstrip() + "\n```\n")
            elif b[0] == "img": out.append(f"![{b[2]}]({b[1]})\n")
            elif b[0] == "table":
                out.append("| " + " | ".join(b[1]) + " |")
                out.append("|" + "---|" * len(b[1]))
                out += ["| " + " | ".join(str(c) for c in r) + " |" for r in b[2]]
                out.append("")
        return "\n".join(out)

    def html(self, title):
        def inline(s):
            s = html.escape(s)
            s = re.sub(r"\*\*(.+?)\*\*", r"<b>\1</b>", s)
            s = re.sub(r"`(.+?)`", r"<code>\1</code>", s)
            return s
        body = []
        for b in self.blocks:
            if b[0] == "h": body.append(f"<h{b[1]}>{inline(b[2])}</h{b[1]}>")
            elif b[0] == "p": body.append(f"<p>{inline(b[1])}</p>")
            elif b[0] == "ul": body.append("<ul>" + "".join(f"<li>{inline(i)}</li>" for i in b[1]) + "</ul>")
            elif b[0] == "pre": body.append(f"<pre>{html.escape(b[1])}</pre>")
            elif b[0] == "img": body.append(f"<figure><img src='{html.escape(b[1])}' style='max-width:100%'>"
                                            f"<figcaption>{inline(b[2])}</figcaption></figure>")
            elif b[0] == "table":
                body.append("<table><tr>" + "".join(f"<th>{inline(c)}</th>" for c in b[1]) + "</tr>" +
                            "".join("<tr>" + "".join(f"<td>{inline(str(c))}</td>" for c in r) + "</tr>" for r in b[2]) +
                            "</table>")
        css = ("body{font-family:Calibri,Carlito,'Segoe UI',Arial,sans-serif;max-width:850px;margin:30px auto;"
               "font-size:11pt;line-height:1.4;color:#1a202c}h1{color:#1a365d;border-bottom:2px solid #1a365d}"
               "h2{color:#2a4365;margin-top:26px}table{border-collapse:collapse;margin:8px 0 14px;font-size:9.5pt}"
               "th,td{border:1px solid #a0aec0;padding:3px 7px}th{background:#ebf4ff}pre{background:#f7fafc;"
               "border:1px solid #e2e8f0;padding:8px;font-size:8.5pt;white-space:pre-wrap}"
               "code{background:#edf2f7;padding:0 3px}@media print{h2{page-break-after:avoid}table{page-break-inside:avoid}}")
        return (f"<!DOCTYPE html><html><head><meta charset='utf-8'><title>{html.escape(title)}</title>"
                f"<style>{css}</style></head><body>" + "\n".join(body) + "</body></html>")


def read_platform(path):
    info = {}
    if os.path.exists(path):
        for line in open(path, encoding="utf-8", errors="replace"):
            if ":" in line:
                k, v = line.split(":", 1)
                info[k.strip()] = v.strip()
    return info


def read_gprof(path):
    """Top lines of the gprof flat profile: (% time, self seconds, calls, short name)."""
    rows = []
    if not os.path.exists(path):
        return rows
    pat = re.compile(r"^\s*([\d.]+)\s+([\d.]+)\s+([\d.]+)\s+(?:(\d+)\s+[\d.]+\s+[\d.]+\s+)?(\S.*)$")
    for ln in open(path, encoding="utf-8", errors="replace"):
        m = pat.match(ln)
        if not m or float(m.group(1)) <= 0:
            continue
        name = m.group(5).split("(")[0]
        if "<" in name:
            name = name.split("<")[0] + "<...>"
        rows.append((m.group(1), m.group(3), m.group(4) or "-", name))
        if len(rows) >= 6:
            break
    return rows


def main(csv_path, platform_path, gprof_path, out):
    rows = list(csv.DictReader(open(csv_path, newline="")))
    by = {}
    for r in rows:
        by.setdefault(r["tier"], []).append(r)
    plat = read_platform(platform_path)
    tu = {t: min(float(r["ns_per_update"]) for r in by[t]) * 1e-9 for t in by}
    best = {t: min(by[t], key=lambda r: float(r["total_s"])) for t in by}
    bw = None
    m = re.search(r"gbs_with_write_allocate=([\d.]+)", open(platform_path, errors="replace").read()) if os.path.exists(platform_path) else None
    if m:
        bw = float(m.group(1))

    d = Doc()
    graphs = os.path.join(os.path.dirname(os.path.abspath(out)), "graphs")

    def graph(name, caption):
        if os.path.exists(os.path.join(graphs, name)):
            d.img("graphs/" + name, caption)
    d.h(1, "SmogCast — 04 Baseline Performance")
    group = os.environ.get("GROUP", "[GROUP NAME]")
    author = os.environ.get("AUTHOR", "[Member 4]")
    d.p(f"CC425 PDC · CCP-1 · Phase 1, Activity A1.4 (CLO3 → PLO3) · Group: **{group}** · Prepared by: **{author}** with the whole team")
    d.p("All numbers below were measured on our own machine by `scripts/benchmark.sh` and turned into tables by "
        "`tools/make_report04.py`; nothing was typed by hand. Raw data: `" + os.path.basename(csv_path) + "`.")

    d.h(2, "1. Platform and build")
    d.table(["Item", "Value"], [
        ["Date of measurement", plat.get("Date", "-")], ["Operating system", plat.get("OS", "-")],
        ["CPU", plat.get("Model name", "-")], ["Logical CPUs", plat.get("CPU(s)", "-")],
        ["Cores per socket / threads per core", f"{plat.get('Core(s) per socket', '-')} / {plat.get('Thread(s) per core', '-')}"],
        ["Caches L1d / L2 / L3", f"{plat.get('L1d cache', '-')} / {plat.get('L2 cache', '-')} / {plat.get('L3 cache', '-')}"],
        ["RAM", plat.get("Mem", "-").split()[0] if plat.get("Mem") else "-"],
        ["GPU", "not used in Phase 1 (serial baseline)"],
        ["Compiler", plat.get("Compiler", "-")], ["Flags", plat.get("Flags", "-O2 -std=c++17")],
        ["Single-core memory bandwidth (triad, `./bandwidth`)", f"{bw:.1f} GB/s" if bw else "-"]])

    d.h(2, "2. Measurement methodology")
    d.ul([
        "**Timer:** `std::chrono::steady_clock` (monotonic wall clock; it never jumps when the system clock changes). "
        "Its tick is printed by the program (1 ns on Linux); our shortest timed run is "
        f"≈ {min(float(r['total_s']) for r in rows):.1f} s, so timer resolution is negligible.",
        "**Timed regions:** (1) TOTAL = from program start to the last output file written — this is the quantity R1 limits; "
        "(2) separate sub-timers for setup, hourly inputs, boundary fill, stencil, reductions and output I/O. "
        "Only the stencil time is used for ns per cell update.",
        "**Inputs:** fixed seed 2026, team placeholder generator (assumption A10); tier S with 16 members (full 48 h), "
        "tier M with 2 members (full 48 h), tier L with 1 member for 3 simulated hours (enough to measure cost per update outside cache).",
        "**Repetitions:** one warm-up run (discarded: page faults, cold caches), then 5 runs (S) and 3 runs (M, L). "
        "We report the **average execution time** of the timed runs, the **minimum** (best estimate of the true cost, least "
        "disturbed by other programs) and the **median** (typical run).",
        "**Conditions:** same binary, laptop on mains power, other applications closed, no other heavy job running.",
        "**Determinism check:** the final-field checksum must be identical in every repetition.",
        "**Build:** `make` → `g++ -O2 -std=c++17 -Wall -Wextra`. No `-march=native`, so the compiler does not fuse "
        "multiply-adds; the per-cell arithmetic is therefore identical in our serial and parallel CPU builds."])

    d.h(2, "3. Measured timings")
    tab = []
    for t in ("S", "M", "L"):
        if t not in by:
            continue
        tot = sorted(float(r["total_s"]) for r in by[t])
        r0 = by[t][0]
        mem = int(r0["members"])
        what = f"{mem} member{'s' if mem > 1 else ''} × {r0['hours']} h, {len(tot)} runs"
        tab.append([t, what, f"{statistics.mean(tot):.3f}", f"{tot[0]:.3f}", f"{statistics.median(tot):.3f}",
                    f"{tot[-1]:.3f}", f"{100*(tot[-1]-tot[0])/tot[0]:.1f} %", f"{tu[t]*1e9:.3f}"])
    d.table(["Tier", "What was run", "Average execution time (s)", "Min (s)", "Median (s)", "Max (s)",
             "Spread", "ns / cell update"], tab)
    same = all(len({r["checksum"] for r in by[t]}) == 1 for t in by)
    d.p(f"Checksums identical across repetitions for every tier: **{'YES' if same else 'NO — investigate!'}**")
    if "M" in best:
        per_member = float(best["M"]["total_s"]) / int(best["M"]["members"])
        d.p(f"Tier M costs **{per_member:.2f} s per member**, so the full 16-member M product would take about "
            f"**{16*per_member:.0f} s** serially (members are independent, so time is linear in members).")
    graph("g1_repeated_runs.png", "Every timed run of each tier (dots) and the average execution time (black line).")

    d.h(2, "4. Profile: where the time goes")
    brk = []
    for t in ("S", "M", "L"):
        if t not in best:
            continue
        r = best[t]
        T = float(r["total_s"])
        parts = [float(r[k]) for k in ("setup_s", "inputs_s", "boundary_s", "stencil_s", "reduce_s", "output_s")]
        brk.append([t] + [f"{100*x/T:.1f} %" for x in parts])
    d.table(["Tier", "Setup", "Hourly inputs", "Boundary", "Stencil", "Reductions", "Output I/O"], brk)
    gp = read_gprof(gprof_path)
    if gp:
        d.p("gprof flat profile, tier M, 1 member (`make profile`):")
        d.table(["% time", "Self seconds", "Calls", "Function"], [list(x) for x in gp])
    st_m = 100 * float(best["M"]["stencil_s"]) / float(best["M"]["total_s"]) if "M" in best else float("nan")
    io_max = max(100 * float(best[t]["output_s"]) / float(best[t]["total_s"]) for t in best)
    d.ul([
        f"**Hotspot:** `step_stencil` takes {st_m:.1f} % of the tier-M run. It is the first thing to parallelise.",
        "**Hourly inputs** (wind and emission fields, one `sin`/`cos` per cell per hour) are visible at tier S because "
        "S has only 25 steps per hour; at M (109) and L (320) steps per hour they shrink. gprof under-reports them because "
        "time spent inside the shared maths library is not sampled — our manual timers catch it.",
        "**Reductions** run once per hour, so their share falls as steps per hour rise.",
        f"**Output I/O** is at most {io_max:.1f} % of any run; it stays serial and sets the Amdahl ceiling (section 6)."])
    graph("g2_time_breakdown.png", "Share of the run time spent in each part of the program (fastest run of each tier).")

    d.h(2, "5. Work, memory and communication model")
    d.p(f"Counting the operations in `step_stencil` per cell: diffusion 6, advection 6, bracket 4, update 2 = **{FLOPS} flops**. "
        f"Memory per cell: read C, u, v, S (4 × 8 B) + write C_next (8 B) + write-allocate read (8 B) = **{BYTES} bytes**. "
        f"Arithmetic intensity = {FLOPS}/{BYTES} = **{FLOPS/BYTES:.3f} flop/byte**. Modern CPUs can do ≈ 10 or more flops per byte of DRAM "
        "bandwidth, so whenever the arrays do not fit in cache this stencil is **memory-bound** (roofline reasoning).")
    d.p("Model: **T_stencil = members × n² × steps × t_u**, where t_u is the cost per cell update.")
    rows_c = []
    for t in tu:
        n = TIERS[t][1]
        ws = 5 * (n + 2) ** 2 * 8 / 1e6
        rows_c.append([t, f"{ws:.1f} MB", f"{tu[t]*1e9:.3f}", f"{FLOPS/(tu[t]*1e9):.2f}", f"{BYTES/(tu[t]*1e9):.1f}"])
    d.table(["Tier", "Working set (C, C_next, u, v, S)", "ns / update", "Achieved GFLOP/s", "Achieved GB/s (model bytes)"], rows_c)
    if bw:
        d.p(f"Our measured single-core triad bandwidth is **{bw:.1f} GB/s**. If a tier's 'achieved GB/s' is close to this value, "
            "that tier is limited by DRAM bandwidth, not by arithmetic.")
    if "S" in tu:
        pr = []
        for t in ("M", "L"):
            if t not in by:
                continue
            r = min(by[t], key=lambda x: float(x["stencil_s"]))
            U = updates(t, float(r["hours"]), int(r["members"]))
            pred, meas = U * tu["S"], float(r["stencil_s"])
            pr.append([t, f"{U:.3e}", f"{pred:.3f}", f"{meas:.3f}", f"{100*(pred-meas)/meas:+.1f} %"])
        d.p(f"**Prediction test.** We calibrate t_u on tier S (all data in cache: t_u = {tu['S']*1e9:.3f} ns) and predict the larger tiers:")
        d.table(["Tier", "Cell updates", "Predicted stencil time (s)", "Measured (s)", "Error"], pr)
        d.p("A negative error means the real run was slower than predicted: the larger working set no longer fits in the "
            "fast caches, so each update waits longer for memory. This is the effect our model must include for L and XL.")
    d.p("**Communication model (for Phase 2).** MPI halo exchange with 1-D strips: each step every rank sends and receives "
        f"one row ({8} n bytes) to each neighbour: T_halo = 2(α + 8n/β), assumed α = {ALPHA*1e6:.0f} µs, β = {BETA/1e9:.0f} GB/s. "
        "Hourly Allreduce of 9 × 7 numbers costs ≈ log₂P · α (latency-bound). CUDA: hourly upload of u, v, S = 3 × 8n² bytes "
        f"over PCIe ≈ {PCIE/1e9:.0f} GB/s.")
    t_ref = tu.get("L", tu.get("M", 2e-9))
    cm = []
    for t in ("M", "L", "XL"):
        dx, n, sph = TIERS[t]
        th = 2 * (ALPHA + 8 * n / BETA)
        tc = n * n / 4 * t_ref
        cm.append([t, f"{2*8*n/1e3:.1f} KB", f"{th*1e6:.1f} µs", f"{tc*1e6:.0f} µs", f"{100*th/tc:.1f} %",
                   f"{3*8*n*n/PCIE*1e3:.1f} ms", f"{n*n*sph*BYTES/GPU_BW*1e3:.0f} ms"])
    d.table(["Tier", "Halo bytes per step per rank (P = 4)", "Halo time per step", "Compute per step per rank", "Comm : compute",
             "CUDA upload per hour", "GPU compute per hour (300 GB/s)"], cm)

    d.h(2, "6. Amdahl's law: serial-fraction bound")
    if "M" in best:
        r = best["M"]
        T = float(r["total_s"])
        fa = 1 - float(r["stencil_s"]) / T
        fb = float(r["output_s"]) / T
        d.p(f"From the tier-M breakdown: if **only the stencil** is parallelised, the serial fraction is f = {fa:.4f}; "
            f"if stencil, boundary, inputs and reductions are all parallelised and only output stays serial, f = {fb:.4f}. "
            "Amdahl: S(p) = 1 / (f + (1 − f)/p), maximum 1/f.")
        d.table(["Processors p", "Bound, stencil only", "Bound, all grid loops"],
                [[p, f"{1/(fa+(1-fa)/p):.2f}", f"{1/(fb+(1-fb)/p):.2f}"] for p in (2, 4, 8, 16, 32)] +
                [["∞", f"{1/fa:.1f}", f"{1/fb:.1f}"]])
        graph("g3_amdahl.png", "Amdahl's law limit for our two serial fractions, compared with perfect speedup.")
        d.p("Amdahl assumes the parallel part scales perfectly. For a memory-bound stencil the real limit is often lower: "
            "once all cores together saturate the memory bus, adding cores stops helping (bandwidth bound).")

    d.h(2, "7. Can a serial run meet the deadline? (R1)")
    ratio = float(best["M"]["total_s"]) / float(best["M"]["stencil_s"]) if "M" in best else 1.1
    fz = []
    for t in ("M", "L", "XL"):
        src = t if t in tu else ("L" if "L" in tu else "M")
        for mbr in (16, 32):
            T = updates(t, 48, mbr) * tu[src] * ratio
            need = T / BUDGET_S
            fz.append([t, mbr, f"{updates(t,48,mbr):.2e}", f"{T/60:.1f} min" if T < 7200 else f"{T/3600:.1f} h",
                       "yes" if need <= 1 else "**NO**", "-" if need <= 1 else f"{need:.1f}×"])
    d.p("Compute budget 50 min (assumption A3). XL uses the L cost per update (both exceed the cache); non-stencil overhead "
        "is scaled from the tier-M total/stencil ratio.")
    d.table(["Tier", "Members", "Cell updates", "Predicted serial time", "Fits in 50 min?", "Speedup needed"], fz)
    graph("g4_deadline.png", "Predicted time on one core for the full 48-hour forecast, compared with the 50-minute budget.")

    d.h(2, "8. Falsifiable predictions for Phase 2")
    preds = []
    if "M" in best:
        r = best["M"]
        T = float(r["total_s"])
        fb = float(r["output_s"]) / T
        s4 = 1 / (fb + (1 - fb) / 4)
        preds.append(f"**OpenMP, 4 threads, tier M:** speedup between {0.75*s4:.1f}× and {s4:.1f}×. "
                     f"Falsified if below {0.5*s4:.1f}× (would indicate false sharing, too many barriers or bandwidth saturation).")
        preds.append("**OpenMP, tiers L/XL:** speedup flattens before 4× because the stencil becomes memory-bound; "
                     "falsified if L scales as well as M.")
        preds.append("**MPI ensemble distribution, 4 ranks, 16 members, tier M:** ≥ 3.6× (4 members per rank, one reduction at the end).")
        n_m = TIERS["M"][1]
        cc = 100 * 2 * (ALPHA + 8 * n_m / BETA) / (n_m * n_m / 4 * tu["M"])
        preds.append(f"**MPI domain decomposition, 4 ranks, tier M:** about {cc:.0f} % slower than OpenMP on the same cores "
                     f"(halo exchange ≈ {cc:.0f} % of compute per step, section 5).")
    if "L" in tu:
        g = BYTES / GPU_BW
        preds.append(f"**CUDA, tier L:** stencil ≈ {tu['L']/g:.0f}× faster than one CPU core "
                     f"({tu['L']*1e9:.2f} ns vs ≈ {g*1e9:.2f} ns per update at 300 GB/s) if fields stay on the GPU; "
                     "falsified if transfers dominate the profile.")
    preds.append("**CUDA, tier S:** less than 3× (only 14,400 cells → GPU mostly idle; kernel-launch overhead comparable to work) "
                 "→ tier S quick-look should stay serial.")
    d.ul(preds)

    d.h(2, "9. Bottlenecks and conclusions")
    ok_cfg = [f"{r[0]}×{r[1]}" for r in fz if r[4] == "yes"]
    bad_cfg = [f"{r[0]}×{r[1]} (needs {r[5]})" for r in fz if r[4] != "yes"]
    d.ul(["The 5-point stencil is the hotspot and is perfectly data-parallel within a step (A1.2).",
          "Its arithmetic intensity (0.375 flop/byte) makes it memory-bound when the arrays leave the cache (tiers L, XL).",
          "On this machine a serial run fits the 50-minute budget for: " + (", ".join(ok_cfg) or "none") +
          ". It does not fit for: " + (", ".join(bad_cfg) or "none") + ". This is the central trade-off of the project.",
          f"Output I/O (at most {io_max:.1f} % of a run) and the final probability map stay serial; they set the Amdahl ceiling."])

    with open(out + ".md", "w", encoding="utf-8") as f:
        f.write(d.md())
    with open(out + ".html", "w", encoding="utf-8") as f:
        f.write(d.html("SmogCast 04 Baseline Performance"))
    print(f"wrote {out}.md and {out}.html")


if __name__ == "__main__":
    if len(sys.argv) != 5:
        print(__doc__)
        sys.exit(2)
    main(*sys.argv[1:])
