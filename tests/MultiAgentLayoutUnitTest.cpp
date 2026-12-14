#include <layout/algorithms/multiAgentLayout.h>
#include <layout/algorithms/combinationalClock.h>
#include <parsing/circuitGraph.h>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <set>
#include <stdexcept>
#include <thread>
#include <tuple>
#include <unistd.h>

namespace {
using namespace fcngraph;

void require(bool condition, const char* message)
{
    if (!condition) throw std::runtime_error(message);
}

auto objective(const CombinationalLayoutMetrics& metrics)
{
    return std::make_tuple(metrics.area, metrics.physicalCells, metrics.routeLength);
}

CombinationalLayoutMetrics check(Parse& parse, const std::string& source,
                                 const GraphDrawCandidate& layout, int phases)
{
    GridChessboard board;
    Astar router(board, false, 240.0);
    CircuitGraph graph(parse, source, board, router);
    graph.nodeIndex_pos = layout.nodePositions;
    graph.routes = layout.routes;
    board.gridMap = layout.gridCells;
    return validateCombinationalLayout(parse, graph, phases, 4);
}
}

int main()
{
    char temporary[] = "/tmp/ifcn-multi-agent-contract-XXXXXX";
    if (!mkdtemp(temporary)) return 1;
    const auto directory = std::filesystem::path(temporary);
    struct Cleanup {
        std::filesystem::path path;
        ~Cleanup() { std::filesystem::remove_all(path); }
    } cleanup{directory};
    const auto source = directory / "and.v";
    const auto majority = directory / "majority.v";
    std::ofstream(source) << "module example(input a, input b, output y); assign y=a&b; endmodule\n";
    std::ofstream(majority) << "module example(input a, input b, input c, output y); "
                              "assign y=(a&b)|(a&c)|(b&c); endmodule\n";
    try {
        GridChessboard cancelledBoard, freshBoard;
        Astar cancellable(cancelledBoard, false, 240.0), fresh(freshBoard, false, 240.0);
        int cancellationChecks = 0;
        cancellable.setCancellationCallback([&] { return ++cancellationChecks >= 2; });
        require(cancellable.findPath({4, 4}, {104, 4}).empty() && cancellationChecks >= 2,
                "A long single-net search did not honor inner cancellation");
        cancellable.setCancellationCallback({});
        const auto afterCancellation = cancellable.findPath({4, 4}, {104, 4});
        require(!afterCancellation.empty() && afterCancellation == fresh.findPath({4, 4}, {104, 4}),
                "Cancelled net search corrupted subsequent routing ownership");
        CombinationalClockProblem clockProblem;
        clockProblem.tileCount = 3;
        clockProblem.routes = {{0, 1, 2}};
        clockProblem.primaryInputs = {0};
        std::vector<std::int64_t> epochs;
        std::string clockError;
        require(!solveCombinationalClockEpochs(clockProblem, epochs, &clockError, nullptr, 4, [] { return true; }) &&
                epochs.empty() && clockError.find("cancelled") != std::string::npos,
                "Cancelled clock search published a partial assignment");
        require(solveCombinationalClockEpochs(clockProblem, epochs), "Clock cancellation corrupted a later solve");
        IrregularLayoutOptions options;
        options.timeBudgetSeconds = 3.0;
        options.maxAttempts = 12;
        std::vector<GraphDrawCandidate> observed;
        std::vector<CombinationalLayoutMetrics> observedMetrics;
        options.onCandidate = [&](Parse& parse, const GraphDrawCandidate& layout,
                                  const CombinationalLayoutMetrics& metrics, const std::string& seed) {
            require(metrics.valid && !seed.empty(), "Invalid candidate reached the observer");
            const auto actual = check(parse, source.string(), layout, options.phaseCount);
            require(actual.valid && objective(actual) == objective(metrics),
                    "Observed candidate does not pass independent physical/clock DRC");
            observed.push_back(layout);
            observedMetrics.push_back(metrics);
        };
        const auto result = searchMultiAgentLayout(source.string(), options);
        require(result.success && result.parse && !result.attempts.empty(), "No legal AND layout");
        require(result.attempts.size() <= static_cast<std::size_t>(options.maxAttempts),
                "Attempt limit is not a global proposal bound");
        require(!observed.empty(), "Search did not publish its legal candidates");
        bool winnerObserved = false;
        for (std::size_t i = 0; i < observed.size(); ++i) {
            require(objective(result.metrics) <= objective(observedMetrics[i]),
                    "Winner violates the documented lexicographic objective");
            const auto& candidate = observed[i];
            if (candidate.nodePositions != result.layout.nodePositions || candidate.routes != result.layout.routes)
                continue;
            bool matching = candidate.gridCells.size() == result.layout.gridCells.size();
            for (const auto& cell : result.layout.gridCells) {
                const auto found = candidate.gridCells.find(cell.first);
                matching = matching && found != candidate.gridCells.end() &&
                    found->second.getPhase() == cell.second.getPhase() &&
                    found->second.get_current_weight() == cell.second.get_current_weight();
            }
            winnerObserved |= matching;
        }
        require(winnerObserved, "Final winner changed after observation or was never observed");
        const auto verified = check(*result.parse, source.string(), result.layout, options.phaseCount);
        require(verified.valid && objective(verified) == objective(result.metrics),
                "Later proposals corrupted the retained incumbent");
        std::set<std::string> actors, proposals;
        int accepted = 0, feedbackMessages = 0;
        for (const auto& event : result.agentEvents) {
            actors.insert(event.actor);
            require(event.attempt > 0 && event.attempt <= options.maxAttempts &&
                    !event.proposal.empty() && !event.feedback.empty(), "Malformed agent event");
            if (!event.parent.empty()) {
                require(proposals.count(event.parent), "Feedback refers to an unknown shared proposal");
                ++feedbackMessages;
            }
            proposals.insert(event.proposal);
            if (event.accepted) {
                require(event.actor == "validation" && event.valid && event.metrics.valid,
                        "An unvalidated proposal became incumbent");
                ++accepted;
            }
        }
        require(actors == std::set<std::string>{"placement", "routing", "clock", "validation"},
                "Missing an operational agent");
        require(accepted > 0 && feedbackMessages > 0,
                "Agents did not exchange and act on shared candidate feedback");
        require(proposals.size() == result.attempts.size(), "Event proposal accounting disagrees with attempts");
        require(result.graphStats.topology == "optimized_compact" && result.graphStats.nodeCount >= 3 &&
                result.graphStats.edgeCount >= 2 && result.graphStats.maxLayerWidth >= 2 &&
                result.graphStats.topologicalDepth >= 2, "Circuit-scale reference stats are missing");
        for (const auto& event : result.agentEvents) {
            if (event.actor != "validation") continue;
            const auto& diagnostic = event.diagnostics;
            require(diagnostic.proposal == event.proposal && diagnostic.nodeCount > 0 && diagnostic.edgeCount > 0 &&
                    diagnostic.routedEdges <= diagnostic.edgeCount &&
                    diagnostic.missingEdges == diagnostic.edgeCount - diagnostic.routedEdges,
                    "Retained routing diagnostics miscount missing versus observed edges");
            if (event.valid) require(diagnostic.missingEdges == 0 && diagnostic.width > 0 && diagnostic.height > 0,
                                     "A legal proposal reports incomplete geometry");
        }
        {
            GridChessboard board;
            Astar bounded(board, false, 0.0);
            CircuitGraph blocked(*result.parse, source.string(), board, bounded);
            blocked.nodeIndex_pos = result.layout.nodePositions;
            const auto edges = result.parse->getEffectiveEdges();
            const std::set<std::pair<int, int>> expected(edges.begin(), edges.end());
            std::size_t actualConflicts = 0;
            blocked.setRoutingConflictCallback([&](int from, int to, const std::string& reason) {
                require(expected.count({from, to}) && (reason == "no_path" || reason == "intermediate_gate"),
                        "Routing pressure reported an edge that was not actually attempted");
                ++actualConflicts;
            });
            require(!blocked.routeGraphPlacement(4) && actualConflicts > 0,
                    "A deliberately bounded failed route did not publish typed edge pressure");
        }

        {
            // The reconvergent XOR used by the gate-port expansion regression
            // needs real capacity cuts from a unit-spaced placement. Stop at
            // the first committed legal cut, without a wall-clock race.
            const auto repairSource = directory / "clock_repair.v";
            std::ofstream(repairSource) <<
                "module repair(input a,b,output y); wire w0,w1,w2; "
                "assign w0=a|b; assign w1=a&b; assign w2=~w1; "
                "assign y=w0&w2; endmodule\n";
            Parse repairParse;
            repairParse.parseVerilog(repairSource.string());
            repairParse.optimizeAIOG_DRC(2, 2, 2, 2, 2, 2);
            repairParse.optimizeBufferNode();
            repairParse.caculateSameLayerNodeRoutePair();
            std::vector<std::vector<int>> layers;
            for (const auto& layer : repairParse.getlayerNodeDivVec())
                layers.emplace_back(layer.begin(), layer.end());
            GridChessboard board;
            Astar router(board, false, 240.0);
            router.setAllowInterSourceWireOverlap(false);
            router.setOccupiedWirePenalty(0.0);
            CircuitGraph graph(repairParse, repairSource.string(), board, router);
            graph.sortNodesByFixedLayerOrder(layers, 1, 1, 4, 4);
            const auto seedPositions = graph.nodeIndex_pos;
            bool cancelAfterCommit = false;
            GraphDrawCandidate committed;
            graph.setCancellationCallback([&] { return cancelAfterCommit; });
            graph.setStageCallback([&](const std::string& stage) {
                if (stage.find("layout_insert_") != 0 ||
                    !validateCombinationalLayout(repairParse, graph, 4, 4).valid)
                    return;
                committed.nodePositions = graph.nodeIndex_pos;
                committed.routes = graph.routes;
                committed.gridCells = board.gridMap;
                cancelAfterCommit = true;
            });
            require(graph.routeWithCapacityExpansion(4, 12, 8, 240.0, 4) && cancelAfterCommit,
                    "Cancellation discarded a legal capacity-cut trial before it was published");
            require(graph.getAdaptiveExpansionStats().acceptedRounds > 0 &&
                    graph.nodeIndex_pos != seedPositions &&
                    graph.nodeIndex_pos == committed.nodePositions && graph.routes == committed.routes &&
                    board.gridMap.size() == committed.gridCells.size(),
                    "Capacity expansion did not retain the complete committed geometry");
            for (const auto& cell : committed.gridCells) {
                const auto found = board.gridMap.find(cell.first);
                require(found != board.gridMap.end() &&
                        found->second.getPhase() == cell.second.getPhase() &&
                        found->second.get_current_weight() == cell.second.get_current_weight(),
                        "Capacity-cut cancellation changed the validated grid snapshot");
            }
            require(validateCombinationalLayout(repairParse, graph, 4, 4).valid,
                    "Committed capacity-cut snapshot failed independent clock and physical DRC");

            // An exception inside a silent trial must restore both geometry
            // and observers before propagating to the caller.
            graph.nodeIndex_pos = seedPositions;
            int placementEvents = 0;
            graph.setStageCallback([&](const std::string& stage) {
                if (stage == "compact_placement") ++placementEvents;
            });
            graph.setCancellationCallback([&]() -> bool {
                if (graph.nodeIndex_pos != seedPositions)
                    throw std::runtime_error("capacity trial cancellation failed");
                return false;
            });
            bool trialException = false;
            try { graph.routeWithCapacityExpansion(4, 12, 8, 240.0, 4); }
            catch (const std::runtime_error& error) {
                trialException = std::string(error.what()) == "capacity trial cancellation failed";
            }
            require(trialException && graph.nodeIndex_pos == seedPositions,
                    "Throwing capacity trial did not roll back its placement");
            graph.setCancellationCallback([] { return true; });
            require(!graph.routeWithCapacityExpansion(4, 0, 0, 240.0, 4) && placementEvents == 2,
                    "Throwing capacity trial left the caller's stage observer disconnected");
        }

        options.onCandidate = {};
        options.timeBudgetSeconds = 2.0;
        options.maxAttempts = 6;
        const auto majorityResult = searchMultiAgentLayout(majority.string(), options);
        require(majorityResult.success && majorityResult.parse &&
                check(*majorityResult.parse, majority.string(), majorityResult.layout, 4).valid,
                "Majority logic failed native physical and clock DRC");
        options.phaseCount = 3;
        const auto threePhase = searchMultiAgentLayout(source.string(), options);
        require(threePhase.success && check(*threePhase.parse, source.string(), threePhase.layout, 3).valid,
                "Three-phase search did not honor the selected clock scheme");

        options.phaseCount = 4;
        options.maxAttempts = 1;
        options.timeBudgetSeconds = 1.0;
        int callbacks = 0;
        options.onCandidate = [&](Parse&, const GraphDrawCandidate&, const CombinationalLayoutMetrics&, const std::string&) {
            ++callbacks;
            std::this_thread::sleep_for(std::chrono::milliseconds(1050));
        };
        const auto deadline = searchMultiAgentLayout(source.string(), options);
        require(deadline.success && deadline.budgetExpired && callbacks == 1 && deadline.attempts.size() == 1,
                "Observer deadline discarded an incumbent or allowed more proposals");
        require(check(*deadline.parse, source.string(), deadline.layout, 4).valid,
                "Deadline incumbent is invalid");

        options.onCandidate = [](Parse&, const GraphDrawCandidate&, const CombinationalLayoutMetrics&, const std::string&) {
            throw std::runtime_error("multi-agent observer write failed");
        };
        bool propagated = false;
        try { searchMultiAgentLayout(source.string(), options); }
        catch (const std::runtime_error& error) { propagated = std::string(error.what()) == "multi-agent observer write failed"; }
        require(propagated, "Observer I/O failure was swallowed as a routing failure");

        options.onCandidate = {};
        options.timeBudgetSeconds = 3.0;
        options.maxAttempts = 3;
        std::vector<MultiAgentDecisionContext> decisions;
        const auto controlled = searchMultiAgentLayout(source.string(), options, {},
            [&](const MultiAgentDecisionContext& context) {
                decisions.push_back(context);
                require(context.attempt == static_cast<int>(decisions.size()) && context.remainingSeconds > 0 &&
                        !context.availableActions.empty() && !context.suggestedAction.empty(),
                        "External policy received an incomplete search context");
                if (context.attempt == 1) return std::string("ordered");
                if (context.attempt == 2) return std::string("graphviz");
                return std::string("reroute");
            });
        require(controlled.success && controlled.attempts.size() == 3 && decisions.size() == 3,
                "External policy could not execute bounded proposals");
        require(controlled.attempts[0].seed.find("ordered_") != std::string::npos &&
                controlled.attempts[1].seed.find("graphviz_") != std::string::npos &&
                controlled.attempts[2].seed.find("reroute") != std::string::npos,
                "Policy selections did not change executed solver actions");
        require(decisions.back().hasIncumbent && decisions.back().beamSize > 0 &&
                decisions.back().bestMetrics.valid && !decisions.back().lastFeedback.empty() &&
                decisions.back().nodeCount == controlled.graphStats.nodeCount &&
                !decisions.back().lastProposal.proposal.empty() && decisions.back().lastProposal.edgeCount > 0,
                "External policy did not receive actual shared search feedback");

        MultiAgentSearchOptions noFeedback;
        noFeedback.feedbackEnabled = false;
        options.maxAttempts = 6;
        const auto independent = searchMultiAgentLayout(source.string(), options, {}, {}, noFeedback);
        require(independent.success && !independent.feedbackEnabled && !independent.largeGraphProfile &&
                independent.attempts.size() == 6, "No-feedback ablation did not run its fresh-placement portfolio");
        for (const auto& event : independent.agentEvents)
            require(event.parent.empty() && event.proposal.find("capacity_repair") == std::string::npos &&
                    (event.proposal.find("_compact") == std::string::npos ||
                     event.proposal.find("graphviz_compact_") != std::string::npos) &&
                    event.proposal.find("_reroute") == std::string::npos,
                    "No-feedback ablation reused shared candidates or failed geometries");
        const double freshSlice = independent.agentEvents.front().diagnostics.timeSliceSeconds;
        require(freshSlice > 0, "Fresh proposal has no reported time allocation");
        for (const auto& event : independent.agentEvents)
            require(std::abs(event.diagnostics.timeSliceSeconds - freshSlice) < 1e-9,
                    "Fresh proposal time allocation decayed despite ample remaining budget");
        const auto incompatible = searchMultiAgentLayout(source.string(), options, {},
            [](const MultiAgentDecisionContext&) { return std::string("explore"); }, noFeedback);
        require(!incompatible.success && incompatible.attempts.empty() && !incompatible.error.empty(),
                "External feedback was allowed to contaminate the no-feedback ablation");

        options.maxCandidateNodes = 2;
        int oversizedPolicyCalls = 0;
        const auto oversized = searchMultiAgentLayout(source.string(), options, {},
            [&](const MultiAgentDecisionContext&) { ++oversizedPolicyCalls; return std::string("explore"); });
        require(!oversized.success && oversized.attempts.empty() && oversized.agentEvents.empty() &&
                !oversizedPolicyCalls && oversized.error.find("maximum candidate node count") != std::string::npos,
                "Oversized topologies reached the solver or external policy");
        const auto oversizedBaseline = searchIrregularLayout(source.string(), options);
        require(!oversizedBaseline.success && oversizedBaseline.attempts.empty(),
                "Baseline attempted an oversized topology");
        options.maxCandidateNodes = 0;

        const auto compactOnly = directory / "compact_only.v";
        std::ofstream(compactOnly) << "module small(input a,b,output y); wire w0,w1,w2; "
                                    "assign w0=a&b; assign w1=w0&b; assign w2=w1&b; "
                                    "assign y=w2; endmodule\n";
        // This source has 7 compact nodes and 8 buffered nodes. A 7-node cap
        // must keep the Graphviz family usable on the permitted topology.
        options.maxCandidateNodes = 7;
        options.maxAttempts = 1;
        int compactGraphvizCalls = 0;
        const auto compactGraphviz = searchMultiAgentLayout(compactOnly.string(), options, {},
            [&](const MultiAgentDecisionContext& context) {
                ++compactGraphvizCalls;
                require(std::find(context.availableActions.begin(), context.availableActions.end(), "graphviz") !=
                        context.availableActions.end(), "Compact-only cap removed the Graphviz family");
                return std::string("graphviz");
            });
        require(compactGraphvizCalls == 1 && compactGraphviz.attempts.size() == 1 &&
                compactGraphviz.attempts.front().seed.find("graphviz_compact_") != std::string::npos,
                "Graphviz policy did not execute a compact topology proposal");
        for (const auto& event : compactGraphviz.agentEvents)
            require(event.diagnostics.nodeCount == 7,
                    "Compact Graphviz executed the forbidden buffered topology");
        require(compactGraphviz.agentEvents.front().feedback.find("topology=optimized_compact") != std::string::npos,
                "Compact Graphviz did not report its actual topology");
        options.maxCandidateNodes = 0;
        options.maxAttempts = 6;

        const auto chain = directory / "large_chain.v";
        {
            std::ofstream out(chain);
            out << "module large(input a, input b, output y);\n";
            for (int i = 0; i < 60; ++i) out << "wire w" << i << ";\n";
            out << "assign w0=a&b;\n";
            for (int i = 1; i < 60; ++i) out << "assign w" << i << "=w" << i - 1 << "&b;\n";
            out << "assign y=w59;\nendmodule\n";
        }
        options.timeBudgetSeconds = std::numeric_limits<double>::min();
        const auto large = searchMultiAgentLayout(chain.string(), options);
        require(large.largeGraphProfile && large.graphStats.nodeCount >= 50 && large.graphStats.edgeCount >= 50 &&
                large.budgetExpired && large.attempts.empty(),
                "Large-graph profile/diagnostics are missing when a deadline prevents routing");
        options.timeBudgetSeconds = 3.0;

        const auto bufferedPressure = directory / "buffered_pressure.v";
        {
            std::ofstream out(bufferedPressure);
            out << "module pressure(input a, input b, output y);\n";
            for (int i = 0; i < 10; ++i) out << "wire w" << i << ";\n";
            out << "assign w0=a&b;\n";
            for (int i = 1; i < 10; ++i) out << "assign w" << i << "=w" << i - 1 << "&b;\n";
            out << "assign y=w9;\nendmodule\n";
        }
        options.timeBudgetSeconds = std::numeric_limits<double>::min();
        options.maxCandidateNodes = 21;
        const auto pressure = searchMultiAgentLayout(bufferedPressure.string(), options);
        require(pressure.largeGraphProfile && pressure.graphStats.nodeCount == 21 && pressure.attempts.empty(),
                "Buffered routing pressure did not enable the sparse portfolio for a compact graph");
        options.maxCandidateNodes = 0;
        options.timeBudgetSeconds = 3.0;

        options.maxAttempts = 1;
        const auto fallback = searchMultiAgentLayout(source.string(), options, {},
            [](const MultiAgentDecisionContext&) { return std::string("repair"); });
        require(fallback.success && fallback.attempts.front().seed.find("graphviz_") != std::string::npos &&
                fallback.agentEvents.front().feedback.find("fell back to explore") != std::string::npos,
                "Unavailable external action was not safely reported and replaced");
        bool policyPropagated = false;
        try {
            searchMultiAgentLayout(source.string(), options, {},
                [](const MultiAgentDecisionContext&) -> std::string { throw std::runtime_error("policy transport failed"); });
        } catch (const std::runtime_error& error) { policyPropagated = std::string(error.what()) == "policy transport failed"; }
        require(policyPropagated, "External controller failure was swallowed");
        options.maxAttempts = 2;
        options.timeBudgetSeconds = 1.0;
        const auto policyDeadline = searchMultiAgentLayout(source.string(), options, {},
            [](const MultiAgentDecisionContext& context) {
                if (context.attempt == 2) std::this_thread::sleep_for(std::chrono::milliseconds(1050));
                return std::string();
            });
        require(policyDeadline.success && policyDeadline.budgetExpired && policyDeadline.attempts.size() == 1,
                "Controller latency escaped the total budget or discarded the incumbent");

        for (double budget : {0.0, -1.0, std::numeric_limits<double>::infinity(),
                              std::numeric_limits<double>::quiet_NaN()}) {
            options.timeBudgetSeconds = budget;
            const auto invalid = searchMultiAgentLayout(source.string(), options);
            require(!invalid.success && invalid.attempts.empty() && invalid.agentEvents.empty() && !invalid.error.empty(),
                    "Invalid budget caused search work");
        }
        options.timeBudgetSeconds = 1.0;
        options.phaseCount = 2;
        require(!searchMultiAgentLayout(source.string(), options).success, "Two-phase clock accepted");
        options.phaseCount = 4;
        options.maxAttempts = 0;
        require(!searchMultiAgentLayout(source.string(), options).success, "Zero proposal limit accepted");
        options.maxAttempts = 1;
        const auto missing = searchMultiAgentLayout((directory / "missing.v").string(), options);
        require(!missing.success && !missing.error.empty(), "Missing source reported as successful");
        std::cout << "Multi-agent shared feedback, independent DRC, objective, observer and budget contracts passed\n";
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
    return 0;
}
