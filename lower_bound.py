"""Proven lower bound for each instance: no tour can cost less than this.

Every arc costs at least m(a) = min(base cost, cheapest relation targeting a). Any tour is an
assignment (each node one successor, one predecessor), so the cheapest assignment under m is a
lower bound on the optimum. Solved exactly with the Hungarian algorithm, O(n^3).

Usage: python lower_bound.py [SUMMARY_CSV=best/summary.csv]
"""
import csv
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
from checker import find_instance, read_instance  # noqa: E402

INF = float("inf")


def hungarian(cost):
    """Minimum-cost perfect assignment of a square matrix (potentials method, 1-indexed)."""
    n = len(cost)
    u, v, p, way = [0.0] * (n + 1), [0.0] * (n + 1), [0] * (n + 1), [0] * (n + 1)
    for i in range(1, n + 1):
        p[0], j0 = i, 0
        minv, used = [INF] * (n + 1), [False] * (n + 1)
        while True:
            used[j0] = True
            i0, delta, j1 = p[j0], INF, 0
            row = cost[i0 - 1]
            for j in range(1, n + 1):
                if not used[j]:
                    cur = row[j - 1] - u[i0] - v[j]
                    if cur < minv[j]:
                        minv[j], way[j] = cur, j0
                    if minv[j] < delta:
                        delta, j1 = minv[j], j
            for j in range(n + 1):
                if used[j]:
                    u[p[j]] += delta
                    v[j] -= delta
                else:
                    minv[j] -= delta
            j0 = j1
            if p[j0] == 0:
                break
        while j0:
            j1 = way[j0]
            p[j0] = p[j1]
            j0 = j1
    return sum(cost[p[j] - 1][j - 1] for j in range(1, n + 1))


def assignment_bound(inst):
    n, arc_id, base, rels = inst
    big = 1e9  # missing arc; never chosen because a tour exists
    cost = [[big] * n for _ in range(n)]
    for (a, b), i in arc_id.items():
        cost[a][b] = min([base[i]] + [c for _, c in rels.get(i, ())])
    return hungarian(cost)


def main():
    summary = sys.argv[1] if len(sys.argv) > 1 else os.path.join(HERE, "best", "summary.csv")
    with open(summary, encoding="utf-8") as f:
        mine = {r["instance_name"]: float(r["cost"]) for r in csv.DictReader(f)}
    gaps = []
    for name in sorted(mine, key=lambda s: int(s[3:])):
        lb = assignment_bound(read_instance(find_instance(os.path.join(HERE, "data", "instances"), name)))
        gap = (mine[name] - lb) / mine[name] * 100
        gaps.append(gap)
        print(f"{name:>7}  best_found={mine[name]:9.2f}  lower_bound={lb:9.2f}  room_left<={gap:5.1f}%")
    print(f"\naverage: the optimum is at most {sum(gaps) / len(gaps):.1f}% below our tours "
          f"(range {min(gaps):.1f}%..{max(gaps):.1f}%)")


if __name__ == "__main__":
    main()
