#include "QCATile.h"

#include "mapping/mapping.h"
#include <array>
#include <QHash>

namespace qca_tile
{
namespace
{
using fcngraph::position;
using Ports = std::vector<position>;

// Coarse positions are unsigned. Use the center of a virtual 3 x 3 board
// so the same mapping code as automatic layouts can see all four neighbors.
constexpr position center{1, 1}, west{0, 1}, east{2, 1}, north{1, 0}, south{1, 2};

QVector<Site> mapped(const char *kind, const Ports &inputs, const Ports &outputs)
{
    fcngraph::NodeLinkMap links{{{center, kind}, {inputs, outputs}}};
    fcngraph::Mapping mapping;
    mapping.node_mapping(links);
    const bool terminal =
        !mapping.nodecell_list.at("input").empty() || !mapping.nodecell_list.at("output").empty();
    auto isEnd = [](QPoint offset, const Ports &ports) {
        for (const auto &port : ports) {
            if (offset == QPoint(int(port.first) - 1, int(port.second) - 1) * 2)
                return true;
        }
        return false;
    };

    QVector<Site> result;
    for (const auto &[bucket, cells] : mapping.nodecell_list) {
        for (const auto &pos : cells) {
            // Tile (1,1) occupies cells [5,9] in each dimension.
            const QPoint offset(int(pos.first) - 7, int(pos.second) - 7);
            CellType type = CellType::NormalCell;
            if (bucket == "fix0")
                type = CellType::FixedCell_0;
            else if (bucket == "fix1")
                type = CellType::FixedCell_1;
            else if (bucket == "input" || (!terminal && isEnd(offset, inputs)))
                type = CellType::InputCell;
            else if (bucket == "output" || (!terminal && isEnd(offset, outputs)))
                type = CellType::OutputCell;
            result.append({offset, type});
        }
    }
    return result;
}
} // namespace

QVector<Site> sites(Kind kind, int turns, bool mirror, bool pins)
{
    // Cache the canonical shapes, including the intentional gaps in NOT.
    static const std::array<QVector<Site>, 10> shapes{mapped("wire", {west}, {east}),
                                                      mapped("wire", {west}, {south}),
                                                      mapped("fanout", {west}, {east, south}),
                                                      mapped("not", {west}, {east}),
                                                      mapped("and", {west, south}, {east}),
                                                      mapped("or", {west, south}, {east}),
                                                      mapped("maj", {west, south, north}, {east}),
                                                      mapped("input", {}, {east}),
                                                      mapped("output", {west}, {}),
                                                      mapped("fanout", {west}, {east, north, south})};
    const auto index = static_cast<std::size_t>(kind);
    if (index >= shapes.size())
        return {};
    auto result = shapes[index];
    const int rotations = (turns % 4 + 4) % 4;
    const bool keepPins = pins || kind == Kind::Input || kind == Kind::Output;
    for (auto &site : result) {
        if (!keepPins && (site.type == CellType::InputCell || site.type == CellType::OutputCell))
            site.type = CellType::NormalCell;
        if (mirror)
            site.offset.ry() *= -1;
        for (int i = 0; i < rotations; ++i)
            site.offset = QPoint(-site.offset.y(), site.offset.x());
    }
    return result;
}
int side(QPoint direction)
{
    if (direction.x() && !direction.y()) return direction.x() < 0 ? West : East;
    if (direction.y() && !direction.x()) return direction.y() < 0 ? North : South;
    return 0;
}

Logic describe(const Declaration &tile)
{
    static const QString names[] = {"WIRE", "TURN", "FANOUT", "INV", "AND", "OR", "MAJ", "IN", "OUT", "FANOUT"};
    const auto pins = sites(tile.kind, tile.turns, tile.mirror, true);
    if (pins.isEmpty()) return {};
    Logic result;
    result.label = names[int(tile.kind)];
    for (const auto &pin : pins) {
        if (pin.offset.manhattanLength() != 2) continue;
        if (pin.type == CellType::InputCell || tile.kind == Kind::Output)
            result.inputs |= side(pin.offset);
        if (pin.type == CellType::OutputCell || tile.kind == Kind::Input)
            result.outputs |= side(pin.offset);
    }
    result.fanIn = qPopulationCount(unsigned(result.inputs));
    result.fanOut = qPopulationCount(unsigned(result.outputs));
    return result;
}

namespace {
QByteArray shapeKey(const QVector<Site> &geometry)
{
    QByteArray shape(25, 0);
    for (const auto &site : geometry) {
        const QPoint p = site.offset + QPoint(2, 2);
        if (unsigned(p.x()) >= 5 || unsigned(p.y()) >= 5) return {};
        const int index = p.y() * 5 + p.x();
        if (shape.at(index)) return {};
        shape[index] = char(int(site.type) + 1);
    }
    return shape;
}
}

bool matches(const Declaration &tile, const QVector<Site> &geometry)
{
    const auto expected = sites(tile.kind, tile.turns, tile.mirror, tile.pins);
    return !expected.isEmpty() && expected.size() == geometry.size() &&
           shapeKey(expected) == shapeKey(geometry);
}

Logic recognize(const QVector<Site> &geometry)
{
    // Only infer what all matching rotations, mirrors and pin modes agree on.
    static const auto known = [] {
        QHash<QByteArray, Logic> shapes;
        for (int k = 0; k <= int(Kind::Fan3); ++k)
            for (int r = 0; r < 4; ++r)
                for (bool mirror : {false, true})
                    for (bool pins : {false, true}) {
                        const auto key = shapeKey(sites(Kind(k), r, mirror, pins));
                        const auto logic = describe({Kind(k), r, mirror, pins});
                        auto i = shapes.find(key);
                        if (i == shapes.end()) {
                            shapes.insert(key, logic);
                        } else if (i->label != logic.label || i->fanIn != logic.fanIn ||
                                   i->fanOut != logic.fanOut) {
                            *i = {}; // A bare four-way junction can be MAJ or FANOUT.
                        } else {
                            i->undirected |= (i->inputs ^ logic.inputs) | (i->outputs ^ logic.outputs);
                            i->inputs &= logic.inputs;
                            i->outputs &= logic.outputs;
                        }
                    }
        return shapes;
    }();
    return known.value(shapeKey(geometry));
}
} // namespace qca_tile
