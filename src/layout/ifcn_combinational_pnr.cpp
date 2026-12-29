// Headless access to the production C++ combinational layout algorithms.
// Emits a candidate snapshot; the Python adapter independently validates and
// exports it before making it available to downstream device mapping.
#include <layout/algorithms/astar.h>
#include <mapping/mapping.h>
#include <layout/algorithms/combinationalValidation.h>
#include <layout/algorithms/irregularLayout.h>
#include <layout/algorithms/multiAgentLayout.h>
#include <parsing/circuitGraph.h>
#include <parsing/parse.h>
#include <layout/grid/grid.h>
#include <boost/json/src.hpp>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cerrno>
#include <cstring>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <fcntl.h>
#include <iomanip>
#include <iostream>
#include <limits>
#include <map>
#include <memory>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>
#ifdef _WIN32
#include <windows.h>
#include <io.h>
#include <sys/stat.h>
#else
#include <poll.h>
#include <unistd.h>
#endif

namespace {
using namespace fcngraph;
struct AgentControlEvent {
    int attempt = 0;
    std::string action;
    std::string status;
    double seconds = 0.0;
};

std::string quote(const std::string& value) {
    std::ostringstream out; out << '"';
    for (unsigned char c : value) {
        if (c == '"' || c == '\\') out << '\\' << c;
        else if (c == '\n') out << "\\n";
        else if (c == '\r') out << "\\r";
        else if (c == '\t') out << "\\t";
        else if (c < 32) throw std::runtime_error("Unsupported control character in circuit name");
        else out << c;
    }
    out << '"'; return out.str();
}

void graphStatistics(std::ostream& out, const MultiAgentGraphStats& stats) {
    out << "{\"topology\":" << quote(stats.topology)
        << ",\"nodes\":" << stats.nodeCount << ",\"edges\":" << stats.edgeCount
        << ",\"max_layer_width\":" << stats.maxLayerWidth
        << ",\"topological_depth\":" << stats.topologicalDepth << '}';
}

void proposalDiagnostics(std::ostream& out, const MultiAgentProposalDiagnostics& value) {
    out << "{\"proposal\":" << quote(value.proposal) << ",\"reason\":" << quote(value.reason)
        << ",\"nodes\":" << value.nodeCount << ",\"edges\":" << value.edgeCount
        << ",\"routed_edges\":" << value.routedEdges << ",\"missing_edges\":" << value.missingEdges
        << ",\"route_count_scope\":\"last_retained_ordering\""
        << ",\"missing_edges_scope\":\"unrouted_including_unattempted\""
        << ",\"width\":" << value.width << ",\"height\":" << value.height
        << ",\"routing_conflicts\":" << value.routingConflicts
        << ",\"clock_rejections\":" << value.clockRejections
        << ",\"inserted_rows\":" << value.insertedRows
        << ",\"inserted_columns\":" << value.insertedColumns
        << ",\"time_slice_seconds\":" << value.timeSliceSeconds
        << ",\"observed_conflicts\":[";
    for (std::size_t i = 0; i < value.conflicts.size(); ++i) {
        if (i) out << ',';
        const auto& conflict = value.conflicts[i];
        out << "{\"source\":" << conflict.source << ",\"target\":" << conflict.target
            << ",\"source_x\":" << conflict.sourceX << ",\"source_y\":" << conflict.sourceY
            << ",\"target_x\":" << conflict.targetX << ",\"target_y\":" << conflict.targetY
            << ",\"observations\":" << conflict.observations << '}';
    }
    out << "]}";
}

class AgentControl {
public:
    std::vector<AgentControlEvent> events;

    std::string decide(const MultiAgentDecisionContext& context) {
        if (disabled) return {};
        const auto started = std::chrono::steady_clock::now();
        const auto finish = [&](const std::string& status, const std::string& action = std::string()) {
            events.push_back({context.attempt, action.empty() ? context.suggestedAction : action,
                              status, std::chrono::duration<double>(
                                  std::chrono::steady_clock::now() - started).count()});
            return action;
        };
        std::ostringstream request;
        request << "IFCN_AGENT_REQUEST {\"schema\":\"ifcn.agent_control.v1\",\"attempt\":" << context.attempt
                << ",\"attempt_limit\":" << context.attemptLimit
                << ",\"remaining_seconds\":" << context.remainingSeconds
                << ",\"has_incumbent\":" << (context.hasIncumbent ? "true" : "false")
                << ",\"best_metrics\":{\"area_tiles\":" << context.bestMetrics.area
                << ",\"physical_cells\":" << context.bestMetrics.physicalCells
                << ",\"route_length\":" << context.bestMetrics.routeLength
                << ",\"width\":" << context.bestMetrics.width << ",\"height\":" << context.bestMetrics.height << '}'
                << ",\"beam_size\":" << context.beamSize << ",\"pending_repairs\":" << context.pendingRepairs
                << ",\"suggested_action\":" << quote(context.suggestedAction)
                << ",\"last_feedback\":" << quote(context.lastFeedback.substr(0, 4096))
                << ",\"graph_stats\":";
        MultiAgentGraphStats stats;
        stats.nodeCount = context.nodeCount;
        stats.edgeCount = context.edgeCount;
        stats.maxLayerWidth = context.maxLayerWidth;
        stats.topologicalDepth = context.topologicalDepth;
        graphStatistics(request, stats);
        request << ",\"last_proposal\":";
        proposalDiagnostics(request, context.lastProposal);
        request << ",\"available_actions\":[";
        for (std::size_t i = 0; i < context.availableActions.size(); ++i) {
            if (i) request << ',';
            request << quote(context.availableActions[i]);
        }
        request << "]}\n";
        const std::string message = request.str();
        if (message.size() > 1024 * 1024) {
            disabled = true;
            return finish("request_too_large_fallback");
        }
        std::cout << message << std::flush;
        if (!std::cout) {
            disabled = true;
            return finish("output_error_fallback");
        }
        // The caller's model latency counts toward the same search deadline.
        // Read only available bytes so a partial reply cannot block the search.
        const double waitSeconds = std::max(0.0, std::min(30.0, context.remainingSeconds));
        const auto deadline = started + std::chrono::duration<double>(waitSeconds);
        std::string response;
        while (true) {
            const double remaining = std::chrono::duration<double>(deadline - std::chrono::steady_clock::now()).count();
            if (remaining <= 0) {
                disabled = true;
                return finish("timeout_fallback");
            }
            char next;
#ifdef _WIN32
            // Windows anonymous pipes cannot be passed to poll(). The only
            // reader is this controller, so a byte seen by PeekNamedPipe
            // remains available until ReadFile consumes it.
            const HANDLE input = GetStdHandle(STD_INPUT_HANDLE);
            const DWORD kind = GetFileType(input);
            if (kind == FILE_TYPE_PIPE) {
                DWORD available = 0;
                if (!PeekNamedPipe(input, nullptr, 0, nullptr, &available, nullptr)) {
                    disabled = true;
                    return finish(GetLastError() == ERROR_BROKEN_PIPE ? "eof_fallback" : "input_error_fallback");
                }
                if (!available) {
                    Sleep(static_cast<DWORD>(std::min(10.0, std::ceil(remaining * 1000.0))));
                    continue;
                }
            } else if (kind != FILE_TYPE_DISK) {
                disabled = true;
                return finish("input_error_fallback");
            }
            DWORD count = 0;
            if (!ReadFile(input, &next, 1, &count, nullptr)) {
                disabled = true;
                return finish(GetLastError() == ERROR_BROKEN_PIPE ? "eof_fallback" : "input_error_fallback");
            }
#else
            pollfd input{STDIN_FILENO, POLLIN, 0};
            const int ready = ::poll(&input, 1, static_cast<int>(std::ceil(remaining * 1000.0)));
            if (ready < 0 && errno == EINTR) continue;
            if (ready == 0) {
                disabled = true;
                return finish("timeout_fallback");
            }
            if (ready < 0 || (input.revents & (POLLERR | POLLNVAL))) {
                disabled = true;
                return finish("input_error_fallback");
            }
            const auto count = ::read(STDIN_FILENO, &next, 1);
            if (count < 0 && errno == EINTR) continue;
#endif
            if (count <= 0) {
                disabled = true;
                return finish(count == 0 ? "eof_fallback" : "input_error_fallback");
            }
            if (next == '\n') break;
            if (response.size() >= 256) {
                // Disable control rather than treating the unconsumed suffix
                // as another action on a later candidate.
                disabled = true;
                return finish("response_too_large_fallback");
            }
            response.push_back(next);
        }
        if (!response.empty() && response.back() == '\r') response.pop_back();
        const std::string prefix = "IFCN_AGENT_RESPONSE ";
        if (response.rfind(prefix, 0) == 0) response.erase(0, prefix.size());
        if (response == "all") return finish("default_requested", context.suggestedAction);
        if (std::find(context.availableActions.begin(), context.availableActions.end(), response)
            == context.availableActions.end()) return finish("invalid_action_fallback");
        return finish("selected", response);
    }

private:
    bool disabled = false;
};

void diagnostics(std::ostream& out, const IrregularLayoutResult& result,
                 const MultiAgentLayoutResult* multiAgent = nullptr,
                 const AgentControl* control = nullptr) {
    out << ",\"selected_seed\":" << quote(result.selectedSeed)
        << ",\"search_budget_expired\":" << (result.budgetExpired ? "true" : "false")
        << ",\"objective\":\"occupied_tile_area_then_physical_cells_then_route_length\""
        << ",\"metrics\":{\"width\":" << result.metrics.width
        << ",\"height\":" << result.metrics.height << ",\"area_tiles\":" << result.metrics.area
        << ",\"physical_cells\":" << result.metrics.physicalCells << "},\"attempts\":[";
    bool first = true;
    for (const auto& attempt : result.attempts) {
        if (!first) out << ',';
        first = false;
        out << "{\"seed\":" << quote(attempt.seed) << ",\"valid\":" << (attempt.valid ? "true" : "false")
            << ",\"budget_expired\":" << (attempt.budgetExpired ? "true" : "false")
            << ",\"seconds\":" << attempt.elapsedSeconds << ",\"area_tiles\":" << attempt.metrics.area
            << ",\"physical_cells\":" << attempt.metrics.physicalCells << ",\"error\":" << quote(attempt.error) << '}';
    }
    out << ']';
    if (multiAgent) {
        out << ",\"multi_agent\":{\"coordination\":"
            << quote(multiAgent->feedbackEnabled ? "shared_candidate_feedback" : "independent_portfolio")
            << ",\"feedback_enabled\":" << (multiAgent->feedbackEnabled ? "true" : "false")
            << ",\"large_graph_profile\":" << (multiAgent->largeGraphProfile ? "true" : "false")
            << ",\"graph_stats\":";
        graphStatistics(out, multiAgent->graphStats);
        out << ",\"events\":[";
        bool firstEvent = true;
        for (const auto& event : multiAgent->agentEvents) {
            if (!firstEvent) out << ',';
            firstEvent = false;
            out << "{\"attempt\":" << event.attempt << ",\"actor\":" << quote(event.actor)
                << ",\"proposal\":" << quote(event.proposal) << ",\"parent\":" << quote(event.parent)
                << ",\"feedback\":" << quote(event.feedback)
                << ",\"valid\":" << (event.valid ? "true" : "false")
                << ",\"accepted\":" << (event.accepted ? "true" : "false")
                << ",\"seconds\":" << event.elapsedSeconds
                << ",\"metrics\":{\"area_tiles\":" << event.metrics.area
                << ",\"physical_cells\":" << event.metrics.physicalCells
                << ",\"route_length\":" << event.metrics.routeLength << "},\"diagnostics\":";
            proposalDiagnostics(out, event.diagnostics);
            out << '}';
        }
        out << ']';
        if (control) {
            out << ",\"control_events\":[";
            for (std::size_t i = 0; i < control->events.size(); ++i) {
                const auto& event = control->events[i];
                if (i) out << ',';
                out << "{\"attempt\":" << event.attempt << ",\"action\":" << quote(event.action)
                    << ",\"status\":" << quote(event.status) << ",\"seconds\":" << event.seconds << '}';
            }
            out << ']';
        }
        out << '}';
    }
}
void snapshot(std::ostream& out, Parse& parse, CircuitGraph& graph,
              const GridChessboard& board, const std::vector<std::vector<int>>& layers,
              const std::string& algorithm, bool routed, const std::string& validationError,
              double elapsed, const IrregularLayoutResult& result,
              const MultiAgentLayoutResult* multiAgent = nullptr,
              const AgentControl* control = nullptr) {
    out << "{\n\"schema\":\"ifcn.native_candidate.v1\",\"algorithm\":" << quote(algorithm)
        << ",\"routed\":" << (routed?"true":"false") << ",\"native_mapping_valid\":" << (validationError.empty()&&routed?"true":"false")
        << ",\"native_validation_error\":" << quote(validationError) << ",\"run_time_s\":" << elapsed << ",\"layers\":[";
    bool first=true;
    for(const auto& layer:layers) { if(!first) out<<','; first=false; out<<'['; bool firstNode=true; for(int id:layer) {if(!firstNode)out<<',';firstNode=false;out<<id;}out<<']'; }
    out << "],\"nodes\":["; first=true;
    for(const auto& node:graph.nodeIndex_pos) {
        if(!first)out<<',';first=false;
        out << "{\"id\":" << node.first << ",\"name\":" << quote(parse.getNodeName(node.first)) << ",\"type\":" << quote(parse.getNodeType(node.first))
            << ",\"is_input\":" << (parse.getNodeType(node.first)=="input"?"true":"false")
            << ",\"is_output\":" << (parse.getOutputNodesIndex().count(node.first)?"true":"false")
            << ",\"x\":" << node.second.first << ",\"y\":" << node.second.second << '}';
    }
    out << "],\"edges\":["; first=true;
    for(auto edge:parse.getEffectiveEdges()) {if(!first)out<<',';first=false;out<<'['<<edge.first<<','<<edge.second<<']';}
    out << "],\"routes\":["; first=true;
    for(const auto& route:graph.routes) {
        if(!first)out<<',';first=false;
        out << "{\"source\":" << route.first.first << ",\"target\":" << route.first.second << ",\"path\":[";
        bool firstPoint=true; for(auto p:route.second) {if(!firstPoint)out<<',';firstPoint=false;out<<'['<<p.first<<','<<p.second<<']';}out<<"]}";
    }
    out << "],\"cells\":["; first=true;
    for(const auto& entry:board.gridMap) {
        if(entry.second.get_current_weight()==0)continue;
        if(!first)out<<',';first=false;
        out << "{\"x\":" << entry.first.first << ",\"y\":" << entry.first.second << ",\"phase\":" << entry.second.getPhase() << '}';
    }
    out << ']';
    diagnostics(out, result, multiAgent, control);
    out << "}\n";
    if(!out) throw std::runtime_error("Failed writing native candidate snapshot");
}

void writeExclusiveSnapshot(const std::filesystem::path& output, const std::string& contents) {
    auto temporary = output;
    temporary += ".part";
#ifdef _WIN32
    const int descriptor = ::_wopen(temporary.c_str(), _O_WRONLY | _O_CREAT | _O_EXCL | _O_BINARY,
                                    _S_IREAD | _S_IWRITE);
    const auto closeFile = ::_close;
    const auto writeFile = ::_write;
#else
    const int descriptor = ::open(temporary.c_str(), O_WRONLY | O_CREAT | O_EXCL, 0666);
    const auto closeFile = ::close;
    const auto writeFile = ::write;
#endif
    if (descriptor < 0)
        throw std::runtime_error("Cannot create candidate snapshot without overwriting: " +
                                 output.string() + ": " + std::strerror(errno));
    std::size_t offset = 0;
    while (offset < contents.size()) {
        const auto size = std::min<std::size_t>(contents.size() - offset, std::numeric_limits<int>::max());
        const auto count = writeFile(descriptor, contents.data() + offset, size);
        if (count < 0 && errno == EINTR) continue;
        if (count <= 0) {
            const std::string error = std::strerror(errno);
            closeFile(descriptor);
            std::filesystem::remove(temporary);
            throw std::runtime_error("Failed writing candidate snapshot: " + error);
        }
        offset += static_cast<std::size_t>(count);
    }
    if (closeFile(descriptor) != 0) {
        const std::string error = std::strerror(errno);
        std::filesystem::remove(temporary);
        throw std::runtime_error("Failed closing candidate snapshot: " + error);
    }
    // Publish only complete JSON files. A hard link atomically refuses an
    // existing destination, unlike rename(), which may replace one.
    try {
        std::filesystem::create_hard_link(temporary, output);
    } catch (...) {
        std::filesystem::remove(temporary);
        throw;
    }
    std::filesystem::remove(temporary);
}

namespace json = boost::json;

int exactInteger(const json::value& value, int lower, int upper) {
    if (!value.is_int64() || value.as_int64() < lower || value.as_int64() > upper)
        throw std::invalid_argument("integer outside the exact-evaluation range");
    return static_cast<int>(value.as_int64());
}

std::string exactString(const json::value& value) {
    if (!value.is_string()) throw std::invalid_argument("expected a JSON string");
    return std::string(value.as_string());
}

json::object readExactObject(const std::filesystem::path& path) {
    if (std::filesystem::file_size(path) > 16 * 1024 * 1024)
        throw std::invalid_argument("candidate/proposal exceeds 16 MiB");
    std::ifstream input(path);
    if (!input) throw std::runtime_error("cannot read evaluation input");
    std::ostringstream buffer;
    buffer << input.rdbuf();
    return json::parse(buffer.str()).as_object();
}

void exactKeys(const json::object& value, const std::set<std::string>& allowed) {
    for (const auto& item : value)
        if (!allowed.count(std::string(item.key())))
            throw std::invalid_argument("unsupported exact proposal field: " + std::string(item.key()));
}

json::array pointJson(position point) { return {point.first, point.second}; }

json::object clockFeedbackJson(const CircuitGraph& graph) {
    if (!graph.hasClockFeedback()) return {{"status", "not_run"}, {"message", "clock solving not reached"},
        {"fixed_phase_validation", false}, {"constraints_complete", false}, {"tile_count", 0}, {"zero_variable", nullptr},
        {"witness_upper_sum", 0}, {"node_epochs", json::object{}}, {"constraints", json::array{}},
        {"conflict_witness", json::array{}}, {"positions", json::array{}},
        {"route_edges", json::array{}}, {"absolute_epochs", json::array{}}};
    const auto& feedback = graph.getClockFeedback();
    const auto& positions = graph.getClockPositions();
    const auto& edges = graph.getClockRouteEdges();
    const auto boundJson = [&](const CombinationalClockBound& bound) {
        json::object result{{"bound_id", bound.boundId}, {"from", bound.from}, {"to", bound.to},
            {"upper", bound.upper}, {"kind", combinationalClockConstraintKindName(bound.kind)},
            {"route_index", nullptr}, {"route", nullptr}, {"segment_begin", nullptr},
            {"segment_end", nullptr}, {"from_position", nullptr}, {"to_position", nullptr}};
        if (bound.from < positions.size()) result["from_position"] = pointJson(positions[bound.from]);
        if (bound.to < positions.size()) result["to_position"] = pointJson(positions[bound.to]);
        if (bound.routeIndex != CombinationalClockBound::noIndex) {
            result["route_index"] = bound.routeIndex;
            if (bound.routeIndex < edges.size())
                result["route"] = json::array{edges[bound.routeIndex].first, edges[bound.routeIndex].second};
        }
        if (bound.segmentBegin != CombinationalClockBound::noIndex) result["segment_begin"] = bound.segmentBegin;
        if (bound.segmentEnd != CombinationalClockBound::noIndex) result["segment_end"] = bound.segmentEnd;
        return result;
    };
    json::array points, routeEdges, bounds, witness, epochs;
    for (auto point : positions) points.push_back(pointJson(point));
    for (auto edge : edges) routeEdges.push_back(json::array{edge.first, edge.second});
    for (const auto& bound : feedback.constraints) bounds.push_back(boundJson(bound));
    for (const auto& bound : feedback.conflictWitness) witness.push_back(boundJson(bound));
    for (auto epoch : feedback.absoluteEpochs) epochs.push_back(epoch);
    json::object nodeEpochs;
    if (feedback.absoluteEpochs.size() == positions.size()) {
        std::map<position, std::int64_t> byPosition;
        for (std::size_t i = 0; i < positions.size(); ++i) byPosition[positions[i]] = feedback.absoluteEpochs[i];
        for (const auto& node : graph.nodeIndex_pos)
            nodeEpochs[std::to_string(node.first)] = byPosition.at(node.second);
    }
    return {{"status", combinationalClockStatusName(feedback.status)}, {"message", feedback.message},
        {"fixed_phase_validation", feedback.fixedPhaseValidation}, {"constraints_complete", feedback.constraintsComplete},
        {"tile_count", feedback.tileCount},
        {"zero_variable", feedback.tileCount}, {"constraints", bounds}, {"conflict_witness", witness},
        {"witness_upper_sum", feedback.witnessUpperSum}, {"positions", points},
        {"route_edges", routeEdges}, {"absolute_epochs", epochs}, {"node_epochs", nodeEpochs},
        {"scope", "Exact constraints of this geometry; a negative cycle is not a minimum conflict core."}};
}

// Bounded transactional tools for research controllers. Source identities are
// checked before exact-order rerouting, explicit path replacement or conditional
// clock contracts; failed evaluations remain inspectable immutable artifacts.
int evaluateExactCandidate(int argc, char** argv) {
    const bool contractMode = std::string(argv[1]) == "clock-contract";
    const bool completePathMode = std::string(argv[1]) == "validate-paths";
    if (argc < 6)
        throw std::invalid_argument("evaluate requires source, baseline, proposal and output paths");
    double budget = 3.0;
    bool allowPortMoves = false;
    for (int index = 6; index < argc; ++index) {
        const std::string flag = argv[index];
        if (flag == "--allow-port-moves" && !contractMode) { allowPortMoves = true; continue; }
        if (flag != "--budget" || ++index >= argc) throw std::invalid_argument("unknown evaluation option");
        std::size_t parsed = 0;
        const std::string value = argv[index];
        budget = std::stod(value, &parsed);
        if (parsed != value.size() || !std::isfinite(budget) || budget <= 0.0 || budget > 300.0)
            throw std::invalid_argument("evaluation budget must be in (0, 300] seconds");
    }
    const std::filesystem::path output(argv[5]);
    if (std::filesystem::exists(output)) throw std::invalid_argument("evaluation output already exists");
    const auto baseline = readExactObject(argv[3]);
    const auto proposal = readExactObject(argv[4]);
    if (exactString(baseline.at("schema")) != "ifcn.native_candidate.v1" ||
        exactString(proposal.at("schema")) != (contractMode ? "ifcn.clock_contract_request.v1" : "ifcn.cooperation_proposal.v1"))
        throw std::invalid_argument("unknown exact-evaluation schema");
    if (contractMode) exactKeys(proposal, {"schema", "snapshot_id", "release_edges"});
    else exactKeys(proposal, {"schema", "snapshot_id", "operations", "routing_order", "rationale", "route_replacements"});
    const bool replacementMode = !contractMode && proposal.if_contains("route_replacements");
    if (completePathMode && !replacementMode)
        throw std::invalid_argument("validate-paths requires explicit paths for every effective edge");
    const auto snapshotId = exactString(proposal.at("snapshot_id"));
    if (snapshotId.empty() || snapshotId.size() > 256) throw std::invalid_argument("invalid snapshot identity");
    if (proposal.if_contains("rationale")) static_cast<void>(exactString(proposal.at("rationale")));
    const auto& baselineNodes = baseline.at("nodes").as_array();
    if (baselineNodes.empty() || baselineNodes.size() > 149)
        throw std::invalid_argument("exact evaluation supports 1..149 effective nodes");
    std::map<int, position> before;
    std::set<position> baselinePositions;
    for (const auto& value : baselineNodes) {
        const auto& node = value.as_object();
        const int id = exactInteger(node.at("id"), 0, 1000000);
        const position pos{exactInteger(node.at("x"), 0, 4095), exactInteger(node.at("y"), 0, 4095)};
        if (!before.emplace(id, pos).second || !baselinePositions.insert(pos).second)
            throw std::invalid_argument("duplicate baseline node or position");
    }
    using Edge = std::pair<int, int>;
    std::set<Edge> declaredEdges;
    for (const auto& value : baseline.at("edges").as_array()) {
        const auto& edge = value.as_array();
        if (edge.size() != 2 || !declaredEdges.emplace(exactInteger(edge[0], 0, 1000000),
                                                     exactInteger(edge[1], 0, 1000000)).second)
            throw std::invalid_argument("duplicate or malformed baseline edge");
    }
    std::vector<std::set<int>> declaredLayers;
    for (const auto& value : baseline.at("layers").as_array()) {
        std::set<int> layer;
        for (const auto& member : value.as_array())
            if (!layer.insert(exactInteger(member, 0, 1000000)).second)
                throw std::invalid_argument("duplicate node in baseline layer");
        declaredLayers.push_back(std::move(layer));
    }
    std::unique_ptr<Parse> parser;
    std::string topology;
    for (bool buffered : {false, true}) {
        auto trial = std::make_unique<Parse>();
        trial->parseVerilog(argv[2]);
        if (!trial->get_input_num() || !trial->get_output_num())
            throw std::invalid_argument("source requires primary inputs and outputs");
        trial->prepareQcaFanout();
        if (buffered) trial->addLayerRedundancyNode(); else trial->optimizeBufferNode();
        trial->caculateSameLayerNodeRoutePair();
        const auto effectiveEdges = trial->getEffectiveEdges();
        if (std::set<Edge>(effectiveEdges.begin(), effectiveEdges.end()) != declaredEdges ||
            trial->getlayerNodeDivVec() != declaredLayers) continue;
        std::set<int> expected;
        for (const auto& layer : trial->getlayerNodeDivVec()) expected.insert(layer.begin(), layer.end());
        bool matches = expected.size() == before.size();
        for (const auto& value : baselineNodes) {
            const auto& node = value.as_object();
            const int id = exactInteger(node.at("id"), 0, 1000000);
            matches = matches && expected.count(id) &&
                exactString(node.at("name")) == trial->getNodeName(id) &&
                exactString(node.at("type")) == trial->getNodeType(id) &&
                node.at("is_input").as_bool() == (trial->getNodeType(id) == "input") &&
                node.at("is_output").as_bool() == (trial->getOutputNodesIndex().count(id) != 0);
        }
        if (matches) {
            parser = std::move(trial);
            topology = buffered ? "layer_buffered" : "optimized_compact";
            break;
        }
    }
    if (!parser) throw std::invalid_argument("baseline DAG identities, edges or layers differ from source");
    auto& parse = *parser;
    std::set<Edge> oldRouteEdges;
    CircuitGraph::ProvidedRoutes suppliedRoutes;
    for (const auto& value : baseline.at("routes").as_array()) {
        const auto& route = value.as_object();
        const Edge edge{exactInteger(route.at("source"), 0, 1000000),
                        exactInteger(route.at("target"), 0, 1000000)};
        if (!declaredEdges.count(edge) || !oldRouteEdges.insert(edge).second)
            throw std::invalid_argument("baseline route not in DAG or duplicated");
        std::vector<position> path;
        std::set<position> unique;
        for (const auto& item : route.at("path").as_array()) {
            const auto& pair = item.as_array();
            if (pair.size() != 2) throw std::invalid_argument("malformed baseline route point");
            const position pos{exactInteger(pair[0], 0, 4095), exactInteger(pair[1], 0, 4095)};
            if (!unique.insert(pos).second) throw std::invalid_argument("baseline route repeats a tile");
            if (!path.empty() && std::abs(static_cast<int>(pos.first) - static_cast<int>(path.back().first)) +
                std::abs(static_cast<int>(pos.second) - static_cast<int>(path.back().second)) != 1)
                throw std::invalid_argument("baseline route is not four-connected");
            path.push_back(pos);
        }
        if (path.size() < 2 || path.front() != before.at(edge.first) || path.back() != before.at(edge.second))
            throw std::invalid_argument("baseline route endpoints do not match nodes");
        suppliedRoutes.emplace(edge, std::move(path));
    }
    if ((contractMode || replacementMode) && oldRouteEdges != declaredEdges)
        throw std::invalid_argument("fixed-path evaluation requires every effective route in the baseline");
    auto requested = before;
    const json::array noOperations;
    const auto& operations = contractMode ? noOperations : proposal.at("operations").as_array();
    if (replacementMode && !completePathMode && !operations.empty())
        throw std::invalid_argument("route replacement requires fixed nodes and empty operations");
    if (operations.size() > 149) throw std::invalid_argument("at most 149 exact moves are permitted");
    std::set<int> touched;
    for (const auto& value : operations) {
        const auto& operation = value.as_object();
        exactKeys(operation, {"op", "node", "x", "y"});
        if (exactString(operation.at("op")) != "move") throw std::invalid_argument("only exact move operations are supported");
        const int id = exactInteger(operation.at("node"), 0, 1000000);
        if (!requested.count(id) || !touched.insert(id).second)
            throw std::invalid_argument("unknown or repeatedly moved node");
        if (!allowPortMoves && (parse.getNodeType(id) == "input" || parse.getOutputNodesIndex().count(id)))
            throw std::invalid_argument("PI/PO coordinates are locked by experiment policy");
        requested[id] = {exactInteger(operation.at("x"), 0, 4095), exactInteger(operation.at("y"), 0, 4095)};
    }
    std::set<position> occupied;
    for (const auto& node : requested)
        if (!occupied.insert(node.second).second) throw std::invalid_argument("joint moves contain a node collision");
    std::vector<Edge> order;
    std::set<Edge> orderSet;
    const auto& requestedEdges = contractMode ? proposal.at("release_edges").as_array() : proposal.at("routing_order").as_array();
    for (const auto& value : requestedEdges) {
        const auto& pair = value.as_array();
        if (pair.size() != 2) throw std::invalid_argument("malformed routing order edge");
        const Edge edge{exactInteger(pair[0], 0, 1000000), exactInteger(pair[1], 0, 1000000)};
        if (!declaredEdges.count(edge) || !orderSet.insert(edge).second)
            throw std::invalid_argument("unknown or duplicate routing order edge");
        order.push_back(edge);
    }
    if (contractMode) {
        if (order.empty() || order.size() > 3) throw std::invalid_argument("release_edges requires 1..3 unique effective edges");
    } else if (orderSet != declaredEdges) throw std::invalid_argument("routing order must include every edge exactly once");
    std::set<Edge> replacedEdges, changedEdges;
    if (replacementMode) {
        const auto& replacements = proposal.at("route_replacements").as_array();
        if (completePathMode && replacements.size() != declaredEdges.size())
            throw std::invalid_argument("validate-paths requires every effective edge exactly once");
        if (!completePathMode && (replacements.empty() || replacements.size() > 3))
            throw std::invalid_argument("route_replacements requires 1..3 unique effective edges");
        for (const auto& value : replacements) {
            const auto& route = value.as_object();
            exactKeys(route, {"source", "target", "path"});
            const Edge edge{exactInteger(route.at("source"), 0, 1000000), exactInteger(route.at("target"), 0, 1000000)};
            if (!declaredEdges.count(edge) || !replacedEdges.insert(edge).second)
                throw std::invalid_argument("unknown or duplicate replacement edge");
            std::vector<position> path;
            for (const auto& item : route.at("path").as_array()) {
                const auto& pair = item.as_array();
                if (pair.size() != 2) throw std::invalid_argument("malformed replacement route point");
                path.emplace_back(exactInteger(pair[0], 0, 4095), exactInteger(pair[1], 0, 4095));
            }
            if (path != suppliedRoutes.at(edge)) changedEdges.insert(edge);
            suppliedRoutes.at(edge) = std::move(path);
        }
    }
    GridChessboard board;
    Astar router(board, false, 240.0);
    router.setAllowInterSourceWireOverlap(false);
    router.setOccupiedWirePenalty(0.0);
    CircuitGraph graph(parse, argv[2], board, router);
    graph.nodeIndex_pos = requested;
    json::array conflicts;
    graph.setRoutingConflictCallback([&](int source, int target, const std::string& reason) {
        conflicts.push_back(json::object{{"source", source}, {"target", target}, {"reason", reason}});
    });
    const auto started = std::chrono::steady_clock::now();
    bool cancelled = false;
    graph.setCancellationCallback([&]() {
        cancelled = cancelled || std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count() >= budget;
        return cancelled;
    });
    if (contractMode) {
        CombinationalClockWindowFeedback contract;
        contract.status = CombinationalClockStatus::Invalid;
        std::string geometryError;
        bool geometryValid = false;
        try {
            geometryValid = graph.loadProvidedIrregularRoutes(suppliedRoutes, &geometryError);
            if (geometryValid) {
                graph.assignPhases(4, 4);
                if (graph.hasClockFeedback()) {
                    std::map<position, std::size_t> tileIds;
                    const auto& points = graph.getClockPositions();
                    const auto& routeEdges = graph.getClockRouteEdges();
                    for (std::size_t index = 0; index < points.size(); ++index) tileIds.emplace(points[index], index);
                    std::vector<std::size_t> released;
                    std::vector<CombinationalClockWindowQuery> queries;
                    for (auto edge : order) {
                        const auto found = std::find(routeEdges.begin(), routeEdges.end(),
                            std::make_pair(static_cast<unsigned int>(edge.first), static_cast<unsigned int>(edge.second)));
                        if (found == routeEdges.end()) throw std::runtime_error("released edge missing from clock route provenance");
                        released.push_back(static_cast<std::size_t>(found - routeEdges.begin()));
                        queries.push_back({tileIds.at(before.at(edge.first)), tileIds.at(before.at(edge.second))});
                    }
                    contract = solveCombinationalClockArrivalWindows(graph.getClockFeedback(), released, queries, [&]() {
                        cancelled = cancelled || std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count() >= budget;
                        return cancelled;
                    });
                } else contract.message = "full clock model could not be constructed";
            } else contract.message = geometryError;
        } catch (const std::exception& exception) {
            contract = {};
            contract.status = CombinationalClockStatus::Invalid;
            contract.message = exception.what();
        }
        if (cancelled) {
            contract = {};
            contract.status = CombinationalClockStatus::Cancelled;
            contract.message = "clock contract budget exhausted";
        }
        const auto fullClock = clockFeedbackJson(graph);
        json::array retained, witness, epochs, windows, releasedEdges, frozenEdges;
        const auto& fullBounds = fullClock.at("constraints").as_array();
        for (const auto& bound : contract.retainedConstraints) retained.push_back(fullBounds.at(bound.boundId));
        for (const auto& bound : contract.conflictWitness) witness.push_back(fullBounds.at(bound.boundId));
        for (auto epoch : contract.absoluteEpochs) epochs.push_back(epoch);
        for (std::size_t index = 0; index < contract.windows.size(); ++index) {
            const auto& window = contract.windows[index];
            json::object value{{"edge", json::array{order.at(index).first, order.at(index).second}},
                {"source", window.source}, {"sink", window.sink}, {"lower", nullptr}, {"upper", nullptr}};
            if (window.lowerBounded) value["lower"] = window.lower;
            if (window.upperBounded) value["upper"] = window.upper;
            windows.push_back(value);
        }
        for (auto edge : order) releasedEdges.push_back(json::array{edge.first, edge.second});
        for (auto edge : declaredEdges) if (!orderSet.count(edge)) frozenEdges.push_back(json::array{edge.first, edge.second});
        const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();
        json::object result{{"schema", "ifcn.clock_contract.v1"}, {"snapshot_id", snapshotId},
            {"status", combinationalClockStatusName(contract.status)}, {"message", contract.message},
            {"geometry_valid", geometryValid}, {"full_clock_status", fullClock.at("status")},
            {"full_clock_feedback", fullClock}, {"positions", fullClock.at("positions")},
            {"route_edges", fullClock.at("route_edges")}, {"tile_count", fullClock.at("tile_count")},
            {"zero_variable", fullClock.at("zero_variable")}, {"release_edges", releasedEdges},
            {"frozen_edges", frozenEdges}, {"retained_constraints", retained},
            {"conflict_witness", witness}, {"witness_upper_sum", contract.witnessUpperSum},
            {"absolute_epochs", epochs}, {"windows", windows}, {"native_seconds", seconds},
            {"budget_seconds", budget}, {"route_attempts", 0}, {"explicit_path_validations", 1},
            {"scope", "Conditional tight endpoint arrival windows after releasing only the requested routes' bounds; all other paths and node coordinates remain fixed. Windows are individually tight, not a joint-feasibility certificate. Replacement paths require complete native geometry and clock validation."}};
        writeExclusiveSnapshot(output, json::serialize(result) + "\n");
        return contract.status == CombinationalClockStatus::Feasible ? 0 : 10;
    }
    bool routed = false;
    std::string status, error;
    CombinationalLayoutMetrics metrics;
    try {
        routed = replacementMode ? graph.validateProvidedIrregularRoutes(suppliedRoutes, 4, 4, &error)
                                 : graph.routeProvidedIrregularPlacement(order);
        if (routed) metrics = validateCombinationalLayout(parse, graph, 4, 4);
        if (cancelled) { status = "cancelled"; error = "exact evaluation budget exhausted"; }
        else if (routed && metrics.valid) status = "feasible";
        else if (graph.hasClockFeedback() && graph.getClockFeedback().status == CombinationalClockStatus::InfeasibleFixedGeometry) {
            status = "clock_infeasible"; error = graph.getClockFeedback().message;
        } else if (graph.routes.size() < declaredEdges.size()) { status = "routing_failed"; error = "provided order could not route every edge"; }
        else { status = "validation_failed"; if (error.empty()) error = metrics.error.empty() ? "complete routing rejected by geometric or clock validation" : metrics.error; }
    } catch (const std::exception& exception) { status = cancelled ? "cancelled" : "validation_failed"; error = exception.what(); }
    if (graph.nodeIndex_pos != requested) throw std::runtime_error("evaluator changed requested node positions");
    if (completePathMode && graph.routes != suppliedRoutes)
        throw std::runtime_error("exact path validation changed a supplied wire");
    const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();
    const bool valid = status == "feasible";
    json::array nodes, edges, routes, cells, layers, changes, requestedOrder, executedOrder;
    for (const auto& layer : parse.getlayerNodeDivVec()) {
        json::array members; for (int id : layer) members.push_back(id); layers.push_back(members);
    }
    std::uint64_t minX = 4095, minY = 4095, maxX = 0, maxY = 0;
    const auto include = [&](position point) {
        minX = std::min(minX, static_cast<std::uint64_t>(point.first)); minY = std::min(minY, static_cast<std::uint64_t>(point.second));
        maxX = std::max(maxX, static_cast<std::uint64_t>(point.first)); maxY = std::max(maxY, static_cast<std::uint64_t>(point.second));
    };
    for (const auto& node : graph.nodeIndex_pos) {
        const auto id = node.first; const auto pos = node.second; include(pos);
        nodes.push_back(json::object{{"id", id}, {"name", parse.getNodeName(id)}, {"type", parse.getNodeType(id)},
            {"is_input", parse.getNodeType(id) == "input"}, {"is_output", parse.getOutputNodesIndex().count(id) != 0},
            {"x", pos.first}, {"y", pos.second}});
        if (pos != before.at(id)) changes.push_back(json::object{{"node", id}, {"from", pointJson(before.at(id))}, {"to", pointJson(pos)}});
    }
    std::size_t routeLength = 0;
    for (auto edge : declaredEdges) edges.push_back(json::array{edge.first, edge.second});
    for (const auto& route : graph.routes) {
        json::array path;
        for (auto point : route.second) { include(point); path.push_back(pointJson(point)); }
        if (!route.second.empty()) routeLength += route.second.size() - 1;
        routes.push_back(json::object{{"source", route.first.first}, {"target", route.first.second}, {"path", path}});
    }
    for (const auto& cell : board.gridMap)
        if (cell.second.get_current_weight() != 0)
            cells.push_back(json::object{{"x", cell.first.first}, {"y", cell.first.second}, {"phase", cell.second.getPhase()}});
    const auto& trace = graph.getExactRoutingTrace();
    for (auto edge : order) requestedOrder.push_back(json::array{edge.first, edge.second});
    for (auto edge : trace.executedOrder) executedOrder.push_back(json::array{edge.first, edge.second});
    json::array replaced, changed, preservedRoutes;
    for (auto edge : replacedEdges) replaced.push_back(json::array{edge.first, edge.second});
    for (auto edge : changedEdges) changed.push_back(json::array{edge.first, edge.second});
    if (replacementMode) for (auto edge : declaredEdges)
        if (completePathMode ? !changedEdges.count(edge) : !replacedEdges.count(edge))
            preservedRoutes.push_back(json::array{edge.first, edge.second});
    const char* mode = "exact_order_reroute";
    const char* scope = "One fixed-placement, exact-order reroute; independent source and exported-device verification still required.";
    if (completePathMode) {
        mode = "exact_paths_after_placement";
        scope = "Validates all supplied paths at the exact requested gate positions, with native clock assignment and no rerouting.";
    } else if (replacementMode) {
        mode = "route_replacement";
        scope = "Explicit replacement of at most three paths with fixed nodes and all other paths preserved exactly; no A* rerouting. Independent exported-device verification still required.";
    }
    json::object result{{"schema", "ifcn.native_candidate.v1"}, {"algorithm", "cooperation_exact"},
        {"topology", topology}, {"routed", valid}, {"native_mapping_valid", valid},
        {"native_validation_error", error}, {"run_time_s", seconds}, {"layers", layers}, {"nodes", nodes},
        {"edges", edges}, {"routes", routes}, {"cells", cells},
        {"metrics", json::object{{"width", maxX - minX + 1}, {"height", maxY - minY + 1},
            {"area_tiles", (maxX - minX + 1) * (maxY - minY + 1)}, {"physical_cells", valid ? metrics.physicalCells : 0},
            {"route_length", routeLength}}},
        {"clock_feedback", clockFeedbackJson(graph)},
        {"evaluation", json::object{{"snapshot_id", snapshotId}, {"status", status}, {"route_attempts", trace.attempts},
            {"mode", mode},
            {"explicit_path_validations", replacementMode ? 1 : 0}, {"replaced_edges", replaced},
            {"changed_edges", changed}, {"preserved_route_edges", preservedRoutes},
            {"requested_routing_order", requestedOrder}, {"executed_prefix", executedOrder}, {"allow_port_moves", allowPortMoves},
            {"native_seconds", seconds}, {"budget_seconds", budget}, {"routing_conflicts", conflicts}, {"node_changes", changes},
            {"coordinates_preserved_exactly", true}, {"fallback_used", false}, {"max_same_phase_tiles", 4},
            {"proposal", proposal}, {"scope", scope}}}};
    writeExclusiveSnapshot(output, json::serialize(result) + "\n");
    return valid ? 0 : 10;
}
}
int main(int argc, char** argv) {
    try {
        if (argc >= 2 && (std::string(argv[1]) == "evaluate" || std::string(argv[1]) == "clock-contract"
                         || std::string(argv[1]) == "validate-paths")) return evaluateExactCandidate(argc, argv);
        if (argc == 3 && std::string(argv[1]) == "inspect") {
            std::cout << "{\"schema\":\"ifcn.netlist_size.v1\",\"topologies\":[";
            bool first = true;
            std::size_t maximum = 0;
            for (const bool buffered : {false, true}) {
                Parse parse;
                parse.parseVerilog(argv[2]);
                if (!parse.get_input_num() || !parse.get_output_num())
                    throw std::runtime_error("Circuit must have primary inputs and outputs");
                parse.prepareQcaFanout();
                if (buffered) parse.addLayerRedundancyNode();
                else parse.optimizeBufferNode();
                parse.caculateSameLayerNodeRoutePair();
                std::size_t nodes = 0, width = 0, depth = 0;
                for (const auto& layer : parse.getlayerNodeDivVec()) {
                    nodes += layer.size(); width = std::max(width, layer.size());
                    if (!layer.empty()) ++depth;
                }
                maximum = std::max(maximum, nodes);
                if (!first) std::cout << ',';
                first = false;
                std::cout << "{\"topology\":" << quote(buffered ? "layer_buffered" : "optimized_compact")
                    << ",\"nodes\":" << nodes << ",\"edges\":" << parse.getEffectiveEdges().size()
                    << ",\"max_layer_width\":" << width << ",\"topological_depth\":" << depth << '}';
            }
            std::cout << "],\"max_candidate_nodes\":" << maximum << "}\n";
            return 0;
        }
        if (argc < 4 || (std::string(argv[1]) != "irregular" && std::string(argv[1]) != "multi_agent")) {
            const bool help = argc == 2 && std::string(argv[1]) == "--help";
            auto& stream = help ? std::cout : std::cerr;
            stream << "Usage: ifcn_combinational_pnr <irregular|multi_agent> <input.v> <candidate.json> [--budget seconds] [--attempts count] [--max-nodes count] [--candidates-dir directory] [--agent-control | --no-feedback]\n"
                   << "       ifcn_combinational_pnr inspect <input.v>  (count candidate nodes without routing)\n"
                   << "       ifcn_combinational_pnr evaluate <source.v> <baseline.json> <proposal.json> <candidate.json> [--budget seconds] [--allow-port-moves]\n"
                   << "       ifcn_combinational_pnr validate-paths <source.v> <baseline.json> <proposal.json> <candidate.json> [--budget seconds] [--allow-port-moves]\n"
                   << "       ifcn_combinational_pnr clock-contract <source.v> <baseline.json> <request.json> <contract.json> [--budget seconds]\n";
            return help ? 0 : 2;
        }
        const std::string algorithm = argv[1];
        IrregularLayoutOptions options;
        MultiAgentSearchOptions controls;
        bool agentControl = false;
        std::filesystem::path candidatesDirectory;
        for (int i = 4; i < argc; ++i) {
            const std::string flag = argv[i];
            if (flag == "--agent-control") {
                if (algorithm != "multi_agent") throw std::runtime_error("--agent-control requires multi_agent");
                agentControl = true;
                continue;
            }
            if (flag == "--no-feedback") {
                if (algorithm != "multi_agent") throw std::runtime_error("--no-feedback requires multi_agent");
                controls.feedbackEnabled = false;
                continue;
            }
            if (++i == argc) throw std::runtime_error("Missing value for " + flag);
            std::size_t parsed = 0;
            const std::string value = argv[i];
            if (flag == "--candidates-dir") {
                if (!candidatesDirectory.empty() || value.empty())
                    throw std::runtime_error("--candidates-dir requires one nonempty directory path");
                candidatesDirectory = std::filesystem::absolute(value).lexically_normal();
                continue;
            }
            if (flag == "--budget") options.timeBudgetSeconds = std::stod(value, &parsed);
            else if (flag == "--attempts") options.maxAttempts = std::stoi(value, &parsed);
            else if (flag == "--max-nodes") {
                if (value.empty() || value.front() == '-')
                    throw std::runtime_error("--max-nodes requires a positive count");
                const auto count = std::stoull(value, &parsed);
                if (!count || count > std::numeric_limits<std::size_t>::max())
                    throw std::runtime_error("--max-nodes requires a positive count");
                options.maxCandidateNodes = static_cast<std::size_t>(count);
            }
            else throw std::runtime_error("Unknown option: " + flag);
            if (parsed != value.size()) throw std::runtime_error("Invalid numeric value for " + flag);
        }
        if (agentControl && !controls.feedbackEnabled)
            throw std::runtime_error("--agent-control cannot be combined with --no-feedback");
        const auto started = std::chrono::steady_clock::now();
        std::size_t candidateNumber = 0;
        if (!candidatesDirectory.empty()) {
            if (std::filesystem::exists(candidatesDirectory)) {
                if (!std::filesystem::is_directory(candidatesDirectory) ||
                    !std::filesystem::is_empty(candidatesDirectory))
                    throw std::runtime_error("Candidate directory must be empty; refusing to overwrite: " +
                                             candidatesDirectory.string());
            } else {
                std::filesystem::create_directories(candidatesDirectory);
            }
            candidatesDirectory = std::filesystem::weakly_canonical(candidatesDirectory);
            const auto finalPath = std::filesystem::weakly_canonical(std::filesystem::absolute(argv[3]));
            if (finalPath.parent_path() == candidatesDirectory &&
                finalPath.filename().string().rfind("candidate_", 0) == 0)
                throw std::runtime_error("Final output conflicts with reserved candidate snapshot filenames");
            options.onCandidate = [&](Parse& parse, const GraphDrawCandidate& candidate,
                                      const CombinationalLayoutMetrics& metrics, const std::string& seed) {
                if (!metrics.valid) throw std::runtime_error("Observer received an invalid candidate");
                GridChessboard board;
                Astar router(board, false, 240.0);
                CircuitGraph graph(parse, argv[2], board, router);
                graph.nodeIndex_pos = candidate.nodePositions;
                graph.routes = candidate.routes;
                board.gridMap = candidate.gridCells;
                std::vector<std::vector<int>> layers;
                for (const auto& layer : parse.getlayerNodeDivVec()) layers.emplace_back(layer.begin(), layer.end());
                IrregularLayoutResult observation;
                observation.success = true;
                observation.selectedSeed = seed;
                observation.metrics = metrics;
                observation.elapsedSeconds = std::chrono::duration<double>(
                    std::chrono::steady_clock::now() - started).count();
                std::ostringstream data;
                snapshot(data, parse, graph, board, layers, algorithm, true, {},
                         observation.elapsedSeconds, observation);
                std::ostringstream name;
                name << "candidate_" << std::setw(6) << std::setfill('0') << ++candidateNumber << ".json";
                writeExclusiveSnapshot(candidatesDirectory / name.str(), data.str());
            };
        }
        const GraphDrawSearchCallback progress = [](const GraphDrawSearchProgress& event) {
            if (event.improved) std::cerr << event.message << '\n';
        };
        IrregularLayoutResult irregularResult;
        MultiAgentLayoutResult multiAgentResult;
        AgentControl controller;
        const MultiAgentPolicyCallback policy = agentControl
            ? MultiAgentPolicyCallback([&](const MultiAgentDecisionContext& context) { return controller.decide(context); })
            : MultiAgentPolicyCallback{};
        const bool cooperative = algorithm == "multi_agent";
        if (cooperative) multiAgentResult = searchMultiAgentLayout(argv[2], options, progress, policy, controls);
        else irregularResult = searchIrregularLayout(argv[2], options, progress);
        const IrregularLayoutResult& result = cooperative
            ? static_cast<const IrregularLayoutResult&>(multiAgentResult) : irregularResult;
        const auto* telemetry = cooperative ? &multiAgentResult : nullptr;
        if (!result.success || !result.parse) {
            std::ofstream out(argv[3]);
            if (!out) throw std::runtime_error("Cannot write failure diagnostic");
            out << "{\"schema\":\"ifcn.native_candidate.v1\",\"algorithm\":" << quote(algorithm)
                << ",\"routed\":false,\"native_mapping_valid\":false,\"native_validation_error\":"
                << quote(result.error) << ",\"run_time_s\":" << result.elapsedSeconds
                << ",\"layers\":[],\"nodes\":[],\"edges\":[],\"routes\":[],\"cells\":[]";
            diagnostics(out, result, telemetry, agentControl ? &controller : nullptr);
            out << "}\n";
            std::cerr << result.error << '\n';
            return 10;
        }
        auto& parse = *result.parse;
        GridChessboard board;
        Astar router(board, false, 240.0);
        CircuitGraph graph(parse, argv[2], board, router);
        graph.nodeIndex_pos = result.layout.nodePositions;
        graph.routes = result.layout.routes;
        board.gridMap = result.layout.gridCells;
        std::vector<std::vector<int>> layers;
        for (const auto& layer : parse.getlayerNodeDivVec()) layers.emplace_back(layer.begin(), layer.end());
        const auto validation = validateCombinationalLayout(parse, graph, 4, 4);
        std::ofstream out(argv[3]);
        if (!out) throw std::runtime_error("Cannot write native candidate snapshot");
        snapshot(out, parse, graph, board, layers, algorithm, result.success,
                 validation.error, result.elapsedSeconds, result, telemetry, agentControl ? &controller : nullptr);
        if (!validation.valid) { std::cerr << validation.error << '\n'; return 10; }
        std::cout << "IFCN_NATIVE_CANDIDATE_READY\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
