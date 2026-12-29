#pragma once

// Internal to RankOptimizer. Use the same three starts as the 2DDWave
// topological search, but build them only after the user asks to optimize.
// Each returned axis lists node IDs from first to last, not their positions.
inline vector<Axes> waveOrders(int n, int inputs, const vector<Arc> &arcs) {
    using Weight = std::int64_t;
    vector<vector<int>> parents(n), children(n);
    for (const auto &edge : arcs) {
        parents[edge.target].push_back(edge.source);
        children[edge.source].push_back(edge.target);
    }
    auto positions = [n](const vector<int> &order) {
        vector<int> rank(n);
        for (int i = 0; i < n; ++i)
            rank[order[i]] = i;
        return rank;
    };

    // Opposite DFS postorders group gates in the same output cone. A negative
    // stack entry marks a completed node. Deep chains need no recursion.
    Axes base, rank;
    for (int axis : {0, 1}) {
        vector<bool> visited(n);
        vector<int> todo;
        auto &order = base[axis];
        for (int i = 0; i < n; ++i) {
            const int root = axis ? n - 1 - i : i;
            if (!children[root].empty())
                continue;
            todo.push_back(root);
            while (!todo.empty()) {
                const int v = todo.back();
                todo.pop_back();
                if (v < 0) {
                    order.push_back(~v);
                } else if (!visited[v]) {
                    visited[v] = true;
                    todo.push_back(~v);
                    const auto &p = parents[v];
                    if (axis)
                        todo.insert(todo.end(), p.begin(), p.end());
                    else
                        todo.insert(todo.end(), p.rbegin(), p.rend());
                }
            }
        }
        if (static_cast<int>(order.size()) != n)
            throw std::logic_error("incomplete DAG traversal");
        rank[axis] = positions(order);
    }
    vector<int> pi(inputs), depth(n);
    std::iota(pi.begin(), pi.end(), 0);
    std::stable_sort(pi.begin(), pi.end(),
                     [&](int a, int b) { return rank[0][a] - rank[1][a] < rank[0][b] - rank[1][b]; });
    for (int axis : {0, 1}) {
        auto &order = base[axis];
        order.erase(
            std::remove_if(order.begin(), order.end(), [inputs](int v) { return v < inputs; }),
            order.end());
        order.insert(order.begin(), pi.begin(), pi.end());
        rank[axis] = positions(order);
        std::reverse(pi.begin(), pi.end());
    }
    for (int v : base[0])
        for (int u : parents[v])
            depth[v] = max(depth[v], depth[u] + 1);

    // Distinct rank reversals occur at rational weights at least 1/H^2
    // apart. Locate the two quartiles by binary search over this exact grid.
    const Weight h = *std::max_element(depth.begin(), depth.end());
    const Weight scale = h * h, end = (n - 1) * scale;
    auto at = [&](Weight k) {
        Axes orders = base;
        vector<__int128_t> score(n);
        for (int axis : {0, 1}) {
            for (int v = 0; v < n; ++v)
                score[v] = rank[axis][v] * scale + static_cast<__int128_t>(k) * depth[v];
            std::sort(orders[axis].begin(), orders[axis].end(), [&](int a, int b) {
                return std::tie(score[a], depth[a]) < std::tie(score[b], depth[b]);
            });
        }
        return orders;
    };
    auto distance = [&](Weight k) {
        const auto orders = at(k);
        Weight inversions = 0;
        for (int axis : {0, 1}) {
            vector<int> tree(n + 1);
            int seen = 0;
            for (int v : orders[axis]) {
                const int j = rank[axis][v] + 1;
                inversions += seen++;
                for (int i = j; i; i &= i - 1)
                    inversions -= tree[i];
                for (int i = j; i <= n; i += i & -i)
                    ++tree[i];
            }
        }
        return inversions;
    };
    const Weight total = distance(end);
    Weight chosen[2]{};
    if (total) {
        for (int slot : {0, 1}) {
            const Weight target = (2 * slot + 1) * total;
            Weight lo = 0, hi = end;
            while (hi - lo > 1) {
                const Weight mid = lo + (hi - lo) / 2;
                if (4 * distance(mid) < target)
                    lo = mid;
                else
                    hi = mid;
            }
            const Weight left = target - 4 * distance(lo), right = 4 * distance(hi) - target;
            chosen[slot] = left < right || (left == right && !slot) ? lo : hi;
        }
        // A simultaneous reversal may be closest to both targets.
        const Weight first = distance(chosen[0]);
        if (first == distance(chosen[1])) {
            if (2 * first >= total)
                chosen[0] = 0;
            else
                chosen[1] = end;
        }
    }

    // The third start reverses priority among ready nodes only. Inputs stay
    // on one diagonal because their orders on the two axes are opposite.
    auto opposed = [&](const vector<int> &priority) {
        vector<int> degree(n), order, ready = pi;
        for (int v = 0; v < n; ++v)
            degree[v] = static_cast<int>(parents[v].size());
        auto less = [&](int a, int b) {
            if ((a < inputs) != (b < inputs))
                return a >= inputs;
            return priority[a] < priority[b];
        };
        std::make_heap(ready.begin(), ready.end(), less);
        while (!ready.empty()) {
            std::pop_heap(ready.begin(), ready.end(), less);
            const int v = ready.back();
            ready.pop_back();
            order.push_back(v);
            for (int w : children[v]) {
                if (--degree[w] == 0) {
                    ready.push_back(w);
                    std::push_heap(ready.begin(), ready.end(), less);
                }
            }
        }
        return order;
    };
    Axes reverse;
    reverse[0] = opposed(rank[1]);
    reverse[1] = opposed(positions(reverse[0]));
    return {at(chosen[0]), at(chosen[1]), reverse};
}
