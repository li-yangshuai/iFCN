#pragma once

#include <vector>

namespace ifcn::topowave::sparse {

// Fenwick tree of active segments. Endpoints are excluded in both the port
// estimates and the exact count after compaction (Eq. 2).
class ActiveSegments {
public:
    explicit ActiveSegments(int size) : tree(size + 1) {}

    void add(int coordinate, int delta)
    {
        for (int j = coordinate + 1; j < int(tree.size()); j += j & -j)
            tree[j] += delta;
    }

    int inside(int low, int high) const { return below(high) - below(low + 1); }

private:
    std::vector<int> tree;

    int below(int limit) const
    {
        int total = 0;
        for (int j = limit; j; j &= j - 1)
            total += tree[j];
        return total;
    }
};

} // namespace ifcn::topowave::sparse
