# SmogCast - CC425 PDC Project (Phase 1)

This project forecasts PM2.5 (smog) in Lahore for the next 48 hours.
In Phase 1 we made a serial (non-parallel) C++ program and studied how to make it parallel.

## Group Members

| Name | Roll No. |
|---|---|
| Rashk-e-Falak | F2023266461 |
| Midhat Akram | F2023266451 |

## Files

- `01_Problem_Analysis.pdf` - problem, stakeholders, requirements and assumptions
- `02_Decomposition_Design.pdf` - how we will split the work for OpenMP, MPI and CUDA
- `03_Serial_Baseline/` - our C++ code, tests and sample output
- `04_Baseline_Performance.pdf` - timing results and performance model
- `Contribution_Log.pdf` - work done by each member

## How to Run

You need Linux or WSL (Ubuntu) with g++:

```
sudo apt install build-essential
```

Then:

```
cd 03_Serial_Baseline
make
./tests
./serial --tier S --members 16
```

`./tests` should print `15 passed, 0 failed`.

Without make:

```
g++ -O2 -std=c++17 -o serial src/serial.cpp src/forecast.cpp src/model.cpp
```

## Program Options

- `--tier S/M/L/XL` - grid size (S = 1 km, M = 250 m, L = 100 m, XL = 50 m)
- `--members N` - number of ensemble members (default 16)
- `--hours H` - number of hours (default 48)

## Output

The program saves its results in the `out_S` folder (district averages, top-20 hotspots, probability map and checksums) and prints how much time each part took.

## Input Data

The instructor's data is not available yet, so we use our own simple data generator inside `src/model.cpp`.

## AI Use

We took help from AI (Claude) to understand the project and to write the code.
We ran everything on our own laptop, checked the results and studied all of it for the viva.
