// Structural count for an independent-port, strict southeast, one-bend DAG.
// No route expansion, site enumeration, crossing enumeration or simulator.
#include <algorithm>
#include <array>
#include <climits>
#include <cstdio>
#include <numeric>
#include <stdexcept>
#include <utility>
#include <vector>

namespace {
using i64 = long long;
using std::vector;
using Point = std::pair<int, int>;
struct Segment {
    int k, l, r, id;
}; // line k, coordinate range (l,r), route id
void require(bool ok, const char *message) {
    if (!ok)
        throw std::runtime_error(message);
}
void validate(vector<Segment> &lines, vector<Point> &sites) {
    std::sort(sites.begin(), sites.end());
    require(std::adjacent_find(sites.begin(), sites.end()) == sites.end(),
            "node/bend collision or repeated edge");
    std::sort(lines.begin(), lines.end(),
              [](const auto &a, const auto &b) { return a.k != b.k ? a.k < b.k : a.l < b.l; });
    size_t j = 0;
    int line = -1, right = -1;
    for (auto s : lines) {
        require(s.k != line || right <= s.l, "collinear overlap");
        line = s.k;
        right = s.r;
        while (j < sites.size() && sites[j] <= Point(s.k, s.l))
            ++j;
        require(j == sites.size() || sites[j].first != s.k || sites[j].second >= s.r,
                "route crosses a node or bend");
    }
}

struct Fenwick {
    vector<int> t;
    explicit Fenwick(int n) : t(n + 1, 0) {}
    void add(int i, int d) {
        for (++i; i < (int)t.size(); i += i & -i)
            t[i] += d;
    }
    int prefix(int i) const {
        int n = 0;
        for (; i; i -= i & -i)
            n += t[i];
        return n;
    }
};
struct Event {
    int x, l, r, delta, id; // delta = +1, -1 for updates and 0 for range query
};
bool earlier(const Event &a, const Event &b) {
    if (a.x != b.x)
        return a.x < b.x;
    return (a.delta != 0) > (b.delta != 0);
}
i64 sweep(Event *a, Event *b, Fenwick &bit) {
    std::sort(a, b, earlier);
    i64 n = 0;
    for (auto i = a; i != b; ++i) {
        if (i->delta)
            bit.add(i->l, i->delta);
        else
            n += bit.prefix(i->r) - bit.prefix(i->l);
    }
    return n;
}

// Offline dominance count. Split by route priority. At each split account
// for all left-half updates affecting right-half queries. Return sorted by x.
// The BIT stores active rows; every level restores it to empty before return.
i64 dominates(Event *a, Event *b, Event *tmp, Fenwick &bit) {
    if (b - a < 2)
        return 0;
    Event *mid = a + (b - a) / 2;
    i64 n = dominates(a, mid, tmp, bit) + dominates(mid, b, tmp, bit);
    Event *j = a;
    for (Event *i = mid; i != b; ++i) {
        if (i->delta)
            continue;
        while (j < mid && j->x <= i->x) {
            if (j->delta)
                bit.add(j->l, j->delta);
            ++j;
        }
        n += bit.prefix(i->r) - bit.prefix(i->l);
    }
    for (Event *i = a; i != j; ++i)
        if (i->delta)
            bit.add(i->l, -i->delta);
    std::merge(a, mid, mid, b, tmp, earlier);
    std::copy(tmp, tmp + (b - a), a);
    return n;
}

// Crossings in both directions are counted once by countEvents(h,v,false).
// For joins at x and x+1, a horizontal wire must strictly contain both x values
// and have lower id than each vertical. Sweep only the overlaps of adjacent
// vertical intervals, bounded by twice the number of segments.
i64 countEvents(const vector<Segment> &h, const vector<Segment> &v, bool joins) {
    vector<Event> events;
    events.reserve((joins ? 4 : 3) * h.size());
    vector<int> rows;
    int last = -1;
    for (auto s : h) {
        if (s.r - s.l <= 1 + int(joins))
            continue;
        if (last != s.k) {
            rows.push_back(s.k);
            last = s.k;
        }
        int row = (int)rows.size() - 1;
        events.push_back({s.l + 1, row, 0, 1, s.id});
        events.push_back({s.r - int(joins), row, 0, -1, s.id});
    }
    if (rows.empty())
        return 0;
    const size_t numUpdates = events.size();
    auto query = [&](int x, int l, int r, int id) {
        if (r - l <= 1)
            return;
        int lo = std::upper_bound(rows.begin(), rows.end(), l) - rows.begin();
        int hi = std::lower_bound(rows.begin(), rows.end(), r) - rows.begin();
        if (lo < hi)
            events.push_back({x, lo, hi, 0, id});
    };
    if (!joins) {
        for (auto s : v)
            query(s.k, s.l, s.r, s.id);
    } else {
        size_t j = 0;
        for (auto s : v) {
            while (j < v.size() && (v[j].k < s.k + 1 || (v[j].k == s.k + 1 && v[j].r <= s.l)))
                ++j;
            for (size_t i = j; i < v.size() && v[i].k == s.k + 1 && v[i].l < s.r; ++i) {
                auto q = v[i];
                query(s.k, std::max(s.l, q.l), std::min(s.r, q.r), std::min(s.id, q.id));
            }
        }
    }
    if (events.size() == numUpdates)
        return 0;
    Fenwick bit((int)rows.size());
    Event *a = events.data(), *b = a + events.size();
    if (!joins)
        return sweep(a, b, bit);
    std::sort(a, b, [](const Event &x, const Event &y) {
        if (x.id != y.id)
            return x.id < y.id;
        return (x.delta == 0) > (y.delta == 0); // strict id comparison
    });
    vector<Event> scratch(events.size());
    return dominates(a, b, scratch.data(), bit);
}
int degree(int mask) { return (mask & 1) + (mask >> 1); }
int nodeCells(int t, int p, int q) {
    int in = degree(p), out = degree(q);
    switch (t) {
    case 0: // input
        require(in == 0, "input has a driver");
        return 1 + 2 * out;
    case 1: // output
    case 2: // wire
    case 3: // fanout
        require(in == 1, "passive node must have one driver");
        return 3 + 2 * out;
    case 4: // and
    case 5: // or
        require(in == 2 && out <= 1, "invalid logic port multiplicity");
        return 9;
    case 6: // not
        require(in == 1, "inverter must have one driver");
        if (!out)
            return 7;
        if (out == 2)
            return 10; // nominal input site is omitted
        return p == q ? 8 : 4;
    default:
        throw std::runtime_error("unsupported gate type");
    }
}
} // namespace

extern "C" int qca_count(int n, int m, const int *xy, const int *edges, const int *axes,
                         const int *types, const int *nodeIds, i64 expected, i64 *out, char *err,
                         int errlen) noexcept {
    try {
        require(n > 0 && m >= 0, "invalid graph size");
        vector<Segment> h, v;
        vector<Point> sites;
        vector<int> ins(n), outs(n);
        vector<Point> ids;
        h.reserve(m);
        v.reserve(m);
        sites.reserve(size_t(n) + m);
        ids.reserve(m);
        i64 length = 0, nodes = 0;
        for (int i = 0; i < n; ++i) {
            int x = xy[2 * i], y = xy[2 * i + 1];
            require(x >= 0 && y >= 0 && x < INT_MAX && y < INT_MAX, "out-of-range coordinate");
            sites.emplace_back(x, y);
        }
        for (int i = 0; i < m; ++i) {
            int a = edges[2 * i], b = edges[2 * i + 1], d = axes[i];
            require(0 <= a && a < n && 0 <= b && b < n && (d == 0 || d == 1), "invalid edge or axis");
            require(!(outs[a] & (1 << d)) && !(ins[b] & (1 << (1 - d))),
                    "repeated launch or arrival port");
            outs[a] |= 1 << d;
            ins[b] |= 1 << (1 - d);
            ids.emplace_back(nodeIds[a], nodeIds[b]);
            auto [x0, y0] = sites[a];
            auto [x1, y1] = sites[b];
            require(x0 < x1 && y0 < y1, "expected strict right/down displacement");
            int x = d ? x0 : x1, y = d ? y1 : y0;
            sites.emplace_back(x, y);
            h.push_back({y, x0, x1, i});
            v.push_back({x, y0, y1, i});
            length += i64(x1 - x0) + (y1 - y0);
        }
        for (int i = 0; i < n; ++i)
            nodes += nodeCells(types[i], ins[i], outs[i]);
        // ifcn_mapping_metrics uses std::map keyed by the original
        // (source ID, sink ID) pair, not by the input line number.
        if (!std::is_sorted(ids.begin(), ids.end())) {
            vector<int> order(m);
            std::iota(order.begin(), order.end(), 0);
            std::sort(order.begin(), order.end(), [&](int a, int b) { return ids[a] < ids[b]; });
            for (int i = 0; i < m; ++i) {
                require(!i || ids[order[i - 1]] != ids[order[i]], "parallel logical edges");
                h[order[i]].id = v[order[i]].id = i;
            }
        } else
            require(std::adjacent_find(ids.begin(), ids.end()) == ids.end(),
                    "parallel logical edges");
        if (!std::is_sorted(nodeIds, nodeIds + n)) {
            vector<int> sorted(nodeIds, nodeIds + n);
            std::sort(sorted.begin(), sorted.end());
            require(std::adjacent_find(sorted.begin(), sorted.end()) == sorted.end(),
                    "duplicate node ID");
        } else
            require(std::adjacent_find(nodeIds, nodeIds + n) == nodeIds + n, "duplicate node ID");
        validate(v, sites);
        for (auto &p : sites)
            std::swap(p.first, p.second);
        validate(h, sites);
        vector<Point>().swap(ids);
        vector<Point>().swap(sites);
        vector<int>().swap(ins);
        vector<int>().swap(outs);
        i64 crossings = countEvents(h, v, false);
        require(expected < 0 || expected == crossings, "crossing count differs from geometric sweep");
        i64 hj = countEvents(h, v, true), vj = countEvents(v, h, true);
        i64 runs = crossings - hj - vj;
        require(runs >= 0 && (!crossings || runs > 0), "invalid number of lifted runs");
        i64 segmentCells = 5 * (length - m);
        out[0] = nodes + segmentCells + 4 * runs;
        out[1] = nodes;
        out[2] = length;
        out[3] = segmentCells;
        out[4] = crossings;
        out[5] = hj;
        out[6] = vj;
        out[7] = runs;
        out[8] = 4 * runs;
        return 0;
    } catch (const std::exception &e) {
        std::snprintf(err, errlen, "%s", e.what());
        return 1;
    }
}
