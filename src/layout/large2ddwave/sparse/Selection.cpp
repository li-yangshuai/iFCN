#include "SparseSearch.h"

#include <algorithm>
#include <numeric>
#include <stdexcept>
#include <tuple>

namespace ifcn::topowave::sparse {

std::vector<int> screenCandidates(const Scores &scores, bool referenceOnly)
{
    if (referenceOnly)
        return std::vector<int>(startCount, 1);
    if (scores.size() != 3 * candidateCount)
        throw std::invalid_argument("expected one score triple per candidate");
    std::vector<int> active(candidateCount);
    std::vector<int> ids(candidateCount);
    std::iota(ids.begin(), ids.end(), 0);

    constexpr int family = variantsPerStart / 2;
    auto areaKey = [&](int k) {
        return std::make_tuple(scores[3*k] * scores[3*k+1], scores[3*k+2], k);
    };
    for (int i = 0; i < candidateCount; i += variantsPerStart) {
        // Retain all four descendants of the original port assignment,
        // including the untouched start used to set the balanced area cap.
        for (int v : {0, 1, family, family + 1})
            active[i + v] = 1;
        for (int first : {i, i + family}) {
            std::sort(ids.begin() + first, ids.begin() + first + family,
                      [&](int a, int b) { return areaKey(a) < areaKey(b); });
            for (int j = 0; j < 2; ++j)
                active[ids[first + j]] = 1;
        }
    }
    // Across starts retain the four shortest layouts in each port family.
    std::sort(ids.begin(), ids.end(), [&](int a, int b) {
        return std::tie(scores[3*a+2], a) < std::tie(scores[3*b+2], b);
    });
    int seen[2]{};
    for (int k : ids)
        if (seen[(k % variantsPerStart) / family]++ < 4)
            active[k] = 1;
    return active;
}

int chooseLayout(const std::vector<Metrics> &layouts, const std::vector<int> &active,
                 int variants, bool includeVariants, bool preferCrossings, long long areaCap)
{
    auto key = [&](int k) {
        const auto &t = layouts[k];
        return std::make_tuple(preferCrossings ? t.C : t.area(),
                               preferCrossings ? t.area() : t.C, t.L, k);
    };
    int best = -1;
    for (int k = 0; k < int(layouts.size()); ++k) {
        if (!active[k] || (!includeVariants && k % variants != 0) || layouts[k].area() > areaCap)
            continue;
        if (best < 0 || key(k) < key(best))
            best = k;
    }
    if (best < 0)
        throw std::logic_error("no eligible candidate");
    return best;
}

} // namespace ifcn::topowave::sparse
