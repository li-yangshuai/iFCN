#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <limits>
#include <queue>
#include <string>
#include <utility>
#include <vector>

namespace fcngraph
{
// One variable per occupied coarse clock tile. Shared fanout trunks and
// crossings therefore share an absolute epoch, not only an epoch modulo P.
// This conservative fixed-geometry contract can reject a geometry that would
// require independent token epochs at a crossing; callers must reroute it.
struct CombinationalClockProblem
{
    std::size_t tileCount = 0;
    std::vector<std::vector<std::size_t>> routes;
    std::vector<std::size_t> primaryInputs;
    int maxSamePhaseTiles = 4;
};

enum class CombinationalClockStatus
{
    Feasible,
    InfeasibleFixedGeometry,
    Cancelled,
    Invalid
};

inline const char *combinationalClockStatusName(CombinationalClockStatus status)
{
    switch (status) {
    case CombinationalClockStatus::Feasible: return "feasible";
    case CombinationalClockStatus::InfeasibleFixedGeometry: return "infeasible_fixed_geometry";
    case CombinationalClockStatus::Cancelled: return "cancelled";
    case CombinationalClockStatus::Invalid: return "invalid";
    }
    return "invalid";
}

enum class CombinationalClockConstraintKind
{
    NonnegativeEpoch,
    PrimaryInputZero,
    StepUpper,
    StepLower,
    FixedStepUpper,
    FixedStepLower,
    GateInputAdvance,
    GateOutputAdvance,
    GateInputOutputAdvance,
    SamePhaseLimit,
    DistinctLogicEvent
};

inline const char *combinationalClockConstraintKindName(CombinationalClockConstraintKind kind)
{
    switch (kind) {
    case CombinationalClockConstraintKind::NonnegativeEpoch: return "nonnegative_epoch";
    case CombinationalClockConstraintKind::PrimaryInputZero: return "primary_input_zero";
    case CombinationalClockConstraintKind::StepUpper: return "step_upper";
    case CombinationalClockConstraintKind::StepLower: return "step_lower";
    case CombinationalClockConstraintKind::FixedStepUpper: return "fixed_step_upper";
    case CombinationalClockConstraintKind::FixedStepLower: return "fixed_step_lower";
    case CombinationalClockConstraintKind::GateInputAdvance: return "gate_input_advance";
    case CombinationalClockConstraintKind::GateOutputAdvance: return "gate_output_advance";
    case CombinationalClockConstraintKind::GateInputOutputAdvance: return "gate_input_output_advance";
    case CombinationalClockConstraintKind::SamePhaseLimit: return "same_phase_limit";
    case CombinationalClockConstraintKind::DistinctLogicEvent: return "distinct_logic_event";
    }
    return "unknown";
}

struct CombinationalClockBound
{
    static constexpr std::size_t noIndex = std::numeric_limits<std::size_t>::max();
    // T(to) - T(from) <= upper. tileCount denotes the anchored zero variable.
    // boundId is local to this exact constraint construction, not a permanent
    // identifier across changed routes/geometries.
    std::size_t boundId = noIndex;
    std::size_t from = 0, to = 0;
    std::int64_t upper = 0;
    CombinationalClockConstraintKind kind = CombinationalClockConstraintKind::StepUpper;
    std::size_t routeIndex = noIndex;
    // Indices of the affected span in problem.routes[routeIndex], irrespective
    // of the direction of the difference bound; noIndex for global anchors.
    std::size_t segmentBegin = noIndex, segmentEnd = noIndex;
};

struct CombinationalClockFeedback
{
    CombinationalClockStatus status = CombinationalClockStatus::Invalid;
    std::size_t tileCount = 0;
    bool fixedPhaseValidation = false;
    std::string message;
    std::vector<CombinationalClockBound> constraints;
    std::vector<std::int64_t> absoluteEpochs;
    // A closed, directed negative cycle of exact constraints, not a minimum
    // unsatisfiable core. The proof applies only while these actual bounds
    // remain present (and includes fixed phases if fixedPhaseValidation).
    std::vector<CombinationalClockBound> conflictWitness;
    std::int64_t witnessUpperSum = 0;
    // Exact construction metadata, retained for conditional route release.
    // Consumers must compare a rebuilt bound list before deriving contracts;
    // a partial or independently edited list is not authoritative feedback.
    CombinationalClockProblem sourceProblem;
    bool constraintsComplete = false;
};

namespace combinational_clock_detail
{
inline bool checkedAdd(std::int64_t a, std::int64_t b, std::int64_t &result)
{
    if ((b > 0 && a > std::numeric_limits<std::int64_t>::max() - b) ||
        (b < 0 && a < std::numeric_limits<std::int64_t>::min() - b)) return false;
    result = a + b;
    return true;
}

inline bool sameBound(const CombinationalClockBound &a, const CombinationalClockBound &b)
{
    return a.boundId == b.boundId && a.from == b.from && a.to == b.to &&
           a.upper == b.upper && a.kind == b.kind && a.routeIndex == b.routeIndex &&
           a.segmentBegin == b.segmentBegin && a.segmentEnd == b.segmentEnd;
}

// Construction is separate from solving so a conditional contract can check
// completeness and exact provenance in linear time, without resolving the
// original (possibly infeasible) system.
inline bool buildBounds(const CombinationalClockProblem &problem,
                        std::vector<CombinationalClockBound> &bounds,
                        std::string &error, const std::vector<int> *fixedPhases,
                        int phaseCount, const std::function<bool()> &cancelled,
                        bool &wasCancelled)
{
    bounds.clear();
    wasCancelled = false;
    const auto fail = [&](const char *message) { error = message; return false; };
    const auto interrupted = [&]() {
        if (cancelled && cancelled()) {
            wasCancelled = true;
            error = "combinational clock search cancelled";
        }
        return wasCancelled;
    };
    if (phaseCount < 2 || phaseCount > 8 || problem.tileCount == 0 ||
        problem.tileCount == std::numeric_limits<std::size_t>::max() ||
        problem.routes.empty() || problem.primaryInputs.empty() ||
        problem.maxSamePhaseTiles < 1 ||
        (fixedPhases && fixedPhases->size() != problem.tileCount))
        return fail("invalid combinational clock problem");
    using Kind = CombinationalClockConstraintKind;
    const auto addBound = [&](std::size_t from, std::size_t to, std::int64_t upper,
                              Kind kind,
                              std::size_t routeIndex = CombinationalClockBound::noIndex,
                              std::size_t segmentBegin = CombinationalClockBound::noIndex,
                              std::size_t segmentEnd = CombinationalClockBound::noIndex) {
        bounds.push_back({bounds.size(), from, to, upper, kind, routeIndex, segmentBegin, segmentEnd});
    };
    const auto zero = problem.tileCount;
    std::vector<bool> isPrimaryInput(problem.tileCount, false);
    for (std::size_t tile = 0; tile < problem.tileCount; ++tile) {
        if (tile % 256 == 0 && interrupted()) return false;
        addBound(tile, zero, 0, Kind::NonnegativeEpoch);
        if (fixedPhases && ((*fixedPhases)[tile] < 1 || (*fixedPhases)[tile] > phaseCount))
            return fail("phase outside the clock cycle");
    }
    for (const auto input : problem.primaryInputs) {
        if (input >= problem.tileCount || (fixedPhases && (*fixedPhases)[input] != 1))
            return fail("primary inputs must share epoch zero and phase one");
        isPrimaryInput[input] = true;
        addBound(zero, input, 0, Kind::PrimaryInputZero);
    }
    for (std::size_t routeIndex = 0; routeIndex < problem.routes.size(); ++routeIndex) {
        if (interrupted()) return false;
        const auto &route = problem.routes[routeIndex];
        if (route.size() < 2) return fail("logical route requires distinct source and sink");
        for (const auto tile : route)
            if (tile >= problem.tileCount) return fail("route refers to an unknown clock tile");
        for (std::size_t i = 1; i < route.size(); ++i) {
            if (i % 256 == 0 && interrupted()) return false;
            const auto from = route[i - 1], to = route[i];
            if (fixedPhases) {
                const int delta = ((*fixedPhases)[to] - (*fixedPhases)[from] + phaseCount) % phaseCount;
                if (delta > 1) return fail("route clock step is not hold or advance");
                if (i == 1 && !isPrimaryInput[route.front()] && delta != 1)
                    return fail("logic gate output port must advance into the next phase");
                if (i + 1 == route.size() && delta != 1)
                    return fail("logic gate input port must advance into the gate phase");
                addBound(from, to, delta, Kind::FixedStepUpper, routeIndex, i - 1, i);
                addBound(to, from, -delta, Kind::FixedStepLower, routeIndex, i - 1, i);
            } else {
                addBound(from, to, 1, Kind::StepUpper, routeIndex, i - 1, i);
                addBound(to, from, 0, Kind::StepLower, routeIndex, i - 1, i);
            }
            // The last wire tile must hold while its destination switches;
            // likewise a driven gate output must hold while its first wire
            // tile switches. Externally clamped PIs need no output-isolation
            // constraint, but every gate input boundary must advance.
            const bool inputBoundary = i + 1 == route.size();
            const bool outputBoundary = i == 1 && !isPrimaryInput[route.front()];
            if (inputBoundary || outputBoundary)
                addBound(to, from, -1,
                         inputBoundary && outputBoundary ? Kind::GateInputOutputAdvance :
                         inputBoundary ? Kind::GateInputAdvance : Kind::GateOutputAdvance,
                         routeIndex, i - 1, i);
            const auto limit = static_cast<std::size_t>(problem.maxSamePhaseTiles);
            if (i >= limit)
                addBound(route[i], route[i - limit], -1, Kind::SamePhaseLimit,
                         routeIndex, i - limit, i);
        }
        addBound(route.back(), route.front(), -1, Kind::DistinctLogicEvent,
                 routeIndex, 0, route.size() - 1);
    }
    error.clear();
    return true;
}
// A clamped input can drive the first wire tile during its own epoch.
// Shorten a full four-tile hold immediately after that input. Every route
// using the tile must leave the same launch pattern intact. In particular
// a crossing, gate port or shorter branch must keep the solved assignment.
inline void shortenInputHolds(const CombinationalClockProblem &problem,
                             std::vector<std::int64_t> &epochs)
{
    std::vector<bool> input(problem.tileCount, false);
    for (auto tile : problem.primaryInputs) input[tile] = true;
    std::vector<bool> eligible(problem.tileCount, true);
    for (const auto &route : problem.routes) {
        for (std::size_t i = 0; i < route.size(); ++i) {
            if (i != 1 || !input[route[0]] || route.size() < 6 ||
                epochs[route[1]] != 1 || epochs[route[4]] != 1)
                eligible[route[i]] = false;
        }
    }
    for (const auto &route : problem.routes)
        if (eligible[route[1]]) epochs[route[1]] = 0;
}
} // namespace combinational_clock_detail

// Integer difference constraints are complete for this absolute-epoch model.
// Unlike the sequential solver, no modular-resource or iteration choices
// remain, so Bellman-Ford needs neither DFS nor an external SMT dependency.
// fixedPhases, when supplied, validates an existing assignment by fixing every
// adjacent hold/advance rather than choosing a replacement assignment.
inline bool solveCombinationalClockEpochs(
    const CombinationalClockProblem &problem,
    std::vector<std::int64_t> &epochs,
    std::string *error = nullptr,
    const std::vector<int> *fixedPhases = nullptr,
    int phaseCount = 4,
    const std::function<bool()> &cancelled = {},
    CombinationalClockFeedback *feedback = nullptr)
{
    if (feedback) {
        *feedback = CombinationalClockFeedback{};
        feedback->tileCount = problem.tileCount;
        feedback->fixedPhaseValidation = fixedPhases != nullptr;
    }
    const auto fail = [&](const char *message,
                          CombinationalClockStatus status = CombinationalClockStatus::Invalid) {
        epochs.clear();
        if (error) *error = message;
        if (feedback) {
            feedback->status = status;
            feedback->message = message;
            feedback->absoluteEpochs.clear();
            if (status != CombinationalClockStatus::InfeasibleFixedGeometry) {
                feedback->conflictWitness.clear();
                feedback->witnessUpperSum = 0;
            }
            // A partial/invalid construction is not an authoritative set of
            // constraints for a snapshot.
            if (status == CombinationalClockStatus::Invalid) {
                feedback->constraints.clear();
                feedback->constraintsComplete = false;
            }
        }
        return false;
    };
    epochs.clear();
    if (cancelled && cancelled())
        return fail("combinational clock search cancelled", CombinationalClockStatus::Cancelled);
    std::vector<CombinationalClockBound> localBounds;
    auto &bounds = feedback ? feedback->constraints : localBounds;
    std::string constructionError;
    bool constructionCancelled = false;
    if (!combinational_clock_detail::buildBounds(problem, bounds, constructionError,
                                                 fixedPhases, phaseCount, cancelled,
                                                 constructionCancelled))
        return fail(constructionError.c_str(), constructionCancelled ?
                    CombinationalClockStatus::Cancelled : CombinationalClockStatus::Invalid);
    const std::size_t zero = problem.tileCount;
    if (feedback) {
        feedback->sourceProblem = problem;
        feedback->constraintsComplete = true;
    }

    std::vector<std::int64_t> distance(problem.tileCount + 1, 0);
    std::vector<std::size_t> predecessor;
    if (feedback) predecessor.assign(distance.size(), CombinationalClockBound::noIndex);
    std::size_t lastRelaxed = CombinationalClockBound::noIndex;
    bool changed = false;
    for (std::size_t pass = 0; pass < distance.size(); ++pass) {
        if (cancelled && cancelled())
            return fail("combinational clock search cancelled", CombinationalClockStatus::Cancelled);
        changed = false;
        for (const auto &bound : bounds) {
            const auto candidate = distance[bound.from] + bound.upper;
            if (distance[bound.to] > candidate) {
                distance[bound.to] = candidate;
                changed = true;
                if (feedback) {
                    predecessor[bound.to] = bound.boundId;
                    lastRelaxed = bound.to;
                }
            }
        }
        if (!changed) break;
    }
    if (changed) {
        if (feedback) {
            // Walking |V| predecessors from the last nth-pass relaxation
            // enters a cycle; predecessor edges run backwards, so reverse
            // the collected cycle to export a directly checkable proof.
            auto vertex = lastRelaxed;
            for (std::size_t i = 0; i < distance.size(); ++i) {
                if (vertex >= predecessor.size() ||
                    predecessor[vertex] == CombinationalClockBound::noIndex)
                    return fail("could not reconstruct combinational clock conflict");
                vertex = bounds[predecessor[vertex]].from;
            }
            const auto first = vertex;
            do {
                if (vertex >= predecessor.size() ||
                    predecessor[vertex] == CombinationalClockBound::noIndex ||
                    feedback->conflictWitness.size() >= distance.size())
                    return fail("could not reconstruct combinational clock conflict");
                const auto &bound = bounds[predecessor[vertex]];
                feedback->conflictWitness.push_back(bound);
                feedback->witnessUpperSum += bound.upper;
                vertex = bound.from;
            } while (vertex != first);
            std::reverse(feedback->conflictWitness.begin(), feedback->conflictWitness.end());
            if (feedback->witnessUpperSum >= 0)
                return fail("combinational clock conflict was not a negative cycle");
        }
        return fail("no globally synchronized clock epochs on this geometry",
                    CombinationalClockStatus::InfeasibleFixedGeometry);
    }
    epochs.resize(problem.tileCount);
    for (std::size_t tile = 0; tile < problem.tileCount; ++tile) {
        epochs[tile] = distance[tile] - distance[zero];
        if (fixedPhases && epochs[tile] % phaseCount + 1 != (*fixedPhases)[tile])
            return fail("clock phase disagrees with the input-anchored absolute epoch");
    }
    if (!fixedPhases && phaseCount == 4 && problem.maxSamePhaseTiles == 4)
        combinational_clock_detail::shortenInputHolds(problem, epochs);
    if (error) error->clear();
    if (feedback) {
        feedback->status = CombinationalClockStatus::Feasible;
        feedback->absoluteEpochs = epochs;
        feedback->message.clear();
    }
    return true;
}
struct CombinationalClockWindowQuery
{
    // tileCount denotes the virtual zero variable, never a physical tile.
    std::size_t source = 0, sink = 0;
};

struct CombinationalClockArrivalWindow
{
    std::size_t source = 0, sink = 0;
    bool lowerBounded = false, upperBounded = false;
    // Values are meaningful only when their corresponding flag is true.
    std::int64_t lower = 0, upper = 0;
};

struct CombinationalClockWindowFeedback
{
    CombinationalClockStatus status = CombinationalClockStatus::Invalid;
    std::size_t tileCount = 0;
    std::string message;
    // Original bound IDs/provenance survive filtering; IDs are not indices
    // into this vector after a route is released.
    std::vector<CombinationalClockBound> retainedConstraints;
    std::vector<std::int64_t> absoluteEpochs;
    std::vector<CombinationalClockBound> conflictWitness;
    std::int64_t witnessUpperSum = 0;
    std::vector<CombinationalClockArrivalWindow> windows;
};

// Exact projections of the remaining difference system after releasing all
// and only constraints belonging to the specified routes. Every other path,
// its shared tile identities, and every global anchor stay fixed. Each
// interval is individually tight; choosing values from several intervals
// independently does NOT establish joint realizability. Nor does it prove
// that a new physical path exists: final geometry and global clock solving
// are mandatory after route replacement. In particular, moving endpoints or
// changing supposedly frozen paths invalidates this conditional contract.
inline CombinationalClockWindowFeedback solveCombinationalClockArrivalWindows(
    const CombinationalClockFeedback &feedback,
    const std::vector<std::size_t> &releasedRoutes,
    const std::vector<CombinationalClockWindowQuery> &queries,
    const std::function<bool()> &cancelled = {})
{
    using Status = CombinationalClockStatus;
    using combinational_clock_detail::checkedAdd;
    constexpr auto noIndex = CombinationalClockBound::noIndex;
    CombinationalClockWindowFeedback result;
    result.tileCount = feedback.tileCount;
    const auto fail = [&](const char *message, Status status = Status::Invalid) {
        result.status = status;
        result.message = message;
        result.absoluteEpochs.clear();
        result.windows.clear();
        if (status != Status::InfeasibleFixedGeometry) {
            result.conflictWitness.clear();
            result.witnessUpperSum = 0;
        }
        if (status == Status::Invalid) result.retainedConstraints.clear();
        return result;
    };
    const auto interrupted = [&]() { return cancelled && cancelled(); };
    if (interrupted()) return fail("conditional clock search cancelled", Status::Cancelled);
    if ((feedback.status != Status::Feasible && feedback.status != Status::InfeasibleFixedGeometry) ||
        feedback.fixedPhaseValidation || !feedback.constraintsComplete ||
        feedback.tileCount != feedback.sourceProblem.tileCount || feedback.tileCount == 0 ||
        feedback.tileCount >= feedback.constraints.size())
        return fail("conditional clock input lacks complete, unfixed authoritative feedback");

    std::vector<CombinationalClockBound> rebuilt;
    std::string constructionError;
    bool constructionCancelled = false;
    if (!combinational_clock_detail::buildBounds(feedback.sourceProblem, rebuilt,
                                                constructionError, nullptr, 4, cancelled,
                                                constructionCancelled))
        return fail(constructionError.c_str(), constructionCancelled ? Status::Cancelled : Status::Invalid);
    if (rebuilt.size() != feedback.constraints.size())
        return fail("conditional clock input is incomplete or stale");
    for (std::size_t i = 0; i < rebuilt.size(); ++i) {
        if (i % 256 == 0 && interrupted()) return fail("conditional clock search cancelled", Status::Cancelled);
        if (!combinational_clock_detail::sameBound(rebuilt[i], feedback.constraints[i]))
            return fail("conditional clock input changed an exact bound or its provenance");
    }
    const auto zero = feedback.tileCount;
    const auto vertexCount = zero + 1;
    if (feedback.status == Status::Feasible) {
        if (feedback.absoluteEpochs.size() != zero || !feedback.conflictWitness.empty() ||
            feedback.witnessUpperSum != 0)
            return fail("conditional clock input has stale feasible evidence");
        for (std::size_t i = 0; i < rebuilt.size(); ++i) {
            if (i % 256 == 0 && interrupted()) return fail("conditional clock search cancelled", Status::Cancelled);
            const auto &bound = rebuilt[i];
            const auto from = bound.from == zero ? 0 : feedback.absoluteEpochs[bound.from];
            const auto to = bound.to == zero ? 0 : feedback.absoluteEpochs[bound.to];
            std::int64_t limit;
            if (!checkedAdd(from, bound.upper, limit) || to > limit)
                return fail("conditional clock input assignment violates its exact constraints");
        }
    } else {
        if (!feedback.absoluteEpochs.empty() || feedback.conflictWitness.empty())
            return fail("conditional clock input lacks its infeasibility certificate");
        std::int64_t sum = 0;
        for (std::size_t i = 0; i < feedback.conflictWitness.size(); ++i) {
            if (i % 256 == 0 && interrupted()) return fail("conditional clock search cancelled", Status::Cancelled);
            const auto &bound = feedback.conflictWitness[i];
            const auto &next = feedback.conflictWitness[(i + 1) % feedback.conflictWitness.size()];
            if (bound.boundId >= rebuilt.size() ||
                !combinational_clock_detail::sameBound(bound, rebuilt[bound.boundId]) ||
                bound.to != next.from || !checkedAdd(sum, bound.upper, sum))
                return fail("conditional clock input has a stale negative-cycle certificate");
        }
        if (sum >= 0 || sum != feedback.witnessUpperSum)
            return fail("conditional clock input negative-cycle sum is invalid");
    }
    std::vector<bool> released(feedback.sourceProblem.routes.size(), false);
    for (const auto route : releasedRoutes) {
        if (route >= released.size() || released[route])
            return fail("conditional clock release contains an unknown or duplicate route");
        released[route] = true;
    }
    for (const auto &query : queries)
        if (query.source > zero || query.sink > zero)
            return fail("conditional clock query refers to an unknown tile");
    for (const auto &bound : feedback.constraints)
        if (bound.routeIndex == noIndex || !released[bound.routeIndex])
            result.retainedConstraints.push_back(bound);

    // Bellman-Ford from an implicit super-source establishes feasibility and
    // supplies Johnson potentials for nonnegative shortest-path searches.
    std::vector<std::int64_t> potential(vertexCount, 0);
    std::vector<std::size_t> predecessor(vertexCount, noIndex);
    std::size_t lastRelaxed = noIndex;
    bool changed = false;
    for (std::size_t pass = 0; pass < vertexCount; ++pass) {
        if (interrupted()) return fail("conditional clock search cancelled", Status::Cancelled);
        changed = false;
        for (std::size_t i = 0; i < result.retainedConstraints.size(); ++i) {
            if (i % 256 == 0 && interrupted()) return fail("conditional clock search cancelled", Status::Cancelled);
            const auto &bound = result.retainedConstraints[i];
            std::int64_t candidate;
            if (!checkedAdd(potential[bound.from], bound.upper, candidate))
                return fail("conditional clock arithmetic overflow");
            if (potential[bound.to] > candidate) {
                potential[bound.to] = candidate;
                predecessor[bound.to] = i;
                lastRelaxed = bound.to;
                changed = true;
            }
        }
        if (!changed) break;
    }
    if (changed) {
        auto vertex = lastRelaxed;
        for (std::size_t i = 0; i < vertexCount; ++i) {
            if (vertex >= vertexCount || predecessor[vertex] == noIndex)
                return fail("conditional clock could not reconstruct a negative cycle");
            vertex = result.retainedConstraints[predecessor[vertex]].from;
        }
        const auto first = vertex;
        do {
            if (interrupted()) return fail("conditional clock search cancelled", Status::Cancelled);
            if (vertex >= vertexCount || predecessor[vertex] == noIndex ||
                result.conflictWitness.size() >= vertexCount)
                return fail("conditional clock could not reconstruct a negative cycle");
            const auto &bound = result.retainedConstraints[predecessor[vertex]];
            result.conflictWitness.push_back(bound);
            if (!checkedAdd(result.witnessUpperSum, bound.upper, result.witnessUpperSum))
                return fail("conditional clock witness arithmetic overflow");
            vertex = bound.from;
        } while (vertex != first);
        std::reverse(result.conflictWitness.begin(), result.conflictWitness.end());
        if (result.witnessUpperSum >= 0)
            return fail("conditional clock witness is not a negative cycle");
        return fail("frozen routes still contain incompatible absolute-clock constraints",
                    Status::InfeasibleFixedGeometry);
    }
    if (potential[zero] == std::numeric_limits<std::int64_t>::min())
        return fail("conditional clock epoch arithmetic overflow");
    result.absoluteEpochs.resize(zero);
    for (std::size_t tile = 0; tile < zero; ++tile)
        if (!checkedAdd(potential[tile], -potential[zero], result.absoluteEpochs[tile]))
            return fail("conditional clock epoch arithmetic overflow");

    using Edge = std::pair<std::size_t, std::int64_t>;
    std::vector<std::vector<Edge>> adjacency(vertexCount);
    for (const auto &bound : result.retainedConstraints) {
        std::int64_t weight;
        if (potential[bound.to] == std::numeric_limits<std::int64_t>::min() ||
            !checkedAdd(bound.upper, potential[bound.from], weight) ||
            !checkedAdd(weight, -potential[bound.to], weight) || weight < 0)
            return fail("conditional clock reduced-cost arithmetic overflow");
        adjacency[bound.from].push_back({bound.to, weight});
    }
    struct Distances {
        std::vector<std::int64_t> values;
        std::vector<bool> reached;
    };
    // Cache each distinct queried endpoint, so repeated arrival queries do
    // not run an additional graph search. Reachability has its own bit: no
    // finite sentinel is ever exposed as an infinite clock bound.
    std::vector<std::size_t> cacheIndex(vertexCount, noIndex);
    std::vector<Distances> cache;
    const auto shortestPaths = [&](std::size_t source) {
        if (cacheIndex[source] != noIndex) return true;
        Distances distances{std::vector<std::int64_t>(vertexCount, 0),
                            std::vector<bool>(vertexCount, false)};
        using Entry = std::pair<std::int64_t, std::size_t>;
        std::priority_queue<Entry, std::vector<Entry>, std::greater<Entry>> queue;
        distances.reached[source] = true;
        queue.push({0, source});
        std::size_t work = 0;
        while (!queue.empty()) {
            if (interrupted()) { result.status = Status::Cancelled; return false; }
            const auto current = queue.top();
            queue.pop();
            if (current.first != distances.values[current.second]) continue;
            for (const auto &edge : adjacency[current.second]) {
                if (++work % 256 == 0 && interrupted()) { result.status = Status::Cancelled; return false; }
                std::int64_t candidate;
                if (!checkedAdd(current.first, edge.second, candidate)) return false;
                if (!distances.reached[edge.first] || candidate < distances.values[edge.first]) {
                    distances.reached[edge.first] = true;
                    distances.values[edge.first] = candidate;
                    queue.push({candidate, edge.first});
                }
            }
        }
        if (potential[source] == std::numeric_limits<std::int64_t>::min()) return false;
        for (std::size_t tile = 0; tile < vertexCount; ++tile) {
            if (tile % 256 == 0 && interrupted()) { result.status = Status::Cancelled; return false; }
            if (distances.reached[tile] &&
                (!checkedAdd(distances.values[tile], potential[tile], distances.values[tile]) ||
                 !checkedAdd(distances.values[tile], -potential[source], distances.values[tile])))
                return false;
        }
        cacheIndex[source] = cache.size();
        cache.push_back(std::move(distances));
        return true;
    };
    for (const auto &query : queries) {
        if (!shortestPaths(query.source) || !shortestPaths(query.sink))
            return fail(result.status == Status::Cancelled ? "conditional clock search cancelled" :
                        "conditional clock shortest-path arithmetic overflow", result.status);
        const auto &forward = cache[cacheIndex[query.source]];
        const auto &backward = cache[cacheIndex[query.sink]];
        CombinationalClockArrivalWindow window;
        window.source = query.source;
        window.sink = query.sink;
        window.upperBounded = forward.reached[query.sink];
        window.lowerBounded = backward.reached[query.source];
        if (window.upperBounded) window.upper = forward.values[query.sink];
        if (window.lowerBounded) {
            if (backward.values[query.source] == std::numeric_limits<std::int64_t>::min())
                return fail("conditional clock lower-bound arithmetic overflow");
            window.lower = -backward.values[query.source];
        }
        result.windows.push_back(window);
    }
    if (interrupted()) return fail("conditional clock search cancelled", Status::Cancelled);
    result.status = Status::Feasible;
    return result;
}
} // namespace fcngraph
