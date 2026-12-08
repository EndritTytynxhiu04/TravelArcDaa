# Trigger Arc TSP solver

Simulated-annealing solver for the Trigger Arc TSP (MESS 2024 competition problem).

## Files

| File | What it does |
|---|---|
| `solver.cpp` | The solver (C++20, no external libraries) |
| `checker.py` | Independent solution checker: validity + cost, written straight from the problem definition |
| `compare.py` | Checks every tour in a results folder with `checker.py` and compares with the published best costs |
| `run_all.sh` | Runs the solver on all 55 competition instances in parallel |
| `lower_bound.py` | Proven lower bound per instance (assignment relaxation, Hungarian algorithm): how much better the optimum could possibly be |
| `tests/slide8.txt` | 5-node example from the competition slides (optimal cost 62) |
| `data/` | Instances and best-known costs (downloaded, see Credits) |

## Build (Windows, Visual Studio C++ tools)

```
cmd /c '"C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat" && cl /O2 /std:c++20 /EHsc solver.cpp /Fe:solver.exe'
```

On Linux/macOS: `g++ -O2 -std=c++20 solver.cpp -o solver`

## Run

```
solver.exe INSTANCE [--time SEC] [--seed N] [--out FILE] [--init FILE] [--t0 SCALE] [--tend RATIO] [--cycles N] [--threads N]
python checker.py INSTANCE FILE_WITH_TOUR
./run_all.sh 60 6                      # all instances, 60 s each, 6 at a time, 1 thread each
./run_all.sh 20 1 7 results_mt 10      # one instance at a time, 10 parallel searches, 20 s each
python compare.py results              # verify + compare; several folders = best tour per instance
python lower_bound.py                  # how far below best/summary.csv the optimum can be at most
```

The solver re-prices its final tours from scratch and exits with code 3 if that disagrees with
its incremental bookkeeping (a built-in self-check).

## Results (55 MESS 2024 instances, Intel i5-1334U)

Compared with the best costs submitted during the competition (3-hour runs per instance).
Every tour was re-checked with `checker.py`.

| Setting | Better | Equal | Worse | Average gap |
|---|---|---|---|---|
| 1 search × 60 s | 32 | 12 | 11 | −0.07 % |
| 10 searches × 20 s | 35 | 16 | 4 | −0.38 % |
| Best of all runs (`best/summary.csv`) | 36 | 17 | 2 | −0.50 % |

The GRASP in arXiv:2508.08477 reports average gaps of +0.77 % and +0.40 % on the two instance sets
with 60 s per instance. Still behind: grf14 (+1.25 %), grf21 (+0.76 %).

A tour is the node order starting at depot 0, comma separated; the arc back to 0 is implied.

## How it works

- **Cost evaluation.** The cost of the arc at tour position k comes from the most recent earlier
  tour arc that triggers it. The solver keeps a dense trigger→target table and walks backwards from
  position k until it hits a trigger, so it never scans relations whose trigger is not in the tour.
- **Incremental.** A move only changes arcs from some position p onward; arcs before p keep their
  cost (their predecessors are unchanged), so only the suffix is re-evaluated.
- **Early rejection.** Arc costs are non-negative, so evaluation stops as soon as the running total
  passes the simulated-annealing acceptance threshold.
- **Moves.** Relocate a segment of 1–3 nodes (sometimes longer), swap two nodes, reverse a segment
  (dense graphs only). Moves are drawn from existing arcs, which matters on sparse instances.
- **Start.** Randomized Warnsdorff depth-first search for a Hamiltonian cycle.
- **Search.** Simulated annealing with a time-based geometric cooling schedule; the temperature is
  calibrated from sampled move costs, so no per-instance tuning is needed.

## Credits

- Problem: C. Cerrone, R. Cerulli, S. Ceschia, A. Schaerf — MESS 2024 competition.
- The move set and the idea of full trigger-aware evaluation follow J. Salvà Soler and
  G. de Lambertye, *A Fast GRASP Metaheuristic for the Trigger Arc TSP with MIP-Based Construction
  and Multi-Neighborhood Local Search*, arXiv:2508.08477 (2025). No code was taken from their
  repository; the instances and the best-known costs (`data/competition_solutions.csv`) come from
  https://github.com/jsalvasoler/trigger_arc_tsp (MIT license).
