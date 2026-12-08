"""Verify solver tours with checker.py and compare them with the published best costs.
Usage: python compare.py [RESULTS_DIR=results ...]   (several dirs: best tour per instance)
Writes RESULTS_DIR/summary.csv (instance_name,tour,cost) for the first dir given.
"""
import csv
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
from checker import evaluate, find_instance, parse_tour, read_instance  # noqa: E402

dirs = sys.argv[1:] or ["results"]
with open(os.path.join(HERE, "data", "competition_solutions.csv"), encoding="utf-8") as f:
    known = {r["instance_name"]: float(r["cost"]) for r in csv.DictReader(f)}

rows, gaps, better, equal, worse, missing = [], [], 0, 0, 0, []
for name in sorted(known, key=lambda s: int(s[3:])):
    path = find_instance(os.path.join(HERE, "data", "instances"), name)
    inst = read_instance(path)
    best = None
    for d in dirs:
        tour_file = os.path.join(d, name + ".tour")
        if not os.path.exists(tour_file):
            continue
        tour = parse_tour(tour_file)
        ok, cost = evaluate(inst, tour)
        if not ok:
            print(f"{name}: INVALID tour in {d}: {cost}")
            continue
        if best is None or cost < best[0]:
            best = (cost, tour)
    if best is None:
        missing.append(name)
        continue
    cost, tour = best
    gap = (cost - known[name]) / known[name] * 100
    gaps.append(gap)
    better += cost < known[name] - 0.005
    equal += abs(cost - known[name]) <= 0.005
    worse += cost > known[name] + 0.005
    rows.append((name, ",".join(map(str, tour)), f"{cost:.2f}"))
    print(f"{name:>7}  mine={cost:9.2f}  best_known={known[name]:9.2f}  gap={gap:+6.2f}%")

if gaps:
    print(f"\n{len(gaps)} instances: {better} better, {equal} equal, {worse} worse than best known")
    print(f"average gap {sum(gaps) / len(gaps):+.3f}%   (negative = better than the published best)")
if missing:
    print("no result for:", " ".join(missing))
with open(os.path.join(dirs[0], "summary.csv"), "w", newline="", encoding="utf-8") as f:
    w = csv.writer(f)
    w.writerow(["instance_name", "tour", "cost"])
    w.writerows(rows)
