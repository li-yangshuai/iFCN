#pragma once

#include <algorithm>
#include <charconv>
#include <cctype>
#include <limits>
#include <map>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <tuple>
#include <unordered_map>
#include <utility>
#include <vector>

#include <layout/algorithms/phase_codec.h>
#include <mapping/io/ifcnPrimaryOutputs.h>

namespace fcngraph {

inline int largeWaveFanin(std::string_view type)
{
    if (type == "input") return 0;
    if (type == "output" || type == "not" || type == "wire" || type == "fanout") return 1;
    if (type == "and" || type == "or") return 2;
    if (type == "maj") return 3;
    return -1;
}

// A right/down run occupies the interior tiles on its axis. Include each
// bend on both axes so only two straight, perpendicular runs may cross.
// Keep one interval per run, not a second copy of every routed tile.
class IfcnLargeWaveTracks
{
public:
    void add(unsigned x, unsigned y, unsigned u, unsigned v, int source,
             bool startsAtGate, bool endsAtGate)
    {
        const bool vertical = x == u;
        const unsigned lo = (vertical ? y : x) + startsAtGate;
        const unsigned hi = (vertical ? v : u) - endsAtGate;
        if (lo <= hi) runs.push_back({vertical, vertical ? x : y, lo, hi, source});
    }

    void validate()
    {
        std::sort(runs.begin(), runs.end(), [](const Run &a, const Run &b) {
            return std::tie(a.vertical, a.line, a.begin) < std::tie(b.vertical, b.line, b.begin);
        });
        const Run *longest = nullptr;
        for (const auto &run : runs) {
            if (longest && longest->vertical == run.vertical && longest->line == run.line &&
                run.begin <= longest->end) {
                if (run.source != longest->source)
                    throw std::runtime_error("Different 2DDWave sources " +
                        std::to_string(longest->source) + " and " + std::to_string(run.source) +
                        " overlap at (" + std::to_string(run.vertical ? run.line : run.begin) + "," +
                        std::to_string(run.vertical ? run.begin : run.line) + ")");
                if (run.end <= longest->end) continue;
            }
            longest = &run;
        }
    }

private:
    struct Run {
        bool vertical;
        unsigned line, begin, end;
        int source;
    };
    std::vector<Run> runs;
};

// Cropping may shift the initial phase, but every occupied tile must
// belong to the same clock wave, including disconnected components.
class IfcnLargeWaveClock
{
public:
    bool matches(unsigned x, unsigned y, int phase)
    {
        if (phase < 0 || phase >= 4) return false;
        const unsigned wave = (x + y) % 4;
        if (!origin) origin = (phase + 4 - wave) % 4;
        return (*origin + wave) % 4 == static_cast<unsigned>(phase);
    }

private:
    std::optional<unsigned> origin;
};

// An output may also drive another gate. Explicit output IDs take
// precedence over inferring terminals from the absence of outgoing arcs.
struct IfcnLargeWavePorts
{
    std::set<std::string> names;
    std::size_t inputs = 0, outputs = 0;
    bool omittedTerminal = false;
    std::vector<int> passiveTerminals;

    void add(int id, std::string_view type, std::string name, bool sink,
             const IfcnPrimaryOutputMetadata &primary)
    {
        const bool input = type == "input";
        const bool output = primary.isExplicit() ? primary.nodes().count(id) != 0
                                                  : type == "output" || (!input && sink);
        if (type == "output" && !output) omittedTerminal = true;
        // Passive sinks have no outgoing wire on which to observe their value.
        // Map their last cell as the terminal, just like an output alias.
        if (output && sink && (type == "wire" || type == "fanout"))
            passiveTerminals.push_back(id);
        if (!input && !output) return;
        if (!name.empty() && name.front() == '\\') name.erase(0, 1);
        if (name.empty() || !names.insert(name).second)
            throw std::runtime_error("Empty or duplicate 2DDWave port name: " + name);
        inputs += input;
        outputs += output;
    }
};

// Older files can omit summary fields. If provided, these describe the
// logical netlist and can reveal a truncated export before cell mapping.
struct IfcnLargeWaveMetadata
{
    bool enabled = false;
    bool aligned = false;
    bool algorithmDeclared = false;
    bool phaseCountDeclared = false;
    bool dataStarted = false;
    std::vector<std::pair<std::string, std::string>> pendingHeaders;
    std::size_t originX = 0, originY = 0;
    std::optional<std::size_t> width, height;
    std::optional<position> lastTile;
    std::set<std::string> declaredHeaders;
    unsigned phaseOrigin = 0, patternOffset = 0;
    std::optional<unsigned> fixedOrigin;
    IfcnLargeWaveClock physicalClock;
    unsigned int phaseMarkers = 0;
    std::optional<std::size_t> gates, edges, length, inputs, outputs;

    // Old Large exports may specify only the scheme and crop origin. New
    // explicit maps already incorporate these offsets and are authoritative.
    phase_codec::PhaseMatrix implicitPeriod() const
    {
        const auto shift = fixedOrigin.value_or(phaseOrigin + patternOffset);
        phase_codec::PhaseMatrix period(4, std::vector<int>(4));
        for (unsigned y = 0; y < 4; ++y)
            for (unsigned x = 0; x < 4; ++x)
                period[y][x] = (shift + x + y) % 4;
        return period;
    }

    void observePhysical(unsigned x, unsigned y, int phase)
    {
        if (enabled && !physicalClock.matches(x / 5, y / 5, phase))
            throw std::runtime_error("Invalid 2DDWave physical phase at (" +
                                     std::to_string(x) + "," + std::to_string(y) + ")");
    }

    void validateClock(int phaseCount, const phase_codec::PhaseMatrix *period) const
    {
        if (!enabled) return;
        if (phaseCount != 4) throw std::runtime_error("Large 2DDWave requires four phases");
        if (!period) return;
        if (period->empty()) throw std::runtime_error("Missing periodic 2DDWave tile(0,0)");
        if (period->size() != 4) throw std::runtime_error("Invalid 2DDWave clock period");
        auto clock = physicalClock;
        for (unsigned y = 0; y < 4; ++y) {
            if ((*period)[y].size() != 4) throw std::runtime_error("Invalid 2DDWave clock period");
            for (unsigned x = 0; x < 4; ++x)
                if (!clock.matches(x, y, (*period)[y][x]))
                    throw std::runtime_error("Invalid 2DDWave clock template");
        }
    }

    static std::string_view trim(std::string_view value)
    {
        const auto begin = value.find_first_not_of(" \t\r");
        if (begin == std::string_view::npos) return std::string_view{};
        return value.substr(begin, value.find_last_not_of(" \t\r") - begin + 1);
    }

    static std::string lower(std::string_view text)
    {
        std::string result(text);
        std::transform(result.begin(), result.end(), result.begin(),
                       [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        return result;
    }

    void observeLine(std::string_view line, std::string_view section)
    {
        if (line.empty() || line.front() != '#') return;
        line.remove_prefix(1);
        const auto colon = line.find(':');
        const auto key = lower(trim(line.substr(0, colon)));
        const auto value = colon == line.npos ? std::string_view{} : trim(line.substr(colon + 1));
        if (key == "nodes info" || key == "paths info" || key == "phase map" ||
            key == "encoded phase map" || key == "physical phase map" || key == "phase codec")
            dataStarted = true;
        if (key == "algorithm") {
            const bool large = lower(value) == "2ddwave_lgd_large";
            if (enabled || (large && (algorithmDeclared || dataStarted)))
                throw std::runtime_error("Duplicate or late 2DDWave algorithm declaration");
            algorithmDeclared = true;
            if (large) {
                enabled = true;
                for (const auto &[name, field] : pendingHeaders) observeHeader(name, field);
                pendingHeaders.clear();
            }
        }
        // A legacy writer may put the crop origin before the algorithm.
        // Do not impose Large-specific restrictions on other algorithms.
        if (!enabled) {
            if (!dataStarted && isSummaryField(key)) pendingHeaders.emplace_back(key, value);
            return;
        }
        observeHeader(key, value);
        if ((section == "nodes" && key == "paths info") ||
            (section == "paths" && key == "nodes info") ||
            ((section == "nodes" || section == "paths") &&
             (key == "phase map" || key == "encoded phase map")))
            throw std::runtime_error("IFCN node or route section is not closed");
    }

    static bool isSummaryField(std::string_view key)
    {
        return key == "phase origin" || key == "pattern offset" ||
               key == "fixed clock template original origin" || key == "phase count" ||
               key == "clock scheme" || key == "input sync" || key == "gates number" ||
               key == "edges number" || key == "wire length" || key == "input/output" ||
               key == "absolute bbox" || key == "layout area";
    }

    void readAbsoluteBounds(std::string_view value);

    void observeHeader(std::string_view key, std::string_view value)
    {
        if (isSummaryField(key) && !declaredHeaders.emplace(key).second)
            throw std::runtime_error("Duplicate 2DDWave " + std::string(key));
        const auto count = [&](std::string_view field) {
            std::size_t result = 0;
            field = trim(field);
            if (!field.empty()) {
                const auto end = field.data() + field.size();
                const auto parsed = std::from_chars(field.data(), end, result);
                if (parsed.ec == std::errc{} && parsed.ptr == end) return result;
            }
            throw std::runtime_error("Invalid 2DDWave " + std::string(key));
        };
        if (key == "layout area") {
            if (value.find(':') == value.npos) {
                count(value); // Legacy summary without dimensions.
                return;
            }
            std::optional<std::size_t> area;
            while (!value.empty()) {
                const auto comma = value.find(',');
                const auto field = value.substr(0, comma);
                const auto colon = field.find(':');
                const auto label = lower(trim(field.substr(0, colon)));
                auto *size = label == "width" ? &width : label == "height" ? &height :
                             label == "area" ? &area : nullptr;
                if (!size || *size || colon == field.npos)
                    throw std::runtime_error("Invalid 2DDWave layout dimensions");
                *size = count(field.substr(colon + 1));
                if (comma == value.npos) break;
                value.remove_prefix(comma + 1);
            }
            if (!width || !height || !*width || !*height ||
                *width > std::numeric_limits<int>::max() || *height > std::numeric_limits<int>::max() ||
                (area && *area != *width * static_cast<unsigned long long>(*height)))
                throw std::runtime_error("Invalid 2DDWave layout dimensions");
        } else if (key == "absolute bbox") {
            readAbsoluteBounds(value);
        } else if (key == "phase origin" || key == "pattern offset" ||
                   key == "fixed clock template original origin") {
            // Accept both "x,y" and "top-left=(x,y), ..." from older writers.
            const auto comma = value.find(',');
            const auto first = value.find_first_of("0123456789");
            if (comma == value.npos || first >= comma)
                throw std::runtime_error("Invalid 2DDWave " + std::string(key));
            auto tail = trim(value.substr(comma + 1));
            const auto x = count(value.substr(first, comma - first));
            const auto y = count(tail.substr(0, tail.find_first_not_of("0123456789")));
            const auto shift = (x % 4 + y % 4) % 4;
            if (key == "phase origin") phaseOrigin = shift;
            else if (key == "pattern offset") patternOffset = shift;
            else fixedOrigin = shift;
        } else if (key == "clock scheme") {
            std::string scheme;
            for (unsigned char c : value)
                if (!std::isspace(c)) scheme += static_cast<char>(std::tolower(c));
            if (scheme != "2ddwave" && scheme != "tddwave" && scheme != "2dd" && scheme != "tdd")
                throw std::runtime_error("Large 2DDWave requires the 2DDWave clock scheme");
        } else if (key == "gates number") gates = count(value);
        else if (key == "edges number") edges = count(value);
        else if (key == "wire length") length = count(value);
        else if (key == "input sync") aligned = lower(value) == "aligned";
        else if (key == "input/output") {
            const auto slash = value.find('/');
            if (slash == value.npos) throw std::runtime_error("Invalid 2DDWave input/output counts");
            inputs = count(value.substr(0, slash));
            outputs = count(value.substr(slash + 1));
        } else if (key == "phase count") {
            if (count(value) != 4) throw std::runtime_error("Large 2DDWave requires four phases");
            phaseCountDeclared = true;
        } else if (key == "phase map" || key == "encoded phase map") ++phaseMarkers;
    }

    void finish(std::string_view section) const
    {
        if (!enabled) return;
        if (width && (originX + *width - 1 > std::numeric_limits<int>::max() ||
                      originY + *height - 1 > std::numeric_limits<int>::max() ||
                      (lastTile && (originX + *width - 1 != lastTile->first ||
                                    originY + *height - 1 != lastTile->second))))
            throw std::runtime_error("Inconsistent 2DDWave layout dimensions and absolute bbox");
        if (section == "nodes" || section == "paths")
            throw std::runtime_error("IFCN node or route section is not closed");
        if (phaseCountDeclared && !phaseMarkers)
            throw std::runtime_error("Missing 2DDWave phase map");
        if (phaseMarkers && phaseMarkers != 2)
            throw std::runtime_error("Invalid 2DDWave phase map section");
    }

    void validatePosition(unsigned x, unsigned y) const
    {
        // All route steps are monotone, so checking endpoints also bounds every bend.
        if (x < originX || y < originY ||
            (width && (x - originX >= *width || y - originY >= *height)) ||
            (lastTile && (x > lastTile->first || y > lastTile->second)))
            throw std::runtime_error("Occupied tile outside declared 2DDWave layout dimensions");
    }

    void validateCounts(std::size_t nodeCount, std::size_t routeCount, std::size_t wireLength,
                        const IfcnLargeWavePorts &ports) const
    {
        if (!enabled) return;
        if (!ports.inputs || !routeCount) throw std::runtime_error("Missing 2DDWave inputs or routes");
        if ((gates && *gates != nodeCount) || (edges && *edges != routeCount) ||
            (length && *length != wireLength) || (inputs && *inputs != ports.inputs) ||
            (outputs && *outputs != ports.outputs))
            throw std::runtime_error("2DDWave header counts disagree with the routed netlist");
        if (ports.omittedTerminal)
            throw std::runtime_error("Missing 2DDWave output terminal in primary output nodes");
    }
};

// Read an entire record, including separators. Searching for coordinate pairs
// silently skips malformed tiles, and a .* regex over a long route can exhaust
// the stack. Use the same scanner for the CLI tools and the Qt importer.
class IfcnGeometryLine
{
public:
    explicit IfcnGeometryLine(std::string_view line) : text_(line) {}

    void absoluteBounds(IfcnLargeWaveMetadata &metadata)
    {
        const bool parentheses = consume('(');
        metadata.originX = number();
        expect(',');
        metadata.originY = number();
        if (parentheses) expect(')');
        if (consume('-')) {
            const auto last = tile();
            if (last.first < metadata.originX || last.second < metadata.originY)
                throw std::runtime_error("Reversed 2DDWave absolute bbox");
            metadata.lastTile = last;
        }
        skipSpace();
        if (!text_.empty()) throw std::runtime_error("Malformed 2DDWave absolute bbox");
    }

    std::pair<int, IfcnObservationNode> node()
    {
        const int id = number();
        expect(',');
        auto name = field();
        auto type = field();
        std::transform(type.begin(), type.end(), type.begin(),
                       [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        const auto pos = tile();
        finish();
        return {id, {std::move(name), std::move(type), pos}};
    }

    template<class Append>
    std::pair<int, int> route(Append append)
    {
        expect('(');
        const int source = number();
        expect(',');
        const int target = number();
        expect(')');
        expect(':');
        do {
            append(tile());
        } while (consume(','));
        finish();
        return {source, target};
    }

    template<class Append>
    void expandedPhases(int count, Append append)
    {
        try {
            do {
                const auto pos = tile();
                expect(':');
                const int phase = number();
                if (phase >= count)
                    throw std::runtime_error("tile phase is out of range");
                expect(';');
                append(pos, phase);
                skipSpace();
            } while (!text_.empty() && text_.front() != '#');
        } catch (const std::runtime_error &error) {
            throw std::runtime_error(std::string("invalid expanded phase map: ") + error.what());
        }
    }

private:
    std::string_view text_;

    void skipSpace()
    {
        while (!text_.empty() && std::isspace(static_cast<unsigned char>(text_.front())))
            text_.remove_prefix(1);
    }

    bool consume(char c)
    {
        skipSpace();
        if (text_.empty() || text_.front() != c) return false;
        text_.remove_prefix(1);
        return true;
    }

    void expect(char c)
    {
        if (!consume(c))
            throw std::runtime_error(std::string("malformed IFCN geometry, expected '") + c + "'");
    }

    int number()
    {
        skipSpace();
        int value;
        const auto result = std::from_chars(text_.data(), text_.data() + text_.size(), value);
        if (result.ec != std::errc{} || value < 0)
            throw std::runtime_error("invalid IFCN node ID or coordinate");
        text_.remove_prefix(result.ptr - text_.data());
        return value;
    }

    std::string field()
    {
        skipSpace();
        const auto end = text_.find(',');
        if (end == std::string_view::npos || end == 0)
            throw std::runtime_error("missing IFCN node name or type");
        auto value = text_.substr(0, end);
        while (std::isspace(static_cast<unsigned char>(value.back()))) value.remove_suffix(1);
        text_.remove_prefix(end + 1);
        return std::string(value);
    }

    position tile()
    {
        expect('(');
        const unsigned int x = number();
        expect(',');
        const unsigned int y = number();
        expect(')');
        // The mapping uses 5x5 cells per tile and unsigned cell coordinates.
        constexpr auto maxTile = (std::numeric_limits<unsigned int>::max() - 4u) / 5u;
        if (x > maxTile || y > maxTile)
            throw std::runtime_error("IFCN tile exceeds the cell coordinate range");
        return {x, y};
    }

    void finish()
    {
        expect(';');
        skipSpace();
        if (!text_.empty() && text_.front() != '#')
            throw std::runtime_error("unexpected data after IFCN geometry record");
    }
};

inline void IfcnLargeWaveMetadata::readAbsoluteBounds(std::string_view value)
{
    IfcnGeometryLine(value).absoluteBounds(*this);
}

// Both CLI tools must reject inconsistent geometry before deriving the local
// ports used by the cell mapper. Crossings between wires are checked later by
// the layer-aware mapper. A route may never traverse an occupied gate tile.
inline NodeLinkMap ifcnNodeLinks(
    const std::map<int, IfcnObservationNode> &nodes,
    const std::map<std::pair<int, int>, std::vector<position>> &routes,
    const IfcnLargeWaveMetadata &largeWave,
    const IfcnPrimaryOutputMetadata &primaryOutputs)
{
    if (nodes.empty()) throw std::runtime_error("IFCN layout contains no nodes");
    NodeLinkMap links;
    std::unordered_map<position, int, MappingPositionHash> occupied;
    for (const auto &[id, node] : nodes) {
        const auto [prior, inserted] = occupied.emplace(node.pos, id);
        if (!inserted)
            throw std::runtime_error("IFCN nodes " + std::to_string(prior->second) + " and " +
                                     std::to_string(id) + " share one tile");
        links.try_emplace(std::make_pair(node.pos, node.type));
    }
    IfcnLargeWaveTracks tracks;
    std::size_t wireLength = 0;
    for (const auto &[edge, path] : routes) {
        const auto reject = [&](const std::string &reason) {
            throw std::runtime_error("IFCN route " + std::to_string(edge.first) + "->" +
                                     std::to_string(edge.second) + " " + reason);
        };
        if (!nodes.count(edge.first) || !nodes.count(edge.second))
            reject("refers to an unknown node");
        const auto &source = nodes.at(edge.first);
        const auto &sink = nodes.at(edge.second);
        if (path.size() < 2) reject("has fewer than two coordinates");
        wireLength += path.size() - 1;
        if (path.front() != source.pos || path.back() != sink.pos)
            reject("endpoints do not match its nodes");
        std::size_t start = 0;
        for (std::size_t i = 1; i < path.size(); ++i) {
            const auto [x, y] = path[i - 1];
            const auto [u, v] = path[i];
            if (largeWave.enabled && (u < x || v < y)) reject("runs backwards");
            if ((x > u ? x - u : u - x) + (y > v ? y - v : v - y) != 1)
                reject("contains a non-adjacent step");
            if (i + 1 < path.size() && occupied.count(path[i]))
                reject("crosses a logic node");
            if (largeWave.enabled && (i + 1 == path.size() ||
                (x == u) != (u == path[i + 1].first))) {
                tracks.add(path[start].first, path[start].second, u, v, edge.first,
                           start == 0, i + 1 == path.size());
                start = i;
            }
        }

        auto &outputs = links.at({source.pos, source.type}).second;
        if ((source.type == "and" || source.type == "or" || source.type == "maj") &&
            !outputs.empty() && outputs.front() != path[1])
            reject("uses multiple output ports on one gate");
        outputs.push_back(path[1]);

        auto &inputs = links.at({sink.pos, sink.type}).first;
        const position port = path[path.size() - 2];
        if (std::find(inputs.begin(), inputs.end(), port) != inputs.end())
            throw std::runtime_error("multiple fanins share one physical input port at sink node " +
                                     std::to_string(edge.second));
        inputs.push_back(port);
    }
    if (largeWave.enabled) {
        tracks.validate();
        IfcnLargeWavePorts ports;
        std::optional<unsigned int> inputWave;
        for (const auto &[id, node] : nodes) {
            const int expected = largeWaveFanin(node.type);
            if (expected < 0) throw std::runtime_error("Unsupported 2DDWave gate type " + node.type);
            if (links.at({node.pos, node.type}).first.size() != static_cast<std::size_t>(expected))
                throw std::runtime_error("2DDWave node " + std::to_string(id) + " has the wrong number of input ports");
            largeWave.validatePosition(node.pos.first, node.pos.second);
            ports.add(id, node.type, node.name, links.at({node.pos, node.type}).second.empty(), primaryOutputs);
            if (node.type != "input") continue;
            const auto wave = node.pos.first + node.pos.second;
            if (largeWave.aligned && inputWave && *inputWave != wave)
                throw std::runtime_error("2DDWave inputs do not share a common launch wave");
            inputWave = wave;
        }
        for (int id : primaryOutputs.nodes()) {
            const auto node = nodes.find(id);
            if (node == nodes.end())
                throw std::runtime_error("IFCN primary output references unknown node " + std::to_string(id));
            if (node->second.type == "input")
                throw std::runtime_error("IFCN primary output cannot replace a driven input cell");
        }
        largeWave.validateCounts(nodes.size(), routes.size(), wireLength, ports);
        for (const int id : ports.passiveTerminals) {
            const auto &node = nodes.at(id);
            auto terminal = links.extract({node.pos, node.type});
            terminal.key().second = "output";
            links.insert(std::move(terminal));
        }
    }
    for (auto &entry : links) {
        auto &[inputs, outputs] = entry.second;
        std::sort(inputs.begin(), inputs.end());
        std::sort(outputs.begin(), outputs.end());
        outputs.erase(std::unique(outputs.begin(), outputs.end()), outputs.end());
    }
    return links;
}

} // namespace fcngraph
