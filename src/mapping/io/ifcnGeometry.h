#pragma once

#include <algorithm>
#include <charconv>
#include <cctype>
#include <limits>
#include <map>
#include <stdexcept>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

#include <mapping/io/ifcnPrimaryOutputs.h>

namespace fcngraph {

// Read an entire record, including separators. Searching for coordinate pairs
// silently skips malformed tiles, and a .* regex over a long route can exhaust
// the stack. Use the same scanner for the CLI tools and the Qt importer.
class IfcnGeometryLine
{
public:
    explicit IfcnGeometryLine(std::string_view line) : text_(line) {}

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

// Both CLI tools must reject inconsistent geometry before deriving the local
// ports used by the cell mapper. Crossings between wires are checked later by
// the layer-aware mapper. A route may never traverse an occupied gate tile.
inline NodeLinkMap ifcnNodeLinks(
    const std::map<int, IfcnObservationNode> &nodes,
    const std::map<std::pair<int, int>, std::vector<position>> &routes)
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
        if (path.front() != source.pos || path.back() != sink.pos)
            reject("endpoints do not match its nodes");
        for (std::size_t i = 1; i < path.size(); ++i) {
            const auto [x, y] = path[i - 1];
            const auto [u, v] = path[i];
            if ((x > u ? x - u : u - x) + (y > v ? y - v : v - y) != 1)
                reject("contains a non-adjacent step");
            if (i + 1 < path.size() && occupied.count(path[i]))
                reject("crosses a logic node");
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
    for (auto &entry : links) {
        auto &[inputs, outputs] = entry.second;
        std::sort(inputs.begin(), inputs.end());
        std::sort(outputs.begin(), outputs.end());
        outputs.erase(std::unique(outputs.begin(), outputs.end()), outputs.end());
    }
    return links;
}

} // namespace fcngraph
