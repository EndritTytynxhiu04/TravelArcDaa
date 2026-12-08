"""Independent checker for Trigger Arc TSP solutions.

Usage:
  python checker.py INSTANCE "0,3,1,2"          check one tour (or a file holding it)
  python checker.py --csv SOLUTIONS.csv DIR     check every row "name,tour,cost" against DIR/**/name.txt

A tour is the node order starting at depot 0; the closing arc back to 0 is implied.
Cost rule (MESS 2024): an arc costs c(r) for the relation r whose trigger arc is the
last one traversed before it, otherwise its base cost.
"""
import csv
import glob
import os
import sys


def read_instance(path):
    with open(path, encoding="utf-8") as f:
        tokens = f.read().split()
    n, m, r = int(tokens[0]), int(tokens[1]), int(tokens[2])
    p = 3
    arc_id, base = {}, {}
    for _ in range(m):
        i, u, v, c = int(tokens[p]), int(tokens[p + 1]), int(tokens[p + 2]), float(tokens[p + 3])
        arc_id[(u, v)] = i
        base[i] = c
        p += 4
    rels = {}  # target arc id -> list of (trigger arc id, cost)
    for _ in range(r):
        trig, targ, c = int(tokens[p + 1]), int(tokens[p + 4]), float(tokens[p + 7])
        rels.setdefault(targ, []).append((trig, c))
        p += 8
    return n, arc_id, base, rels


def evaluate(instance, tour):
    """Return (ok, cost_or_error_message)."""
    n, arc_id, base, rels = instance
    if len(tour) != n or sorted(tour) != list(range(n)):
        return False, f"tour must visit each of the {n} nodes exactly once"
    if tour[0] != 0:
        return False, "tour must start at depot 0"
    arcs = []
    for k in range(n):
        u, v = tour[k], tour[(k + 1) % n]
        if (u, v) not in arc_id:
            return False, f"arc ({u},{v}) does not exist"
        arcs.append(arc_id[(u, v)])
    position = {a: k for k, a in enumerate(arcs)}
    total = 0.0
    for k, a in enumerate(arcs):
        cost, last = base[a], -1
        for trig, c in rels.get(a, ()):
            pt = position.get(trig, -1)
            if last < pt < k:
                cost, last = c, pt
        total += cost
    return True, total


def parse_tour(text):
    if os.path.isfile(text):
        with open(text, encoding="utf-8") as f:
            text = f.read()
    return [int(x) for x in text.replace(",", " ").split()]


def find_instance(directory, name):
    hits = glob.glob(os.path.join(directory, "**", name + ".txt"), recursive=True)
    return hits[0] if hits else None


def main(argv):
    if len(argv) == 4 and argv[1] == "--csv":
        bad = 0
        with open(argv[2], encoding="utf-8") as f:
            rows = list(csv.DictReader(f))
        for row in rows:
            path = find_instance(argv[3], row["instance_name"])
            if not path:
                print(f"{row['instance_name']}: instance file not found"); bad += 1; continue
            ok, res = evaluate(read_instance(path), parse_tour(row["tour"]))
            claimed = float(row["cost"])
            match = ok and abs(res - claimed) < 0.006
            bad += not match
            shown = f"{res:.4f}" if ok else res
            print(f"{row['instance_name']:>8}: {'OK  ' if match else 'FAIL'} computed={shown} claimed={claimed}")
        print(f"{len(rows) - bad}/{len(rows)} match")
        return 1 if bad else 0
    if len(argv) == 3:
        ok, res = evaluate(read_instance(argv[1]), parse_tour(argv[2]))
        print(f"valid, cost = {res:.4f}" if ok else f"INVALID: {res}")
        return 0 if ok else 1
    print(__doc__)
    return 2


if __name__ == "__main__":
    sys.exit(main(sys.argv))
