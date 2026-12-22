#include "QCATile.h"

#include "mapping/mapping.h"
#include <array>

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
} // namespace qca_tile
