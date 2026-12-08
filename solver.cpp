// Trigger Arc TSP solver (MESS 2024 competition problem)
//
// Finds a cheap round trip from depot 0 through every node, where using a "trigger" arc changes
// the cost of a "target" arc used later in the tour. Only the most recent trigger counts.
//
// Method: simulated annealing over node orders, with several independent searches in parallel.
// The move set (relocate, swap, 2-opt) follows Salva Soler & de Lambertye, arXiv:2508.08477.
// What is different:
//   1. An arc's cost is found by walking back to the most recent tour arc that triggers it,
//      using a dense trigger table, instead of scanning all of the arc's relations.
//   2. After a move, only the tour from the first changed arc onward is re-priced.
//   3. Pricing stops as soon as the running total passes the acceptance threshold.
//   4. Moves are built from existing arcs only (essential on sparse graphs).
//   5. No MIP solver is needed.
//
// Build:  cl /O2 /std:c++20 /EHsc solver.cpp      or      g++ -O2 -std=c++20 solver.cpp -o solver
// Usage:  solver INSTANCE [--time SEC] [--seed N] [--threads N] [--out FILE] [--init FILE]
//                         [--t0 SCALE] [--tend RATIO] [--cycles N]
#include <algorithm>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <numeric>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

using namespace std;
using Clock = chrono::steady_clock;

// Search parameters that are not worth exposing on the command line.
constexpr int kRelocatePercent = 60;         // share of proposed moves that relocate a segment
constexpr int kSwapPercent = 25;             // share that swap two nodes; the rest reverse a segment
constexpr double kDenseShare = 0.3;          // "dense" = more than 30% of all possible arcs exist
constexpr int kCalibrationMoves = 2000;      // moves sampled to pick the starting temperature
constexpr int kCycleSearchAttempts = 20;     // tries to find a valid starting round trip
constexpr long long kCycleSearchSteps = 200000;  // step budget per try

const char* kUsage =
    "usage: solver INSTANCE [--time SEC] [--seed N] [--threads N] [--out FILE] [--init FILE]\n"
    "                       [--t0 SCALE] [--tend RATIO] [--cycles N]\n";

[[noreturn]] static void die(const string& message) {
    fprintf(stderr, "%s\n", message.c_str());
    exit(2);
}

static double secondsSince(Clock::time_point start) {
    return chrono::duration<double>(Clock::now() - start).count();
}

// ============================================================================ random numbers

// SplitMix64: tiny, fast, and plenty good for a search heuristic.
struct Rng {
    uint64_t state;

    uint64_t next() {
        uint64_t z = (state += 0x9E3779B97F4A7C15ull);
        z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
        z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
        return z ^ (z >> 31);
    }
    int below(int k) { return (int)((next() >> 33) % (uint64_t)k); }                       // [0, k)
    double unit() { return ((next() >> 11) + 0.5) * (1.0 / 9007199254740992.0); }          // (0, 1)
};

// ============================================================================ instance

struct Instance {
    int n = 0;                       // number of nodes; node 0 is the depot
    int arcs = 0;                    // number of arcs; arc ids are 0 .. arcs-1
    int missingArc = 0;              // id standing for "no arc between these nodes" (= arcs)
    int tableWidth = 0;              // arcs + 1, so the missing-arc id has a row and a column too
    vector<int> arcBetween;          // arcBetween[u * n + v] = id of arc u->v, or missingArc
    vector<double> baseCost;         // per arc id; baseCost[missingArc] = penalty
    vector<double> triggerCost;      // [target * tableWidth + trigger] = cost of target, or -1
    vector<vector<int>> predecessors;  // predecessors[v] = nodes u with an arc u->v
    vector<vector<int>> successors;    // successors[u]   = nodes v with an arc u->v
    double penalty = 0;              // cost of a missing arc: makes any such tour worse than all real ones

    int arc(int u, int v) const { return arcBetween[(size_t)u * n + v]; }
    bool hasArc(int u, int v) const { return arc(u, v) != missingArc; }
    const double* triggerRow(int target) const { return &triggerCost[(size_t)target * tableWidth]; }
};

// Reads whitespace-separated numbers from a file held in memory (instance files reach 150 MB).
class NumberReader {
public:
    explicit NumberReader(const string& path) {
        ifstream file(path, ios::binary);
        if (!file) die("cannot open " + path);
        text_.assign(istreambuf_iterator<char>(file), istreambuf_iterator<char>());
        pos_ = text_.data();
        end_ = pos_ + text_.size();
    }
    int nextInt() { long long v = 0; parse(v, "integer"); return (int)v; }
    double nextDouble() { double v = 0; parse(v, "number"); return v; }

private:
    string text_;
    const char* pos_ = nullptr;
    const char* end_ = nullptr;

    template <class T> void parse(T& value, const char* what) {
        while (pos_ < end_ && (*pos_ == ' ' || *pos_ == '\n' || *pos_ == '\r' || *pos_ == '\t')) ++pos_;
        auto result = from_chars(pos_, end_, value);
        if (result.ec != errc()) die(string("instance file: expected an ") + what);
        pos_ = result.ptr;
    }
};

// File format: "n arcs relations", then one line per arc "id from to cost", then one line per
// relation "id  triggerId triggerFrom triggerTo  targetId targetFrom targetTo  cost".
static Instance loadInstance(const string& path) {
    NumberReader in(path);
    Instance inst;
    inst.n = in.nextInt();
    inst.arcs = in.nextInt();
    const int relations = in.nextInt();
    inst.missingArc = inst.arcs;
    inst.tableWidth = inst.arcs + 1;
    if ((double)inst.tableWidth * inst.tableWidth > 4e8) die("too many arcs for the dense trigger table");

    inst.arcBetween.assign((size_t)inst.n * inst.n, inst.missingArc);
    inst.baseCost.assign(inst.tableWidth, 0.0);
    inst.predecessors.assign(inst.n, {});
    inst.successors.assign(inst.n, {});
    double maxCost = 0;

    for (int k = 0; k < inst.arcs; ++k) {
        const int id = in.nextInt(), from = in.nextInt(), to = in.nextInt();
        const double cost = in.nextDouble();
        if (id < 0 || id >= inst.arcs || from < 0 || from >= inst.n || to < 0 || to >= inst.n)
            die("instance file: bad arc line");
        inst.arcBetween[(size_t)from * inst.n + to] = id;
        inst.baseCost[id] = cost;
        inst.successors[from].push_back(to);
        inst.predecessors[to].push_back(from);
        maxCost = max(maxCost, cost);
    }

    // The dense table trades memory (58 MB on the largest instance) for one-step lookups.
    inst.triggerCost.assign((size_t)inst.tableWidth * inst.tableWidth, -1.0);
    for (int k = 0; k < relations; ++k) {
        in.nextInt();                                                  // relation id (unused)
        const int trigger = in.nextInt(); in.nextInt(); in.nextInt();  // trigger arc id, from, to
        const int target = in.nextInt(); in.nextInt(); in.nextInt();   // target arc id, from, to
        const double cost = in.nextDouble();
        if (trigger < 0 || trigger >= inst.arcs || target < 0 || target >= inst.arcs)
            die("instance file: bad relation line");
        inst.triggerCost[(size_t)target * inst.tableWidth + trigger] = cost;
        maxCost = max(maxCost, cost);
    }

    inst.penalty = (inst.n + 1) * (maxCost + 1) * 2;
    inst.baseCost[inst.missingArc] = inst.penalty;
    return inst;
}

// ============================================================================ tour cost

// Cost of the arc at tour position k, given the arc ids of the tour in order. The most recent
// earlier arc that triggers it sets its cost; with no trigger before it, its base cost applies.
// Walking backwards stops at the first trigger met, usually after a few steps.
static inline double arcCostAt(const Instance& inst, const int* tourArcs, int k) {
    const double* triggers = inst.triggerRow(tourArcs[k]);
    for (int j = k - 1; j >= 0; --j) {
        const double cost = triggers[tourArcs[j]];
        if (cost >= 0) return cost;
    }
    return inst.baseCost[tourArcs[k]];
}

// A tour plus what is needed to re-price it quickly after a change.
struct Tour {
    vector<int> order;          // order[k] = node at position k; order[0] = 0 (the depot)
    vector<int> position;       // position[node] = k
    vector<int> arcAt;          // arcAt[k] = arc from order[k] to order[k+1] (the last one returns to 0)
    vector<double> costAt;      // cost of arcAt[k] in this tour
    vector<double> costBefore;  // costBefore[k] = costAt[0] + ... + costAt[k-1]; costBefore[n] = total
    int missingArcs = 0;        // non-existent arcs used (only before a valid tour is found)

    double total() const { return costBefore.back(); }
    bool valid() const { return missingArcs == 0; }
};

static Tour priceTour(const Instance& inst, const vector<int>& order) {
    const int n = inst.n;
    Tour tour;
    tour.order = order;
    tour.position.assign(n, 0);
    tour.arcAt.assign(n, 0);
    tour.costAt.assign(n, 0);
    tour.costBefore.assign(n + 1, 0);
    for (int k = 0; k < n; ++k) {
        tour.position[order[k]] = k;
        tour.arcAt[k] = inst.arc(order[k], order[(k + 1) % n]);
        tour.missingArcs += tour.arcAt[k] == inst.missingArc;
    }
    for (int k = 0; k < n; ++k) {
        tour.costAt[k] = arcCostAt(inst, tour.arcAt.data(), k);
        tour.costBefore[k + 1] = tour.costBefore[k] + tour.costAt[k];
    }
    return tour;
}

// ============================================================================ starting tour

// Randomized depth-first search for a valid round trip (a Hamiltonian cycle), using Warnsdorff's
// rule: go next to the neighbour with the fewest unvisited onward options, ties broken at random.
// A step budget stops it from stalling on a hard instance.
class CycleSearch {
public:
    CycleSearch(const Instance& inst, Rng& rng, long long stepBudget)
        : inst_(inst), rng_(rng), stepBudget_(stepBudget) {}

    bool run(vector<int>& orderOut) {
        visited_.assign(inst_.n, 0);
        path_.assign(inst_.n, 0);
        visited_[0] = 1;
        if (!extend(0, 1)) return false;
        orderOut = path_;
        return true;
    }

private:
    const Instance& inst_;
    Rng& rng_;
    long long stepBudget_, steps_ = 0;
    vector<char> visited_;
    vector<int> path_;          // path_[0..depth-1] = nodes placed so far

    bool extend(int u, int depth) {
        if (++steps_ > stepBudget_) return false;
        const bool lastNode = depth + 1 == inst_.n;
        if (depth == inst_.n) return inst_.hasArc(u, 0);       // close the cycle

        vector<pair<int, int>> options;                         // (priority, node)
        for (int v : inst_.successors[u]) {
            if (visited_[v] || v == 0) continue;
            int onward = 0;
            for (int w : inst_.successors[v]) onward += !visited_[w] || (w == 0 && lastNode);
            if (onward == 0 && !lastNode) continue;             // dead end
            options.push_back({onward * 4096 + rng_.below(4096), v});
        }
        sort(options.begin(), options.end());

        for (const auto& option : options) {
            const int v = option.second;
            visited_[v] = 1;
            path_[depth] = v;
            if (extend(v, depth + 1)) return true;
            visited_[v] = 0;
            if (steps_ > stepBudget_) return false;
        }
        return false;
    }
};

static vector<int> startingTour(const Instance& inst, Rng& rng) {
    vector<int> order;
    for (int attempt = 0; attempt < kCycleSearchAttempts; ++attempt)
        if (CycleSearch(inst, rng, kCycleSearchSteps).run(order)) return order;

    fprintf(stderr, "no Hamiltonian cycle found by DFS; starting from a random order with penalties\n");
    order.resize(inst.n);
    iota(order.begin(), order.end(), 0);
    for (int i = inst.n - 1; i > 1; --i) swap(order[i], order[1 + rng.below(i)]);
    return order;
}

// ============================================================================ simulated annealing

struct AnnealingSettings {
    double seconds;     // time for this search
    double t0Scale;     // multiplies the calibrated starting temperature
    double tEndRatio;   // final temperature = starting temperature * tEndRatio
    int cycles;         // > 1 = reheat from the best tour that many times
};

class Annealer {
public:
    Rng rng;
    long long moves = 0, accepted = 0;

    Annealer(const Instance& inst, uint64_t seed)
        : rng{seed}, inst_(inst), n_(inst.n), dense_(inst.arcs > kDenseShare * inst.n * (inst.n - 1)) {
        choices_.reserve(n_);
    }

    void start(const vector<int>& order) {
        current_ = priceTour(inst_, order);
        candOrder_ = current_.order;
        candArcs_ = current_.arcAt;
        candCost_.assign(n_, 0);
    }

    // Runs the search and returns the best tour found; its cost goes to bestCostOut.
    vector<int> run(const AnnealingSettings& settings, double& bestCostOut) {
        const auto startTime = Clock::now();
        vector<int> best = current_.order;
        double bestCost = current_.total();
        const double t0 = settings.t0Scale * calibrateTemperature();
        const double tEnd = t0 * settings.tEndRatio;

        for (int cycle = 0; cycle < settings.cycles; ++cycle) {
            if (cycle > 0) start(best);
            const double cycleStart = secondsSince(startTime);
            const double cycleLength = (settings.seconds - cycleStart) / (settings.cycles - cycle);
            double temperature = t0;

            for (long long it = 0;; ++it) {
                if ((it & 255) == 0) {                          // the clock is slow to read
                    const double progress = (secondsSince(startTime) - cycleStart) / cycleLength;
                    if (progress >= 1) break;
                    temperature = t0 * pow(tEnd / t0, progress);  // geometric cooling
                }
                ++moves;
                const Move move = proposeMove();
                if (!move.ok()) continue;

                // Metropolis rule with the random draw made first: accept when the new cost is
                // below current + T * ln(1/u). Knowing this limit lets pricing stop early.
                const double limit = current_.total() - temperature * log(rng.unit());
                const double cost = priceCandidate(move, limit);
                if (cost < limit) {
                    acceptMove(move);
                    ++accepted;
                    if (cost < bestCost - 1e-9) { bestCost = cost; best = current_.order; }
                } else {
                    rejectMove(move);
                }
            }
        }
        bestCostOut = bestCost;
        return best;
    }

private:
    // A proposed move, already applied to candOrder_: node positions lo..hi changed.
    struct Move {
        int lo = -1, hi = -1;
        bool ok() const { return lo >= 0; }
    };

    const Instance& inst_;
    const int n_;
    const bool dense_;
    Tour current_;
    vector<int> candOrder_;     // candidate node order; equals current_.order between moves
    vector<int> candArcs_;      // candidate arc ids;    equals current_.arcAt between moves
    vector<double> candCost_;   // candidate arc costs, filled from the first changed position
    vector<int> choices_;       // scratch list for picking a move

    Move proposeMove() {
        const int roll = rng.below(100);
        if (roll < kRelocatePercent) return proposeRelocate();
        if (roll < kRelocatePercent + kSwapPercent || !dense_) return proposeSwap();
        return proposeReverse();
    }

    // Moves a run of consecutive nodes to sit right after node u. u is picked among the run's
    // first node's predecessors, so the arc into the run always exists; on a valid tour the
    // other two new arcs are checked here too, so nearly every move is feasible.
    Move proposeRelocate() {
        const vector<int>& order = current_.order;
        const int len = (rng.below(10) == 0) ? 1 + rng.below(max(1, (n_ - 1) / 3))  // 1 in 10: long run
                                             : 1 + rng.below(min(3, n_ - 1));
        const int first = 1 + rng.below(n_ - len);              // run = positions first..last, never the depot
        const int last = first + len - 1;
        const int head = order[first], tail = order[last];
        const int before = order[first - 1], after = order[(last + 1) % n_];
        const bool keepValid = current_.valid();
        if (keepValid && !inst_.hasArc(before, after)) return {};

        choices_.clear();
        for (int u : inst_.predecessors[head]) {
            const int pu = current_.position[u];
            if ((pu >= first && pu <= last) || u == before) continue;   // inside the run, or no change
            if (keepValid && !inst_.hasArc(tail, order[(pu + 1) % n_])) continue;
            choices_.push_back(u);
        }
        if (choices_.empty()) return {};

        const int pu = current_.position[choices_[rng.below((int)choices_.size())]];
        auto o = candOrder_.begin();
        if (pu < first) {
            rotate(o + pu + 1, o + first, o + last + 1);
            return {pu + 1, last};
        }
        rotate(o + first, o + last + 1, o + pu + 1);
        return {first, pu};
    }

    // Swaps node x with a node y that sits right after one of x's predecessors, so x's new
    // incoming arc exists. The other new arcs are checked when the candidate is priced.
    Move proposeSwap() {
        const vector<int>& order = current_.order;
        const int i = 1 + rng.below(n_ - 1), x = order[i];
        choices_.clear();
        for (int w : inst_.predecessors[x]) {
            const int y = order[(current_.position[w] + 1) % n_];
            if (y != 0 && y != x) choices_.push_back(y);
        }
        if (choices_.empty()) return {};
        const int j = current_.position[choices_[rng.below((int)choices_.size())]];
        swap(candOrder_[i], candOrder_[j]);
        return {min(i, j), max(i, j)};
    }

    // 2-opt: reverses the nodes between two positions. Used on dense graphs only, where the
    // reversed arcs usually exist.
    Move proposeReverse() {
        int i = 1 + rng.below(n_ - 1), j = 1 + rng.below(n_ - 1);
        if (i == j) return {};
        if (i > j) swap(i, j);
        reverse(candOrder_.begin() + i, candOrder_.begin() + j + 1);
        return {i, j};
    }

    // Prices the candidate tour. Returns its total, or +infinity once it is sure to reach `limit`.
    double priceCandidate(Move move, double limit) {
        const int firstArc = move.lo - 1;                       // first arc whose endpoints may differ
        for (int k = firstArc; k <= move.hi; ++k) candArcs_[k] = inst_.arc(candOrder_[k], candOrder_[(k + 1) % n_]);
        if (current_.valid())                                   // never trade a valid tour for an invalid one
            for (int k = firstArc; k <= move.hi; ++k)
                if (candArcs_[k] == inst_.missingArc) return INFINITY;

        // Arcs before firstArc keep their cost, because every arc before them is unchanged.
        double total = current_.costBefore[firstArc];
        for (int k = firstArc; k < n_; ++k) {
            candCost_[k] = arcCostAt(inst_, candArcs_.data(), k);
            total += candCost_[k];
            if (total >= limit) return INFINITY;                // costs are never negative
        }
        return total;
    }

    void acceptMove(Move move) {
        for (int k = move.lo; k <= move.hi; ++k) {
            current_.order[k] = candOrder_[k];
            current_.position[candOrder_[k]] = k;
        }
        for (int k = move.lo - 1; k <= move.hi; ++k) {
            current_.missingArcs += (candArcs_[k] == inst_.missingArc) - (current_.arcAt[k] == inst_.missingArc);
            current_.arcAt[k] = candArcs_[k];
        }
        for (int k = move.lo - 1; k < n_; ++k) {
            current_.costAt[k] = candCost_[k];
            current_.costBefore[k + 1] = current_.costBefore[k] + candCost_[k];
        }
    }

    void rejectMove(Move move) {
        for (int k = move.lo; k <= move.hi; ++k) candOrder_[k] = current_.order[k];
        for (int k = move.lo - 1; k <= move.hi; ++k) candArcs_[k] = current_.arcAt[k];
    }

    // Starting temperature = average cost increase of a sampled worsening move, so at first such
    // a move is accepted with probability about e^-1 (37%). Moves adding a missing arc are ignored.
    double calibrateTemperature() {
        double sum = 0;
        int count = 0;
        for (int s = 0; s < kCalibrationMoves; ++s) {
            const Move move = proposeMove();
            if (!move.ok()) continue;
            const double delta = priceCandidate(move, INFINITY) - current_.total();
            rejectMove(move);
            if (delta > 1e-12 && delta < inst_.penalty / 2) { sum += delta; ++count; }
        }
        return count ? sum / count : 1e-3 * max(1e-9, current_.total() / n_);
    }
};

// ============================================================================ command line

struct Options {
    string instanceFile, outFile, initFile;
    double seconds = 60, t0Scale = 1.0, tEndRatio = 1e-3;
    int cycles = 1, threads = 1;
    uint64_t seed = 1;
};

static Options parseOptions(int argc, char** argv) {
    if (argc < 2) { fputs(kUsage, stderr); exit(2); }
    Options opt;
    opt.instanceFile = argv[1];
    for (int i = 2; i + 1 < argc; i += 2) {
        const string key = argv[i], value = argv[i + 1];
        if (key == "--time") opt.seconds = atof(value.c_str());
        else if (key == "--seed") opt.seed = strtoull(value.c_str(), nullptr, 10);
        else if (key == "--threads") opt.threads = max(1, atoi(value.c_str()));
        else if (key == "--out") opt.outFile = value;
        else if (key == "--init") opt.initFile = value;
        else if (key == "--t0") opt.t0Scale = atof(value.c_str());
        else if (key == "--tend") opt.tEndRatio = atof(value.c_str());
        else if (key == "--cycles") opt.cycles = max(1, atoi(value.c_str()));
        else { fprintf(stderr, "unknown option %s\n%s", key.c_str(), kUsage); exit(2); }
    }
    return opt;
}

// Reads a tour written as comma- or space-separated nodes starting at 0.
static vector<int> loadTour(const string& path, int n) {
    ifstream file(path);
    string text((istreambuf_iterator<char>(file)), istreambuf_iterator<char>());
    replace(text.begin(), text.end(), ',', ' ');
    istringstream in(text);
    vector<int> order;
    for (int node; in >> node;) order.push_back(node);

    vector<int> sorted = order;
    sort(sorted.begin(), sorted.end());
    bool ok = (int)order.size() == n && order[0] == 0;
    for (int i = 0; ok && i < n; ++i) ok = sorted[i] == i;
    if (!ok) die("invalid --init tour in " + path);
    return order;
}

int main(int argc, char** argv) {
    const Options opt = parseOptions(argc, argv);
    const auto startTime = Clock::now();
    const Instance inst = loadInstance(opt.instanceFile);
    const double loadSeconds = secondsSince(startTime);

    // Independent searches, one per thread, each with its own seed and starting tour; the best
    // wins. On sparse instances the start decides which region a search can reach.
    const AnnealingSettings settings{max(0.1, opt.seconds - secondsSince(startTime)),
                                     opt.t0Scale, opt.tEndRatio, opt.cycles};
    struct Result { vector<int> order; double cost = 0; long long moves = 0, accepted = 0; };
    vector<Result> results(opt.threads);
    vector<thread> workers;
    for (int t = 0; t < opt.threads; ++t)
        workers.emplace_back([&, t] {
            Annealer search(inst, (opt.seed + 1000003ull * t) * 0x9E3779B97F4A7C15ull + 12345);
            const bool fromFile = !opt.initFile.empty() && t == 0;
            search.start(fromFile ? loadTour(opt.initFile, inst.n) : startingTour(inst, search.rng));
            results[t].order = search.run(settings, results[t].cost);
            results[t].moves = search.moves;
            results[t].accepted = search.accepted;
        });
    for (auto& worker : workers) worker.join();

    // Re-price every result from scratch: it must equal what the incremental search reported.
    Tour best;
    long long moves = 0, accepted = 0;
    bool selfCheckOk = true;
    for (int t = 0; t < opt.threads; ++t) {
        const Tour tour = priceTour(inst, results[t].order);
        selfCheckOk &= fabs(tour.total() - results[t].cost) <= 1e-6 * max(1.0, tour.total());
        const bool better = t == 0 || tour.missingArcs < best.missingArcs ||
                            (tour.missingArcs == best.missingArcs && tour.total() < best.total());
        if (better) best = tour;
        moves += results[t].moves;
        accepted += results[t].accepted;
    }

    string tourText;
    for (int k = 0; k < inst.n; ++k) tourText += (k ? "," : "") + to_string(best.order[k]);
    if (!opt.outFile.empty()) ofstream(opt.outFile) << tourText << "\n";
    printf("cost=%.4f valid=%d time=%.1fs load=%.1fs threads=%d moves=%lld accepted=%lld\n",
           best.total(), best.valid(), secondsSince(startTime), loadSeconds, opt.threads, moves, accepted);
    if (opt.outFile.empty()) printf("%s\n", tourText.c_str());

    if (!selfCheckOk) { fprintf(stderr, "self-check failed: incremental and full costs differ\n"); return 3; }
    return best.valid() ? 0 : 1;
}
