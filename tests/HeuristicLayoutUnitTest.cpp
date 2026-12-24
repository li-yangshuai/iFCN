#include <layout/algorithms/adaptiveGrid.h>
#include <layout/algorithms/genetic.h>
#include <layout/algorithms/combinationalClock.h>
#include <layout/algorithms/fixedPhaseCodec.h>
#include <array>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <unordered_set>
#include <unistd.h>

using namespace fcngraph;

namespace {
void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

std::vector<position> axisPath(position from, position to) {
    std::vector<position> result{from};
    while (from.first < to.first) { ++from.first; result.push_back(from); }
    while (from.second < to.second) { ++from.second; result.push_back(from); }
    require(from == to, "Test path must be right/down monotone");
    return result;
}

void requireNegativeClockWitness(const CombinationalClockFeedback& feedback) {
    require(feedback.status == CombinationalClockStatus::InfeasibleFixedGeometry,
            "Clock conflict did not report fixed-geometry infeasibility");
    require(!feedback.conflictWitness.empty() && feedback.absoluteEpochs.empty(),
            "Clock conflict lacks a witness or retains a false feasible assignment");
    std::int64_t sum = 0;
    std::set<std::size_t> routeSources;
    for (std::size_t i = 0; i < feedback.conflictWitness.size(); ++i) {
        const auto& bound = feedback.conflictWitness[i];
        const auto& next = feedback.conflictWitness[(i + 1) % feedback.conflictWitness.size()];
        require(bound.to == next.from, "Clock witness is not a closed directed cycle");
        require(bound.boundId < feedback.constraints.size(), "Clock witness has no source constraint");
        const auto& original = feedback.constraints[bound.boundId];
        require(original.from == bound.from && original.to == bound.to &&
                original.upper == bound.upper && original.kind == bound.kind &&
                original.routeIndex == bound.routeIndex &&
                original.segmentBegin == bound.segmentBegin && original.segmentEnd == bound.segmentEnd,
                "Clock witness changed a source constraint or its provenance");
        if (bound.routeIndex != CombinationalClockBound::noIndex)
            routeSources.insert(bound.routeIndex);
        sum += bound.upper;
    }
    require(sum < 0 && sum == feedback.witnessUpperSum,
            "Clock witness is not an independently checkable negative cycle");
    require(routeSources.size() >= 2, "Reconvergent conflict lost its multiple route sources");
}

void testFixedClockTemplate() {
    using phase_codec::encodeFixedClockTemplate;
    const position offset{2, 1}, origin{5, 6};
    for (const auto scheme : {CLOCK_SCHEME::TDD, CLOCK_SCHEME::USE, CLOCK_SCHEME::RES}) {
        GridChessboard board(scheme, {0, 0}, {1, 1}, offset);
        std::map<position, int> phases;
        // The cropped layout is only one row high, but it still needs a
        // complete period. The final point repeats the first template row.
        for (unsigned x = 5; x <= 10; ++x)
            phases[{x, 6}] = board.getCoorPos_Phase(x, 6) - 1;
        phase_codec::PhaseMatrix expected(4, std::vector<int>(4));
        for (unsigned y = 0; y < 4; ++y)
            for (unsigned x = 0; x < 4; ++x)
                expected[y][x] = board.getCoorPos_Phase(x + 5, y + 6) - 1;
        require(encodeFixedClockTemplate(phases, scheme, 4, offset, origin) ==
                "#phase codec: phase_count=4, block_size=4, encoding=periodic_hex_2bit_row_major\n"
                "tile(0,0):0x" + phase_codec::encodeMatrixToPackedHex(expected, 4, 4) + ";\n",
                "Cropped fixed clock lost the grid offset or repeated the matrix");
        phases[{10, 6}] ^= 1;
        require(!encodeFixedClockTemplate(phases, scheme, 4, offset, origin),
                "An edited phase outside the first period was compressed");
    }
    const std::map<position, int> wave{{{5, 6}, 2}, {{10, 6}, 1}};
    require(encodeFixedClockTemplate(wave, CLOCK_SCHEME::TDD, 3, offset, origin) ==
            "#phase codec: phase_count=3, block_size=3, encoding=periodic_hex_2bit_row_major\n"
            "tile(0,0):0x122409;\n", "Three-phase 2DDWave used a four-phase period");
}

void testFixedGridRouting() {
    require(isGeneticGridSizeAllowed(1024, 1024) && isGeneticGridSizeAllowed(2048, 512) &&
            !isGeneticGridSizeAllowed(0, 8) && !isGeneticGridSizeAllowed(1024, 1025) &&
            !isGeneticGridSizeAllowed(65536, 65536), "GA grid size limit or overflow check failed");

    // Dense power-of-two grids used to hash whole diagonals into one bucket.
    std::unordered_set<std::size_t> hashes;
    for (unsigned x = 0; x < 128; ++x)
        for (unsigned y = 0; y < 128; ++y)
            hashes.insert(PositionHash{}({x, y}));
    require(hashes.size() > 128 * 128 * 9 / 10, "Fixed-grid coordinate hash collapsed dense keys");

    for (const auto scheme : {CLOCK_SCHEME::USE, CLOCK_SCHEME::RES, CLOCK_SCHEME::TDD}) {
        GridChessboard board(scheme, {0, 0}, {130, 1}, {4, 8});
        require(board.getPatternOffset() == position{} && board.gridMap.size() == 130,
                "Single-pass board construction lost offset normalization or dimensions");
        board.placeNode({0, 0});
        board.placeNode({129, 0});
        Astar limited(board, true, 80.0);
        require(limited.findPath({0, 0}, {129, 0}).empty(),
                "Long GA routes changed an explicit A* cost limit");
        auto gaRouter = Astar::forGeneticLayout(board);
        require(gaRouter.findPath({0, 0}, {129, 0}) == axisPath({0, 0}, {129, 0}),
                "An unobstructed fixed-clock GA route stopped at the legacy cost limit");
    }
}

void testClockConflictEvidence() {
    std::vector<std::int64_t> epochs{99};
    std::string error;
    CombinationalClockFeedback feedback;

    // The direct PI-to-gate route permits one advance, but its other fanin
    // passes a logic gate and requires three. All routes exist: the conflict
    // is in their joint absolute timing, not a routing-failure count.
    CombinationalClockProblem conflict;
    conflict.tileCount = 4;
    conflict.primaryInputs = {0};
    conflict.routes = {{0, 3}, {0, 1}, {1, 2, 3}};
    require(!solveCombinationalClockEpochs(conflict, epochs, &error, nullptr, 4, {}, &feedback) &&
            epochs.empty(), "Contradictory reconvergent geometry was accepted");
    requireNegativeClockWitness(feedback);
    require(!feedback.fixedPhaseValidation && feedback.tileCount == conflict.tileCount,
            "Clock proof scope omitted geometry/phase-validation metadata");
    for (const auto& bound : feedback.constraints) {
        if (bound.routeIndex == CombinationalClockBound::noIndex) continue;
        require(bound.routeIndex < conflict.routes.size(), "Clock provenance references an unknown route");
        const auto& route = conflict.routes[bound.routeIndex];
        require(bound.segmentBegin < bound.segmentEnd && bound.segmentEnd < route.size(),
                "Clock provenance references an invalid segment span");
    }

    // Rebuilding the actual short route removes its old upper bound. Merely
    // changing the route name would not remove the prior contradiction.
    auto repaired = conflict;
    repaired.tileCount = 6;
    repaired.routes[0] = {0, 4, 5, 3};
    require(solveCombinationalClockEpochs(repaired, epochs, &error, nullptr, 4, {}, &feedback),
            "Clock repair with sufficient path advances was rejected");
    require(feedback.status == CombinationalClockStatus::Feasible && error.empty() &&
            feedback.absoluteEpochs == epochs && feedback.conflictWitness.empty() &&
            feedback.witnessUpperSum == 0 && epochs.at(0) == 0 && epochs.at(3) == 3,
            "Clock feedback retained stale conflict evidence or lost absolute epochs");
    for (const auto& bound : feedback.constraints) {
        const auto from = bound.from == repaired.tileCount ? 0 : epochs.at(bound.from);
        const auto to = bound.to == repaired.tileCount ? 0 : epochs.at(bound.to);
        require(to - from <= bound.upper, "Feasible clock assignment violates exported exact constraints");
    }

    // A shared tile has a single absolute epoch: the first two routes force
    // tile 2 to epoch >= 2, while the third route bounds it by one.
    CombinationalClockProblem shared;
    shared.tileCount = 5;
    shared.primaryInputs = {0};
    shared.routes = {{0, 1}, {1, 2}, {0, 2, 3}};
    require(!solveCombinationalClockEpochs(shared, epochs, &error, nullptr, 4, {}, &feedback),
            "Shared clock tile was incorrectly assigned independent route epochs");
    requireNegativeClockWitness(feedback);
    shared.routes[2] = {0, 4, 3};
    require(solveCombinationalClockEpochs(shared, epochs, &error, nullptr, 4, {}, &feedback),
            "Separating conflicting shared tiles did not restore clock feasibility");

    // Local phase steps are all legal, and the arrivals have the same phase,
    // but the long fanin arrives a whole cycle later than the direct fanin.
    CombinationalClockProblem fixed;
    fixed.tileCount = 6;
    fixed.primaryInputs = {0};
    fixed.routes = {{0, 1}, {0, 2, 3, 4, 5, 1}};
    std::vector<int> phases{1, 2, 2, 3, 4, 1};
    require(!solveCombinationalClockEpochs(fixed, epochs, &error, &phases, 4, {}, &feedback),
            "Whole-cycle fixed-phase reconvergence was accepted");
    requireNegativeClockWitness(feedback);
    require(feedback.fixedPhaseValidation, "Fixed-phase conflict lost its scoped assumption");

    require(!solveCombinationalClockEpochs(repaired, epochs, &error, nullptr, 4,
                                          [] { return true; }, &feedback) &&
            feedback.status == CombinationalClockStatus::Cancelled && epochs.empty() &&
            feedback.absoluteEpochs.empty() && feedback.conflictWitness.empty() &&
            feedback.constraints.empty(), "Cancelled clock solve retained an infeasibility proof");
    int cancellationChecks = 0;
    require(!solveCombinationalClockEpochs(conflict, epochs, &error, nullptr, 4,
                                          [&] { return ++cancellationChecks >= 3; }, &feedback) &&
            feedback.status == CombinationalClockStatus::Cancelled && epochs.empty() &&
            feedback.conflictWitness.empty(), "Mid-solve cancellation was mistaken for unsatisfiability");

    auto invalid = repaired;
    invalid.routes[0].back() = invalid.tileCount;
    require(!solveCombinationalClockEpochs(invalid, epochs, &error, nullptr, 4, {}, &feedback) &&
            feedback.status == CombinationalClockStatus::Invalid && epochs.empty() &&
            feedback.constraints.empty() && feedback.conflictWitness.empty(),
            "Invalid route retained partial authoritative clock constraints");
    // Existing fixed-phase semantics reject an unanchored unused tile whose
    // requested phase differs from the chosen epoch; failure must clear all
    // output epochs, including those already copied before this final check.
    CombinationalClockProblem unused;
    unused.tileCount = 3;
    unused.primaryInputs = {0};
    unused.routes = {{0, 1}};
    phases = {1, 2, 3};
    require(!solveCombinationalClockEpochs(unused, epochs, &error, &phases, 4, {}, &feedback) &&
            feedback.status == CombinationalClockStatus::Invalid && epochs.empty() &&
            feedback.absoluteEpochs.empty() && feedback.conflictWitness.empty(),
            "Post-solve fixed-phase rejection leaked partial epochs or a false proof");
    require(solveCombinationalClockEpochs(repaired, epochs),
            "Optional feedback changed the backward-compatible clock solver contract");
}

CombinationalClockFeedback clockFeedbackFor(const CombinationalClockProblem& problem) {
    CombinationalClockFeedback feedback;
    std::vector<std::int64_t> epochs;
    solveCombinationalClockEpochs(problem, epochs, nullptr, nullptr, 4, {}, &feedback);
    require(feedback.constraintsComplete &&
            (feedback.status == CombinationalClockStatus::Feasible ||
             feedback.status == CombinationalClockStatus::InfeasibleFixedGeometry),
            "Clock test did not construct authoritative feedback");
    return feedback;
}

void requireConditionalWitness(const CombinationalClockWindowFeedback& result,
                               const CombinationalClockFeedback& original,
                               const std::vector<std::size_t>& released) {
    require(result.status == CombinationalClockStatus::InfeasibleFixedGeometry &&
            !result.conflictWitness.empty() && result.windows.empty() && result.absoluteEpochs.empty(),
            "Conditional infeasibility leaked feasible output or lacks a certificate");
    std::int64_t sum = 0;
    for (std::size_t i = 0; i < result.conflictWitness.size(); ++i) {
        const auto& bound = result.conflictWitness[i];
        const auto& next = result.conflictWitness[(i + 1) % result.conflictWitness.size()];
        require(bound.to == next.from && bound.boundId < original.constraints.size() &&
                combinational_clock_detail::sameBound(bound, original.constraints[bound.boundId]) &&
                std::find(released.begin(), released.end(), bound.routeIndex) == released.end(),
                "Conditional witness changed an original bound or used a released route");
        sum += bound.upper;
    }
    require(sum < 0 && sum == result.witnessUpperSum,
            "Conditional certificate is not a closed negative cycle");
}

void testConditionalClockWindows() {
    using Status = CombinationalClockStatus;
    CombinationalClockProblem conflict;
    conflict.tileCount = 4;
    conflict.primaryInputs = {0};
    conflict.routes = {{0, 3}, {0, 3}, {0, 1}, {1, 2, 3}};
    const auto feedback = clockFeedbackFor(conflict);
    const auto oneReleased = solveCombinationalClockArrivalWindows(feedback, {0}, {{0, 3}});
    requireConditionalWitness(oneReleased, feedback, {0});
    const auto twoReleased = solveCombinationalClockArrivalWindows(feedback, {0, 1}, {{0, 3}, {3, 0}});
    require(twoReleased.status == Status::Feasible && twoReleased.windows.size() == 2 &&
            twoReleased.windows[0].lowerBounded && twoReleased.windows[0].upperBounded &&
            twoReleased.windows[0].lower == 3 && twoReleased.windows[0].upper == 3 &&
            twoReleased.windows[1].lower == -3 && twoReleased.windows[1].upper == -3,
            "Releasing both short fanins did not expose the exact frozen long-path arrival");
    std::size_t retained = 0;
    for (const auto& bound : feedback.constraints) {
        if (bound.routeIndex == 0 || bound.routeIndex == 1) continue;
        require(retained < twoReleased.retainedConstraints.size() &&
                combinational_clock_detail::sameBound(bound, twoReleased.retainedConstraints[retained++]),
                "Conditional release changed a frozen bound or anchor");
    }
    require(retained == twoReleased.retainedConstraints.size(), "Conditional release invented a bound");

    // Old endpoints remain queryable even if all routes are released. Tile
    // 4 is the virtual anchored zero, whereas free tile 3 has no finite upper
    // epoch. Two unconnected nonnegative tiles have an unbounded difference.
    const auto anchors = solveCombinationalClockArrivalWindows(
        feedback, {0, 1, 2, 3}, {{0, 3}, {3, 0}, {3, 2}, {4, 3}, {4, 0}, {3, 3}});
    require(anchors.status == Status::Feasible && anchors.windows.size() == 6 &&
            anchors.retainedConstraints.size() == 5 && anchors.absoluteEpochs == std::vector<std::int64_t>(4, 0),
            "Releasing all routes did not leave a valid anchor-only system");
    require(anchors.windows[0].lowerBounded && anchors.windows[0].lower == 0 &&
            !anchors.windows[0].upperBounded && !anchors.windows[1].lowerBounded &&
            anchors.windows[1].upperBounded && anchors.windows[1].upper == 0 &&
            !anchors.windows[2].lowerBounded && !anchors.windows[2].upperBounded &&
            anchors.windows[3].lowerBounded && anchors.windows[3].lower == 0 &&
            !anchors.windows[3].upperBounded && anchors.windows[4].lowerBounded &&
            anchors.windows[4].upperBounded && anchors.windows[4].lower == 0 &&
            anchors.windows[4].upper == 0 && anchors.windows[5].lowerBounded &&
            anchors.windows[5].upperBounded && anchors.windows[5].lower == 0 && anchors.windows[5].upper == 0,
            "Conditional windows confused a physical tile with zero or fabricated finite bounds");

    CombinationalClockProblem coupled;
    coupled.tileCount = 4;
    coupled.primaryInputs = {0};
    coupled.routes = {{0, 3, 1}, {1, 2}};
    const auto coupledFeedback = clockFeedbackFor(coupled);
    const auto windows = solveCombinationalClockArrivalWindows(coupledFeedback, {}, {{0, 1}, {0, 2}, {1, 2}});
    require(windows.status == Status::Feasible && windows.windows[0].lower == 1 &&
            windows.windows[0].upper == 2 && windows.windows[1].lower == 2 &&
            windows.windows[1].upper == 3 && windows.windows[2].lower == 1 && windows.windows[2].upper == 1,
            "Exact arrival projection lost a gate's coupled timing");
    // T1=1 and T2=3 each belong to their individual arrival intervals, but
    // they cannot coexist because the frozen gate-to-gate route forces +1.
    bool incompatibleChoiceHasWitness = false;
    for (std::int64_t internal = 0; internal <= 4; ++internal) {
        const std::vector<std::int64_t> candidate{0, 1, 3, internal, 0};
        bool valid = true;
        for (const auto& bound : windows.retainedConstraints)
            if (candidate[bound.to] - candidate[bound.from] > bound.upper) valid = false;
        incompatibleChoiceHasWitness |= valid;
    }
    require(!incompatibleChoiceHasWitness, "Independent conditional windows were mistaken for joint feasibility");

    const auto expectInvalid = [&](const CombinationalClockFeedback& input,
                                   std::vector<std::size_t> released = {},
                                   std::vector<CombinationalClockWindowQuery> queries = {{0, 1}}) {
        const auto result = solveCombinationalClockArrivalWindows(input, released, queries);
        require(result.status == Status::Invalid && result.windows.empty() &&
                result.absoluteEpochs.empty() && result.conflictWitness.empty() &&
                result.retainedConstraints.empty(), "Stale/invalid input produced an authoritative clock contract");
    };
    auto stale = coupledFeedback;
    stale.constraintsComplete = false;
    expectInvalid(stale);
    stale = coupledFeedback; stale.status = Status::Cancelled; expectInvalid(stale);
    stale = coupledFeedback; stale.status = Status::Invalid; expectInvalid(stale);
    stale = coupledFeedback; stale.fixedPhaseValidation = true; expectInvalid(stale);
    stale = coupledFeedback; ++stale.tileCount; expectInvalid(stale);
    stale = coupledFeedback; stale.constraints.pop_back(); expectInvalid(stale);
    stale = coupledFeedback; ++stale.constraints[0].boundId; expectInvalid(stale);
    stale = coupledFeedback; stale.constraints[0].routeIndex = 0; expectInvalid(stale, {0});
    stale = coupledFeedback; stale.constraints.back().upper = std::numeric_limits<std::int64_t>::max(); expectInvalid(stale);
    stale = coupledFeedback; stale.sourceProblem.routes[0][1] = 2; expectInvalid(stale);
    stale = coupledFeedback; stale.absoluteEpochs[0] = 1; expectInvalid(stale);
    stale = coupledFeedback; stale.absoluteEpochs[1] = std::numeric_limits<std::int64_t>::max(); expectInvalid(stale);
    stale = feedback; ++stale.conflictWitness[0].upper; expectInvalid(stale);
    stale = feedback; ++stale.witnessUpperSum; expectInvalid(stale);
    expectInvalid(coupledFeedback, {2});
    expectInvalid(coupledFeedback, {0, 0});
    expectInvalid(coupledFeedback, {}, {{0, 5}});
    expectInvalid(coupledFeedback, {}, {{5, 0}});

    int checks = 0;
    require(solveCombinationalClockArrivalWindows(coupledFeedback, {}, {{0, 1}, {0, 2}},
                                                  [&] { ++checks; return false; }).status == Status::Feasible,
            "Non-cancelling callback changed conditional feasibility");
    for (const int stop : {1, checks / 3, 2 * checks / 3, checks}) {
        int calls = 0;
        const auto result = solveCombinationalClockArrivalWindows(coupledFeedback, {}, {{0, 1}, {0, 2}},
                                                                  [&] { return ++calls >= stop; });
        require(result.status == Status::Cancelled && result.windows.empty() &&
                result.absoluteEpochs.empty() && result.conflictWitness.empty(),
                "Conditional cancellation leaked a partial feasible interval or negative-cycle proof");
    }
    std::int64_t value = 0;
    require(!combinational_clock_detail::checkedAdd(std::numeric_limits<std::int64_t>::max(), 1, value) &&
            !combinational_clock_detail::checkedAdd(std::numeric_limits<std::int64_t>::min(), -1, value) &&
            combinational_clock_detail::checkedAdd(std::numeric_limits<std::int64_t>::min(),
                                                   std::numeric_limits<std::int64_t>::max(), value) && value == -1,
            "Conditional arithmetic overflow guards failed at integer limits");
}

void testConditionalClockWindowsAgainstEnumeration() {
    // For these four-variable systems all finite shortest-path bounds have
    // magnitude at most four (simple paths, weights in {-1,0,1}). Enumerating
    // epochs through eight reaches every finite extremum and witnesses a
    // value beyond four in either unbounded direction; no graph solver is
    // used by this independent oracle.
    const std::vector<std::vector<std::size_t>> routePool{
        {0, 1}, {0, 2}, {0, 3}, {1, 2}, {2, 3}, {1, 3},
        {0, 1, 2}, {0, 2, 1}, {0, 2, 3}, {0, 3, 2}, {1, 2, 3}, {2, 1, 3}};
    std::vector<CombinationalClockWindowQuery> queries;
    for (std::size_t from = 0; from <= 4; ++from)
        for (std::size_t to = 0; to <= 4; ++to) queries.push_back({from, to});
    std::size_t verified = 0;
    for (const auto& first : routePool) for (const auto& second : routePool) {
        CombinationalClockProblem problem;
        problem.tileCount = 4;
        problem.primaryInputs = {0};
        problem.routes = {first, second};
        problem.maxSamePhaseTiles = 2;
        const auto feedback = clockFeedbackFor(problem);
        for (unsigned int releaseMask = 0; releaseMask < 4; ++releaseMask) {
            std::vector<std::size_t> released;
            for (std::size_t route = 0; route < 2; ++route)
                if ((releaseMask & (1U << route)) != 0) released.push_back(route);
            std::vector<CombinationalClockBound> expectedBounds;
            for (const auto& bound : feedback.constraints)
                if (std::find(released.begin(), released.end(), bound.routeIndex) == released.end())
                    expectedBounds.push_back(bound);
            const auto result = solveCombinationalClockArrivalWindows(feedback, released, queries);
            require(result.retainedConstraints.size() == expectedBounds.size(), "Conditional oracle found missing frozen constraints");
            for (std::size_t i = 0; i < expectedBounds.size(); ++i)
                require(combinational_clock_detail::sameBound(expectedBounds[i], result.retainedConstraints[i]),
                        "Conditional oracle found changed frozen constraints");
            std::vector<std::int64_t> minimum(queries.size(), 99), maximum(queries.size(), -99);
            bool feasible = false;
            for (std::int64_t t1 = 0; t1 <= 8; ++t1)
                for (std::int64_t t2 = 0; t2 <= 8; ++t2)
                    for (std::int64_t t3 = 0; t3 <= 8; ++t3) {
                        const std::array<std::int64_t, 5> assignment{0, t1, t2, t3, 0};
                        bool valid = true;
                        for (const auto& bound : expectedBounds)
                            if (assignment[bound.to] - assignment[bound.from] > bound.upper) { valid = false; break; }
                        if (!valid) continue;
                        feasible = true;
                        for (std::size_t i = 0; i < queries.size(); ++i) {
                            const auto difference = assignment[queries[i].sink] - assignment[queries[i].source];
                            minimum[i] = std::min(minimum[i], difference);
                            maximum[i] = std::max(maximum[i], difference);
                        }
                    }
            require((result.status == CombinationalClockStatus::Feasible) == feasible,
                    "Conditional feasibility disagreed with exhaustive integer epochs");
            if (!feasible) {
                requireConditionalWitness(result, feedback, released);
            } else {
                require(result.windows.size() == queries.size(), "Conditional oracle lost an arrival query");
                for (const auto& bound : expectedBounds) {
                    const auto from = bound.from == 4 ? 0 : result.absoluteEpochs.at(bound.from);
                    const auto to = bound.to == 4 ? 0 : result.absoluteEpochs.at(bound.to);
                    require(to - from <= bound.upper, "Conditional feasible witness violates retained constraints");
                }
                for (std::size_t i = 0; i < queries.size(); ++i) {
                    const auto& window = result.windows[i];
                    require(window.source == queries[i].source && window.sink == queries[i].sink &&
                            (window.lowerBounded ? window.lower == minimum[i] : minimum[i] < -4) &&
                            (window.upperBounded ? window.upper == maximum[i] : maximum[i] > 4),
                            "Conditional shortest-path interval is not tight or mislabeled unbounded");
                }
            }
            ++verified;
        }
    }
    require(verified == 576, "Conditional exhaustive oracle skipped a route-release combination");
}
}

int main() {
    char temporary[] = "/tmp/ifcn-heuristic-contract-XXXXXX";
    if (!mkdtemp(temporary)) return 1;
    const auto directory = std::filesystem::path(temporary);
    struct Cleanup { std::filesystem::path path; ~Cleanup() { std::filesystem::remove_all(path); } } cleanup{directory};
    const auto source = directory / "and.v";
    std::ofstream(source) << "module top(input a, input b, output y); assign y=a&b; endmodule\n";
    try {
        testFixedClockTemplate();
        testFixedGridRouting();
        testClockConflictEvidence();
        testConditionalClockWindows();
        testConditionalClockWindowsAgainstEnumeration();
        GridChessboard alignedUse(CLOCK_SCHEME::USE, {0, 0}, {8, 8});
        using PhaseTile = std::array<std::array<uint8_t, 4>, 4>;
        const auto captureTile = [&]() {
            PhaseTile tile{};
            for (unsigned int y = 0; y < 4; ++y)
                for (unsigned int x = 0; x < 4; ++x)
                    tile[y][x] = alignedUse.getCoorPos_Phase(x, y);
            return tile;
        };
        alignedUse.setPatternOffset(0, 0);
        const auto unshiftedUse = captureTile();
        alignedUse.setPatternOffset(1, 0);
        require(captureTile() != unshiftedUse,
                "A nonzero USE offset did not change the aligned clock template");
        for (unsigned int offsetY = 0; offsetY < 4; ++offsetY) {
            for (unsigned int offsetX = 0; offsetX < 4; ++offsetX) {
                alignedUse.setPatternOffset(offsetX, offsetY);
                GridChessboard direct(CLOCK_SCHEME::USE, {0, 0}, {8, 8}, {offsetX, offsetY});
                require(alignedUse.getPatternOffset() == position{offsetX, offsetY},
                        "USE pattern offset was not retained in normalized form");
                const auto expectedTile = captureTile();
                for (unsigned int y = 0; y < 8; ++y) {
                    for (unsigned int x = 0; x < 8; ++x) {
                        const position from{x, y};
                        const auto fromPhase = alignedUse.getCoorPos_Phase(x, y);
                        require(alignedUse.gridMap.at(from).getPhase() == fromPhase,
                                "USE cell phase did not follow the selected pattern offset");
                        require(direct.gridMap.at(from).getPhase() == fromPhase &&
                                direct.getPosssibleDirection(from) == alignedUse.getPosssibleDirection(from),
                                "Single-pass grid and translated grid disagree");
                        for (const auto& to : alignedUse.getPosssibleDirection(from)) {
                            require(to.first < 8 && to.second < 8 &&
                                    alignedUse.gridMap.count(to) == 1,
                                    "USE direction escaped the half-open board boundary");
                            const auto toPhase = alignedUse.getCoorPos_Phase(to.first, to.second);
                            require((toPhase + 4 - fromPhase) % 4 == 1,
                                    "USE fixed-routing direction did not advance one phase");
                        }
                    }
                }
                alignedUse.setPatternOffset(offsetX + 4, offsetY + 8);
                require(alignedUse.getPatternOffset() == position{offsetX, offsetY} &&
                        captureTile() == expectedTile,
                        "USE offsets separated by a pattern period were not equivalent");
            }
        }

        Parse parse;
        parse.parseVerilog(source.string());
        parse.optimizeAIOG_DRC(2, 2, 2, 2, 2, 2);
        parse.optimizeBufferNode();
        parse.caculateSameLayerNodeRoutePair();
        const unsigned int a = parse.getVertexIndex("a"), b = parse.getVertexIndex("b"), y = parse.getVertexIndex("y");
        require(parse.getEffectiveNodes().size() == 3 && parse.getNodeType(y) == "and", "Unexpected AND fixture topology");
        for (const auto scheme : {CLOCK_SCHEME::USE, CLOCK_SCHEME::RES, CLOCK_SCHEME::TDD}) {
            GridChessboard fixed(scheme, {0, 0}, {8, 8});
            Astar fixedRouter(fixed);
            for (int trial = 0; trial < 12; ++trial) {
                Individual placed(parse, fixed, fixedRouter);
                require(placed.nodeindex_pos.size() == 3, "Initialization lost nodes despite sufficient launch sites");
                for (const auto input : {a, b}) {
                    const auto pos = placed.nodeindex_pos.at(input);
                    require(fixed.getCoorPos_Phase(pos.first, pos.second) == 1,
                            "Primary input initialized outside its fixed phase-1 launch sites");
                }
                if (scheme == CLOCK_SCHEME::TDD) {
                    const auto first = placed.nodeindex_pos.at(a), second = placed.nodeindex_pos.at(b);
                    require(first.first + first.second == second.first + second.second,
                            "TDD inputs were initialized on different absolute launch diagonals");
                }
                placed.mutateNodes(20);
                std::set<position> occupied;
                for (const auto& node : placed.nodeindex_pos) {
                    require(occupied.insert(node.second).second, "Mutation introduced duplicate node positions");
                    require(node.second.first < 8 && node.second.second < 8, "Mutation escaped the fixed grid");
                }
                for (const auto input : {a, b}) {
                    const auto pos = placed.nodeindex_pos.at(input);
                    require(fixed.getCoorPos_Phase(pos.first, pos.second) == 1,
                            "Mutation moved a primary input outside phase 1");
                }
                if (scheme == CLOCK_SCHEME::TDD) {
                    const auto first = placed.nodeindex_pos.at(a), second = placed.nodeindex_pos.at(b);
                    require(first.first + first.second == second.first + second.second,
                            "TDD input mutation changed its launch diagonal");
                }
            }
            Individual seed(parse, fixed, fixedRouter, {});
            require(seed.placeClockReachableNodes(0) && seed.nodeindex_pos.size() == 3,
                    "Bounded fixed-pattern seed failed the deterministic AND topology");
            const auto shortest = [&](position start, position target) {
                std::queue<position> pending;
                std::map<position, unsigned> distance{{start, 0}};
                pending.push(start);
                while (!pending.empty()) {
                    const auto from = pending.front(); pending.pop();
                    if (from == target) return distance.at(from);
                    for (const auto to : fixed.getPosssibleDirection(from)) {
                        if (to.first >= 8 || to.second >= 8 || distance.count(to)) continue;
                        if ((fixed.getCoorPos_Phase(to.first, to.second) + 4 -
                             fixed.getCoorPos_Phase(from.first, from.second)) % 4 != 1) continue;
                        distance[to] = distance.at(from) + 1;
                        pending.push(to);
                    }
                }
                return std::numeric_limits<unsigned>::max();
            };
            const auto distanceA = shortest(seed.nodeindex_pos.at(a), seed.nodeindex_pos.at(y));
            const auto distanceB = shortest(seed.nodeindex_pos.at(b), seed.nodeindex_pos.at(y));
            require(distanceA > 0 && distanceA != std::numeric_limits<unsigned>::max() && distanceA == distanceB,
                    "Fixed-pattern seed did not align both shortest fanin arrival epochs");
        }
        // Compare the analytic launch diagonal with exhaustive enumeration.
        // A board above 4096 sites also exercises the random fallback directly.
        const position origin{5, 2};
        for (const position size : {position{1, 6}, position{2, 2}, position{2, 4},
                                    position{5, 2}, position{7, 6}, position{65, 64}}) {
            const position end{origin.first + size.first, origin.second + size.second};
            GridChessboard shifted(CLOCK_SCHEME::TDD, origin, end);
            Astar shiftedRouter(shifted);
            for (unsigned offset = 0; offset < 4; ++offset) {
                shifted.setPatternOffset(offset, 3);
                std::map<unsigned, unsigned> launches;
                for (const auto& cell : shifted.gridMap) {
                    const auto p = cell.first;
                    if (shifted.getCoorPos_Phase(p.first, p.second) == 1) ++launches[p.first + p.second];
                }
                const auto expected = std::find_if(launches.begin(), launches.end(),
                                                   [](const auto& diagonal) { return diagonal.second >= 2; });
                Individual candidate(parse, shifted, shiftedRouter);
                if (expected == launches.end()) {
                    require(candidate.nodeindex_pos.empty(), "2DDWave accepted an undersized launch diagonal");
                    continue;
                }
                for (int trial = 0; trial < 2; ++trial) {
                    require(candidate.validPlacement(true), "Shifted 2DDWave placement escaped board or launch constraints");
                    for (const auto node : {a, b}) {
                        const auto p = candidate.nodeindex_pos.at(node);
                        require(p.first + p.second == expected->first,
                                "2DDWave launch missed the earliest feasible shifted diagonal");
                    }
                    if (!trial) candidate.mutateNodes(12);
                }
            }
        }

        // Four free sites suffice for three nodes, but the single phase-1 site
        // cannot host both PIs. Initialization must fail cleanly and terminate.
        GridChessboard insufficientLaunch(CLOCK_SCHEME::TDD, {0, 0}, {4, 1});
        Astar insufficientRouter(insufficientLaunch);
        Individual impossible(parse, insufficientLaunch, insufficientRouter);
        require(impossible.nodeindex_pos.empty() && !impossible.is_placed &&
                impossible.validation_error.find("phase-1") != std::string::npos,
                "Insufficient primary-input clock capacity retained a partial placement");
        GeneticAlgorithm impossibleGa(parse, insufficientLaunch, insufficientRouter, 1, 2, .9, .5);
        require(!impossibleGa.gaRun() && impossibleGa.best_individuals.empty(),
                "GA accepted a board with insufficient primary-input launch capacity");

        GridChessboard occupiedLaunch(CLOCK_SCHEME::TDD, {0, 0}, {5, 1});
        Astar occupiedRouter(occupiedLaunch);
        Individual constrained(parse, occupiedLaunch, occupiedRouter, {{a, {0, 0}}, {b, {4, 0}}, {y, {2, 0}}});
        constrained.mutateNodes(20);
        require(constrained.nodeindex_pos.at(a) == position{0, 0} &&
                constrained.nodeindex_pos.at(b) == position{4, 0},
                "Mutation escaped the launch phase when no other phase-1 site was free");
        auto wrongLaunch = constrained;
        wrongLaunch.nodeindex_pos = {{a, {1, 0}}, {b, {4, 0}}, {y, {2, 0}}};
        wrongLaunch.add_placement_value_to();
        require(!wrongLaunch.is_placed, "Placement scoring accepted a wrong-phase primary input");

        GridChessboard board(CLOCK_SCHEME::TDD, {0, 0}, {10, 10});
        Astar router(board);
        Individual valid(parse, board, router, {{a, {1, 3}}, {b, {3, 1}}, {y, {3, 3}}});
        valid.routes = {{{a, y}, axisPath({1, 3}, {3, 3})}, {{b, y}, axisPath({3, 1}, {3, 3})}};
        valid.is_placed = valid.is_routed = true;
        valid.fitness = 5;
        const auto originalNodes = valid.nodeindex_pos;
        const auto originalRoutes = valid.routes;
        const auto originalGrid = board.gridMap;
        require(valid.validateLayout(), "Legal fixed-clock AND was rejected");
        require(valid.is_synced && valid.validation_error.empty(), "Legal validation state missing");
        require(valid.metrics.valid && valid.metrics.area == 9 && valid.metrics.width == 3 &&
                valid.metrics.height == 3 && valid.metrics.routeLength == 4 && valid.metrics.physicalCells > 0,
                "Validation did not retain the routed footprint and mapped cost");
        require(valid.nodeindex_pos == originalNodes && valid.routes == originalRoutes,
                "Validation changed fixed placement or routes");
        require(board.gridMap.size() == originalGrid.size(), "Validation changed the shared board");
        for (const auto& cell : originalGrid) {
            require(board.gridMap.at(cell.first).getPhase() == cell.second.getPhase() &&
                    board.gridMap.at(cell.first).get_current_weight() == cell.second.get_current_weight(),
                    "Validation rewrote shared phases/occupancy");
        }

        // Both PIs have fixed phase 1, and every adjacent route step advances
        // by one. The reconvergent arrivals nevertheless differ by one cycle.
        Individual delayed(parse, board, router, {{a, {1, 3}}, {b, {1, 7}}, {y, {7, 7}}});
        delayed.routes = {{{a, y}, axisPath({1, 3}, {7, 7})}, {{b, y}, axisPath({1, 7}, {7, 7})}};
        delayed.is_placed = delayed.is_routed = true;
        delayed.fitness = 1000;
        for (const auto& route : delayed.routes) {
            require(board.getCoorPos_Phase(route.second.front().first, route.second.front().second) == 1,
                    "Counterexample PI must start in the first clock phase");
            for (std::size_t i = 1; i < route.second.size(); ++i) {
                const auto before = route.second[i - 1], after = route.second[i];
                require((board.getCoorPos_Phase(after.first, after.second) -
                         board.getCoorPos_Phase(before.first, before.second) + 4) % 4 == 1,
                        "Counterexample must pass local forward-phase checks");
            }
        }
        require(!delayed.validateLayout() && !delayed.is_synced &&
                delayed.validation_error.find("clock") != std::string::npos,
                "Locally forward routes with a whole-cycle fanin conflict were accepted");
        auto sharedPort = valid;
        sharedPort.routes[{b, y}] = {{3, 1}, {2, 1}, {2, 2}, {2, 3}, {3, 3}};
        require(!sharedPort.validateLayout() && sharedPort.validation_error.find("port") != std::string::npos,
                "Two sources sharing the same gate input port were accepted");
        auto missing = valid;
        missing.routes.erase({a, y});
        require(!missing.validateLayout() && !missing.metrics.valid,
                "A forged routed flag hid a missing edge or retained valid metrics");

        GeneticAlgorithm limited(parse, board, router, 3, 4, .9, .5);
        limited.setInitialPlacement(originalNodes);
        std::size_t evaluations = 0;
        limited.setEvaluationCallback([&](Individual& candidate) {
            ++evaluations;
            require(candidate.nodeindex_pos == originalNodes && candidate.routes == originalRoutes &&
                    candidate.is_synced && candidate.metrics.valid && candidate.metrics.area == 9,
                    "First evaluation did not reroute and validate the warm start");
        });
        limited.setStopCallback([&] { return evaluations == 1; });
        require(limited.gaRun() && evaluations == 1 && limited.getRoutes() == originalRoutes &&
                limited.best_individuals.back().metrics.area == 9,
                "Stopping inside the first generation lost a validated incumbent");
        require(!limited.gaRun() && evaluations == 1 && limited.best_individuals.empty(),
                "A fresh already-stopped run reused an earlier incumbent");

        GeneticAlgorithm seeded(parse, board, router, 1, 1, 0, 0);
        seeded.setInitialPlacement(originalNodes, originalRoutes);
        require(seeded.gaRun() && seeded.getRoutes() == originalRoutes &&
                seeded.best_individuals.back().metrics.valid,
                "A legal pre-routed seed did not survive validation");
        auto illegalRoutes = originalRoutes;
        illegalRoutes.at({a, y})[1] = {0, 3};
        seeded.setInitialPlacement(originalNodes, illegalRoutes);
        require(!seeded.gaRun() && !seeded.populations.front().is_routed &&
                seeded.populations.front().validation_error.find("direction") != std::string::npos,
                "Pre-routed seed escaped the fixed-clock direction check");
        seeded.setInitialPlacement(originalNodes);
        require(seeded.gaRun() && seeded.getRoutes() == originalRoutes,
                "Placement-only warm start retained stale routes");

        auto resetCandidate = valid;
        resetCandidate.infoReset();
        require(!resetCandidate.metrics.valid && !resetCandidate.metrics.area && !resetCandidate.is_synced,
                "Clearing a placement left stale validation metrics");
        resetCandidate = valid;
        require(resetCandidate.metrics.valid && resetCandidate.metrics.area == 9,
                "Copy assignment lost validation metrics");

        // Bad seeds must not contaminate the population or trigger an invalid
        // node lookup. The fallback uses the normal phase-aware initializer.
        const std::vector<std::map<unsigned, position>> badSeeds{
            {{a, {1, 3}}, {b, {3, 1}}},
            {{a, {1, 3}}, {b, {3, 1}}, {999999u, {3, 3}}},
            {{a, {1, 3}}, {b, {1, 3}}, {y, {3, 3}}},
            {{a, {1, 3}}, {b, {3, 1}}, {y, {10, 3}}},
            {{a, {1, 2}}, {b, {3, 1}}, {y, {3, 3}}},
            {{a, {1, 3}}, {b, {1, 7}}, {y, {7, 7}}}
        };
        for (const auto& badSeed : badSeeds) {
            GeneticAlgorithm fallback(parse, board, router, 1, 1, 0, 0);
            fallback.setInitialPlacement(badSeed);
            bool called = false;
            fallback.setEvaluationCallback([&](Individual& candidate) {
                called = true;
                require(candidate.nodeindex_pos != badSeed && candidate.validPlacement(true),
                        "Invalid warm start escaped placement checks");
            });
            fallback.gaRun();
            require(called, "Invalid warm start prevented fallback initialization");
        }

        GeneticAlgorithm ga(parse, board, router, 2, 2, .9, .5);
        ga.populations = {delayed, valid};
        ga.reserve_the_best();
        require(ga.best_individuals.size() == 1 && ga.getRoutes() == originalRoutes,
                "Invalid high-fitness individual hid the valid lower-fitness candidate");
        ga.populations = {delayed};
        ga.reserve_the_best();
        require(ga.best_individuals.size() == 1, "An invalid generation replaced the legal incumbent");
        auto nonfinite = valid;
        nonfinite.fitness = std::numeric_limits<long double>::infinity();
        ga.populations = {nonfinite, delayed};
        ga.reserve_the_best();
        ga.select_next_generation();
        require(ga.getNodePos() == originalNodes && ga.getRoutes() == originalRoutes,
                "Selection modified the saved incumbent");
        require(ga.populations.size() == 2 && ga.populations.back().routes == originalRoutes,
                "Selection did not retain an independent elite copy");
        ga.populations.back().nodeindex_pos[a] = {8, 8};
        ga.populations.back().routes.clear();
        require(ga.getNodePos() == originalNodes && ga.getRoutes() == originalRoutes,
                "Mutating the elite copy changed the incumbent snapshot");

        GeneticAlgorithm protectedElite(parse, board, router, 2, 4, 1, 1);
        protectedElite.populations = {delayed, valid, delayed, delayed};
        protectedElite.reserve_the_best();
        protectedElite.evolve_next_generation();
        require(protectedElite.populations.back().nodeindex_pos == originalNodes &&
                protectedElite.populations.back().routes == originalRoutes &&
                protectedElite.populations.back().is_synced,
                "Crossover/mutation destroyed the selected legal elite at 100% operator rates");

        // Neither starting placement is fully routed. Keep the real one-edge
        // progress while evolving; preservation must not depend on having an
        // already valid layout in best_individuals.
        Individual partial(parse, board, router, {{a, {0, 4}}, {b, {4, 0}}, {y, {2, 4}}});
        Individual weak(parse, board, router, {{a, {0, 4}}, {b, {4, 0}}, {y, {1, 1}}});
        partial.infoReset(); partial.computeFitness();
        weak.infoReset(); weak.computeFitness();
        require(!partial.is_routed && !weak.is_routed && partial.fitness > weak.fitness,
                "Partial-routing regression fixture did not distinguish useful progress");
        GeneticAlgorithm partialRun(parse, board, router, 1, 1, 0, 0);
        partialRun.setInitialPlacement(partial.nodeindex_pos);
        bool sawPartial = false;
        partialRun.setEvaluationCallback([&](Individual& candidate) {
            sawPartial = candidate.is_placed && !candidate.is_routed && !candidate.is_synced &&
                         !candidate.metrics.valid && candidate.routes == partial.routes;
        });
        require(!partialRun.gaRun() && sawPartial,
                "Evaluation callback suppressed a partial route or accepted it as legal");
        GeneticAlgorithm progress(parse, board, router, 4, 4, 1, 1);
        progress.populations = {partial, weak, weak, weak};
        progress.evolve_next_generation();
        require(progress.best_individuals.empty() &&
                progress.populations.back().nodeindex_pos == partial.nodeindex_pos &&
                progress.populations.back().routes == partial.routes,
                "Evolution lost the best partial routing before finding a legal layout");
        long double previousMaximum = partial.fitness;
        for (int generation = 0; generation < 4; ++generation) {
            long double maximum = 0;
            for (auto& individual : progress.populations) {
                individual.infoReset(); individual.computeFitness();
                maximum = std::max(maximum, individual.fitness);
            }
            require(maximum >= previousMaximum,
                    "Evolution regressed below previously evaluated routing progress");
            previousMaximum = maximum;
            progress.reserve_the_best();
            progress.evolve_next_generation();
        }

        // With multiple repeated mutations, all fanins must still reach their
        // gate in the directed 2DDWave grid and both PIs must share one launch.
        auto directedMutation = valid;
        for (int iteration = 0; iteration < 20; ++iteration) {
            directedMutation.mutateNodes(5);
            for (const auto edge : parse.getEffectiveEdges()) {
                const auto from = directedMutation.nodeindex_pos.at(edge.first);
                const auto to = directedMutation.nodeindex_pos.at(edge.second);
                require(from != to && from.first <= to.first && from.second <= to.second,
                        "2DDWave mutation made a previously reachable fanin/fanout edge point backward");
            }
            const auto first = directedMutation.nodeindex_pos.at(a), second = directedMutation.nodeindex_pos.at(b);
            require(first.first + first.second == second.first + second.second &&
                    board.getCoorPos_Phase(first.first, first.second) == 1 &&
                    board.getCoorPos_Phase(second.first, second.second) == 1,
                    "Directed mutation changed primary-input launch epochs or phases");
        }

        Individual area(parse, board, router, {{a, {0, 0}}, {b, {0, 1}}, {y, {0, 2}}});
        area.is_placed = true;
        area.add_area_value_to();
        require(std::isfinite(area.fitness) && std::abs(area.fitness - 700.0L / 3) < 1e-9L,
                "Origin/one-column placement produced invalid inclusive bounding area");
        area.nodeindex_pos = {{a, {2, 2}}, {b, {2, 3}}, {y, {2, 4}}};
        area.fitness = 0;
        area.add_area_value_to();
        require(std::abs(area.fitness - 700.0L / 3) < 1e-9L, "Area fitness changed under translation");
        area.routes[{a, y}] = {{2, 2}, {5, 2}, {5, 4}, {2, 4}};
        area.fitness = 0;
        area.add_area_value_to();
        require(std::abs(area.fitness - 700.0L / 12) < 1e-9L, "Area fitness omitted the routed footprint");

        Individual incomplete(parse, board, router, {{a, {0, 0}}, {b, {0, 4}}, {y, {1, 0}}});
        incomplete.infoReset();
        incomplete.computeFitness();
        require(!incomplete.is_routed && !incomplete.is_synced && incomplete.fitness <= 15,
                "Area reward allowed a compact incomplete routing to dominate fitness");

        auto mutation = valid;
        ga.mutate(mutation); // A three-node genotype must still mutate one node.
        require(mutation.nodeindex_pos != originalNodes && mutation.routes.empty() && !mutation.is_routed,
                "Small-genotype mutation was skipped or retained stale routes");
        for (const auto& node : mutation.nodeindex_pos)
            require(node.second.first < 10 && node.second.second < 10, "Mutation escaped half-open grid bounds");
        GridChessboard fullBoard(CLOCK_SCHEME::TDD, {0, 0}, {3, 1});
        Astar fullRouter(fullBoard);
        Individual full(parse, fullBoard, fullRouter, {{a, {0, 0}}, {b, {1, 0}}, {y, {2, 0}}});
        const auto fullBefore = full.nodeindex_pos;
        full.mutateNodes(1);
        require(full.nodeindex_pos == fullBefore, "Full-board mutation must terminate without inventing a free site");
        GeneticAlgorithm one(parse, board, router, 1, 1, 1, 1);
        one.populations = {valid};
        one.reserve_the_best();
        one.select_next_generation();
        require(one.populations.size() == 1 && one.getRoutes() == originalRoutes,
                "One-member population selection lost its incumbent");
        std::cout << "Heuristic fixed-clock legality, incumbent, finite-area and bounded-mutation regressions passed.\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "Heuristic layout regression failed: " << error.what() << '\n';
        return 1;
    }
}
