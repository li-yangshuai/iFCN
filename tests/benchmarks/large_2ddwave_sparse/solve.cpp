#include <bits/stdc++.h>
#include "cuda/trial_gpu.h"
using namespace std;
using ll = long long;
using Axes = array<vector<int>, 2>;
using Ports = vector<unsigned char>;
using Clock = chrono::steady_clock;
double elapsed(Clock::time_point t) { return chrono::duration<double>(Clock::now() - t).count(); }
struct Arc {
    int u, v;
};
struct Node {
    int edges[4], size = 0;
    void add(int i) {
        if (size >= 4)
            throw logic_error("degree");
        edges[size++] = i;
    }
    const int *begin() const { return edges; }
    const int *end() const { return edges + size; }
};
int n, q, m;
vector<Arc> arcs;
vector<Node> nodes;
vector<int> degree, component;
int anchor(const Ports &p, int i, int a) { return p[i] == a ? arcs[i].v : arcs[i].u; }

// A closed interval stores the next free track. Each write only raises values,
// so the maximum over touched subtrees and the lazy bounds of their ancestors
// suffice. No tree node per tile, no per-unit wire walks.
struct Wall {
    int N = 1;
    vector<int> top, cover;
    Wall() {
        while (N < n)
            N *= 2;
        top.resize(2 * N);
        cover.resize(2 * N);
    }
    void reset() {
        fill(top.begin(), top.end(), 0);
        fill(cover.begin(), cover.end(), 0);
    }
    int get(int l, int r) const {
        if (l < 0 || l > r || r >= n)
            throw logic_error("interval");
        int a = l + N, b = r + N, t = 0;
        for (int x = a, y = b; x <= y; x /= 2, y /= 2) {
            if (x & 1)
                t = max(t, top[x++]);
            if (!(y & 1))
                t = max(t, top[y--]);
        }
        for (a /= 2, b /= 2; a; a /= 2, b /= 2)
            t = max({t, cover[a], cover[b]});
        return t;
    }
    void raise(int l, int r, int h) {
        int a = l + N, b = r + N;
        for (int x = a, y = b; x <= y; x /= 2, y /= 2) {
            if (x & 1) {
                top[x] = cover[x] = h;
                ++x;
            }
            if (!(y & 1)) {
                top[y] = cover[y] = h;
                --y;
            }
        }
        for (a /= 2, b /= 2; a; a /= 2, b /= 2) {
            top[a] = max(top[a], h);
            top[b] = max(top[b], h);
        }
    }
};
struct Proposal {
    int *data;
    Ports p;
    ll dc = 0;
    int *field(int a, int j) const { return data + (a * 4 + j) * n; }
    int delta(int a, int u, int v, int sign) const {
        const int *y = field(1 - a, 1);
        int d = 0;
        for (int i : nodes[u])
            if (anchor(p, i, a) == u) {
                int lo = y[arcs[i].u], hi = y[arcs[i].v];
                for (int j : nodes[v]) {
                    int t = y[anchor(p, j, 1 - a)];
                    if (lo < t && t < hi)
                        d += arcs[j].u == v ? sign : -sign;
                }
            }
        return d;
    }
    void sweep(int a, bool reverse) {
        int *o = field(a, 0), *r = field(a, 1);
        for (int k = q; k < n - 1; ++k) {
            int j = reverse ? n - 2 - (k - q) : k;
            int u = o[j], v = o[j + 1];
            bool blocked = false;
            for (int e : nodes[u])
                if (arcs[e].v == v)
                    blocked = true;
            if (blocked)
                continue;
            int d = delta(a, u, v, 1) + delta(a, v, u, -1);
            if (d < 0 || (d == 0 && degree[u] < degree[v])) {
                swap(o[j], o[j + 1]);
                swap(r[u], r[v]);
                dc += d;
            }
        }
    }
    // Compute the alternative-vs-present crossing count for each edge
    // against fixed other edges. Simultaneous flips interact, so the sum
    // proposes a direction only. Recount the entire accepted geometry later.
    int improvePorts() {
        vector<ll> cost(m, 0);
        vector<int> bit(n + 1);
        for (int a : {0, 1}) {
            auto o = field(a, 0), other = field(1 - a, 1);
            auto add = [&](int i, int d) {
                for (int j = other[anchor(p, i, 1 - a)] + 1; j <= n; j += j & -j)
                    bit[j] += d;
            };
            auto below = [&](int j) {
                int z = 0;
                for (; j; j &= j - 1)
                    z += bit[j];
                return z;
            };
            for (int j = 0; j < n; ++j) {
                int v = o[j];
                for (int i : nodes[v])
                    if (arcs[i].v == v)
                        add(i, -1);
                for (int i : nodes[v]) {
                    int c = below(other[arcs[i].v]) - below(other[arcs[i].u] + 1);
                    cost[component[i]] += anchor(p, i, a) == v ? -c : c;
                }
                for (int i : nodes[v])
                    if (arcs[i].u == v)
                        add(i, 1);
            }
        }
        int changed = 0;
        for (int i = 0; i < m; ++i)
            if (cost[component[i]] < 0) {
                p[i] ^= 1;
                ++changed;
            }
        return changed;
    }
    void init(const Axes &initial, const Ports &orig, int variant) {
        p = orig;
        for (int a : {0, 1}) {
            auto o = field(a, 0), r = field(a, 1);
            copy(initial[a].begin(), initial[a].end(), o);
            for (int i = 0; i < n; ++i) {
                if ((o[i] < q) != (i < q) || (i < q && o[i] != initial[1 - a][q - 1 - i]))
                    throw logic_error("PI prefix");
                r[o[i]] = i;
            }
        }
        // Changing an entire connected port component preserves both endpoint constraints.
        int pattern = (variant % 8) / 2;
        if (pattern) {
            for (int i = 0; i < m; ++i) {
                uint32_t t = uint32_t(component[i]) * 2654435761u;
                t ^= t >> 16;
                t *= 2246822519u;
                p[i] ^= pattern == 1 ? 1 : ((t >> (pattern - 2)) & 1);
            }
        }
        if (variant >= 8) {
            if (variant & 1)
                for (int k = 0; k < 6; k++)
                    for (int a : {0, 1})
                        sweep(a, k & 1);
            improvePorts();
            dc = 0;
        }
        if ((variant & 1) || variant >= 8)
            for (int k = 0; k < (variant >= 8 ? 12 : 6); k++)
                for (int a : {0, 1})
                    sweep(a, k & 1);
        for (int a : {0, 1})
            for (int f : {2, 3})
                iota(field(a, f), field(a, f) + n, 0);
        for (int i = 0; i < m; ++i) {
            auto [u, v] = arcs[i];
            int d = p[i];
            int &lo = field(d, 2)[v], &hi = field(1 - d, 3)[u];
            if (lo != v || hi != u || field(0, 1)[u] >= field(0, 1)[v] ||
                field(1, 1)[u] >= field(1, 1)[v])
                throw logic_error("topology/ports");
            lo = u;
            hi = v;
        }
    }
};
struct Metrics {
    ll w = 0, h = 0, L = 0, C = 0;
    ll area() const { return w * h; }
};
struct Engine {
    Axes xy;
    Wall wall;
    vector<int> order, off, bit;
    Engine() : order(n), off(n), bit(n + 1) {
        for (auto &x : xy)
            x.resize(n);
    }
    void sortAxis(int a) {
        fill(off.begin(), off.end(), 0);
        for (int x : xy[a])
            ++off[x];
        partial_sum(off.begin(), off.end(), off.begin());
        for (int v = n - 1; v >= 0; --v)
            order[--off[xy[a][v]]] = v;
    }
    Metrics measure() const {
        Metrics t;
        t.w = 1 + *max_element(xy[0].begin(), xy[0].end());
        t.h = 1 + *max_element(xy[1].begin(), xy[1].end());
        for (int v = 0; v < n; ++v)
            t.L += ll(degree[v]) * (xy[0][v] + xy[1][v]);
        return t;
    }
    Metrics pack(const Proposal &s) {
        for (int a : {0, 1}) {
            wall.reset();
            auto o = s.field(a, 0), lo = s.field(a, 2), hi = s.field(a, 3);
            auto other = a ? xy[0].data() : s.field(1, 1);
            for (int i = 0; i < n; ++i) {
                int v = o[i], l = other[lo[v]], r = other[hi[v]], pos = wall.get(l, r);
                if (pos > i)
                    throw logic_error("overflow");
                if (v < q)
                    pos = i;
                xy[a][v] = pos;
                wall.raise(l, r, pos + 1);
            }
        }
        return measure();
    }
    Metrics compact(const Proposal &s) {
        for (int pass = 0; pass < 12; ++pass) {
            bool changed = false;
            for (int a : {0, 1}) {
                sortAxis(a);
                wall.reset();
                auto &x = xy[a], &y = xy[1 - a];
                auto lo = s.field(a, 2), hi = s.field(a, 3);
                for (int v : order) {
                    int l = y[lo[v]], r = y[hi[v]], pos = wall.get(l, r);
                    if (pos > x[v])
                        throw logic_error("overlap");
                    if (v >= q && pos != x[v]) {
                        x[v] = pos;
                        changed = true;
                    }
                    wall.raise(l, r, x[v] + 1);
                }
            }
            if (!changed)
                break;
        }
        Metrics t = measure();
        sortAxis(0);
        const auto &x = xy[0], &y = xy[1];
        auto add = [&](int i, int d) {
            for (int j = y[anchor(s.p, i, 1)] + 1; j <= n; j += j & -j)
                bit[j] += d;
        };
        auto below = [&](int j) {
            int z = 0;
            for (; j; j &= j - 1)
                z += bit[j];
            return z;
        };
        fill(bit.begin(), bit.end(), 0);
        for (int l = 0, h; l < n; l = h) {
            for (h = l + 1; h < n && x[order[l]] == x[order[h]]; ++h) {
            }
            for (int k = l; k < h; ++k)
                for (int i : nodes[order[k]])
                    if (arcs[i].v == order[k])
                        add(i, -1);
            for (int k = l; k < h; ++k)
                for (int i : nodes[order[k]])
                    if (anchor(s.p, i, 0) == order[k]) {
                        auto [u, v] = arcs[i];
                        if (x[u] >= x[v] || y[u] >= y[v])
                            throw logic_error("non-monotone");
                        t.C += below(y[v]) - below(y[u] + 1);
                    }
            for (int k = l; k < h; ++k)
                for (int i : nodes[order[k]])
                    if (arcs[i].u == order[k])
                        add(i, 1);
        }
        return t;
    }
};

int main(int argc, char **argv) {
    if (argc != 4 && argc != 5)
        return 2;
    const bool cpuOnly = argc == 5 && string(argv[4]) == "--cpu-reference";
    if (argc == 5 && !cpuOnly)
        return 2;
    auto total = Clock::now();
    ifstream f(argv[1]), bin(argv[2], ios::binary);
    f.exceptions(ios::badbit | ios::failbit);
    bin.exceptions(ios::badbit | ios::failbit);
    f >> n >> q >> m;
    if (n < 2 || n > 1000000 || q < 1 || q >= n || m < 1 || m > 2 * n)
        throw logic_error("input size");
    int x, y;
    for (int i = 0; i < n; ++i)
        f >> x >> y;
    vector<Axes> seeds(4);
    for (auto &seed : seeds)
        for (auto &o : seed) {
            o.resize(n);
            bin.read((char *)o.data(), n * sizeof(int));
            vector<bool> seen(n);
            for (int v : o) {
                if (v < 0 || v >= n || seen[v])
                    throw logic_error("invalid permutation");
                seen[v] = true;
            }
        }
    nodes.resize(n);
    arcs.resize(m);
    degree.assign(n, 0);
    component.assign(m, -1);
    Ports orig(m);
    for (int i = 0; i < m; ++i) {
        int u, v, d;
        f >> u >> v >> d;
        if (u < 0 || u >= n || v < q || v >= n || (d != 0 && d != 1))
            throw logic_error("arc");
        arcs[i] = {u, v};
        orig[i] = d;
        nodes[u].add(i);
        nodes[v].add(i);
        --degree[u];
        ++degree[v];
    }
    for (int k = 0; k < m; k++)
        if (component[k] < 0) {
            vector<int> stack{k};
            component[k] = k;
            while (!stack.empty()) {
                int i = stack.back();
                stack.pop_back();
                auto [u, v] = arcs[i];
                for (int a : {u, v})
                    for (int j : nodes[a])
                        if (component[j] < 0 && (arcs[j].u == u || arcs[j].v == v)) {
                            component[j] = k;
                            stack.push_back(j);
                        }
            }
        }
    const int variants = cpuOnly ? 1 : 16, B = 4 * variants;
    string dir = string(argv[3]) + "/";
    vector<int> slots(size_t(B) * 8 * n);
    vector<Proposal> s(B);
#pragma omp parallel for schedule(dynamic)
    for (int k = 0; k < B; ++k) {
        s[k].data = slots.data() + size_t(k) * 8 * n;
        s[k].init(seeds[k / variants], orig, k % variants);
    }
    double init = elapsed(total);
    vector<ll> score(3 * B);
    auto gpuStart = Clock::now();
    if (!cpuOnly && trial_gpu(n, q, B, degree.data(), slots.data(), score.data()))
        throw logic_error("GPU failure");
    const double gpu = cpuOnly ? 0 : elapsed(gpuStart);
    auto screen = Clock::now();
    // Reserve the four original placements and the two best trial areas per
    // order, and retain short routes independently of the area threshold.
    vector<int> active(B);
    for (int i = 0; i < B; i += variants)
        active[i] = 1;
    if (!cpuOnly) {
        vector<int> ids(B);
        iota(ids.begin(), ids.end(), 0);
        auto rough = [&](int k) {
            return make_tuple(score[3 * k] * score[3 * k + 1], score[3 * k + 2], k);
        };
        for (int i = 0; i < B; i += variants) {
            for (int t : {i, i + 8}) {
                sort(ids.begin() + t, ids.begin() + t + 8,
                     [&](int a, int b) { return rough(a) < rough(b); });
                for (int j = 0; j < 2; ++j)
                    active[ids[t + j]] = 1;
            }
        }
        sort(ids.begin(), ids.end(), [&](int a, int b) {
            return make_pair(score[3 * a + 2], a) < make_pair(score[3 * b + 2], b);
        });
        int prior = 0, added = 0;
        for (int k : ids) {
            if (k % variants < 8) {
                if (prior++ < 4)
                    active[k] = 1;
            } else if (added++ < 4)
                active[k] = 1;
        }
        // Keep the best single-variant descent per seed as well.
        for (int i = 0; i < B; i += variants) {
            active[i + 1] = 1;
            active[i + 8] = active[i + 9] = 1;
        }
    }
    vector<Metrics> final(B);
    vector<Axes> loc(B);
    auto run = [&](int k) {
        Engine e;
        auto t = e.pack(s[k]);
        if (!cpuOnly && (t.w != score[3 * k] || t.h != score[3 * k + 1] || t.L != score[3 * k + 2]))
            throw logic_error("CPU/GPU mismatch");
        if (active[k]) {
            final[k] = e.compact(s[k]);
            loc[k] = move(e.xy);
        }
    };
#pragma omp parallel for schedule(dynamic)
    for (int k = 0; k < B; ++k)
        if (active[k])
            run(k);
    double compact = elapsed(screen);
    auto audit = Clock::now();
#pragma omp parallel for schedule(dynamic)
    for (int k = 0; k < B; ++k)
        if (!active[k])
            run(k);
    double verify = elapsed(audit);
    ofstream csv(dir + "candidates.csv"), res(dir + "selected.csv");
    csv.exceptions(ios::failbit | ios::badbit);
    res.exceptions(ios::failbit | ios::badbit);
    csv << "id,order,variant,gpu_width,gpu_height,gpu_wire,match,compact,width,height,area,wire_"
           "length,crossings,sweep_delta\n";
    res << "device,objective,id,width,height,area,wire_length,crossings,area_cap\n";
    const char *names[] = {"ALAP", "adaptive_low", "adaptive_high", "opposed"};
    for (int k = 0; k < B; ++k) {
        auto t = final[k];
        if (cpuOnly)
            continue;
        csv << k << "," << names[k / variants] << "," << k % variants << "," << score[3 * k] << ","
            << score[3 * k + 1] << "," << score[3 * k + 2] << ",1," << active[k] << ",";
        if (active[k])
            csv << t.w << "," << t.h << "," << t.area() << "," << t.L << "," << t.C;
        else
            csv << ",,,,";
        csv << "," << s[k].dc << "\n";
        if (k % variants < 8 && k % 2 && active[k - 1] && active[k] &&
            t.C - final[k - 1].C != s[k].dc)
            throw logic_error("rank vs compact crossing delta");
    }
    auto choice = [&](bool hybrid, bool cross, ll cap) {
        int best = -1;
        auto key = [&](int k) {
            auto t = final[k];
            return make_tuple(cross ? t.C : t.area(), cross ? t.area() : t.C, t.L, k);
        };
        for (int k = 0; k < B; ++k)
            if (active[k] && (hybrid || k % variants == 0) && final[k].area() <= cap)
                if (best < 0 || key(k) < key(best))
                    best = k;
        if (best < 0)
            throw logic_error("no candidate");
        return best;
    };
    ll cap = final[choice(false, false, LLONG_MAX)].area();
    set<int> saved;
    for (bool hybrid : {false, true})
        if (!hybrid || !cpuOnly)
            for (string obj : {"area", "cross", "balance"}) {
                int k = choice(hybrid, obj != "area", obj == "balance" ? cap : LLONG_MAX);
                auto t = final[k];
                res << (hybrid ? "gpu" : "cpu") << "," << obj << "," << (cpuOnly ? k * 16 : k) << ","
                    << t.w << "," << t.h << "," << t.area() << "," << t.L << "," << t.C << ","
                    << (obj == "balance" ? to_string(cap) : "") << "\n";
                if (saved.insert(k).second) {
                    ofstream out(dir + to_string(cpuOnly ? k * 16 : k) + ".layout");
                    out.exceptions(ios::badbit | ios::failbit);
                    for (int v = 0; v < n; ++v)
                        out << loc[k][0][v] << " " << loc[k][1][v] << "\n";
                    for (auto d : s[k].p)
                        out << int(d) << "\n";
                }
            }
    cerr << fixed << setprecision(6) << "n=" << n << " m=" << m << " trial=" << (cpuOnly ? 0 : B)
         << " compact=" << accumulate(active.begin(), active.end(), 0) << " prepare_s=" << init
         << " gpu_s=" << gpu << " compact_s=" << compact << " replay_inactive_s=" << verify
         << " solver_s=" << elapsed(total) << "\n";
    return 0;
}
