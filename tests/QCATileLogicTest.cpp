#include <simulation/Simulation.hpp>
#include "ui/items/QCATile.h"

#include <algorithm>
#include <iostream>
#include <stdexcept>
#include <string>

namespace {
using qca_tile::Kind;
using qca_tile::Site;
using simon::FCNCellFunction;

struct Tile {
    Kind kind;
    std::string name;
    int count;
    QVector<QPoint> inputs, outputs;
    std::string truth; // Binary input order, shared by all outputs.
};

const QPoint west(-2, 0), east(2, 0), north(0, -2), south(0, 2), center(0, 0);
const Tile tiles[] = {
    {Kind::Wire,   "Wire",   5, {west},               {east},               "01"},
    {Kind::Bend,   "Bend",   5, {west},               {south},              "01"},
    {Kind::Fork,   "Fork",   7, {west},               {east, south},        "01"},
    {Kind::Not,    "NOT",    8, {west},               {east},               "10"},
    {Kind::And,    "AND",    9, {west, south},        {east},               "0001"},
    {Kind::Or,     "OR",     9, {west, south},        {east},               "0111"},
    {Kind::Maj,    "MAJ",    9, {west, south, north}, {east},               "00010111"},
    {Kind::Input,  "Input",  3, {center},             {},                   ""},
    {Kind::Output, "Output", 3, {},                   {center},             ""},
    {Kind::Fan3,   "Fan3",   9, {west},               {east, north, south}, "01"},
};

void require(bool ok, const std::string &message)
{
    if (!ok) throw std::runtime_error(message);
}

void checkGeometry(const Tile &tile)
{
    const auto base = sites(tile.kind, 0, false, true);
    require(base.size() == tile.count, tile.name + " cell count");
    auto inputs = tile.inputs;
    auto outputs = tile.outputs;
    QVector<QPoint> occupied;
    const bool terminal = tile.kind == Kind::Input || tile.kind == Kind::Output;
    bool fixed = tile.kind == Kind::And || tile.kind == Kind::Or;
    for (const Site &site : base) {
        const auto p = site.offset;
        require(std::abs(p.x()) <= 2 && std::abs(p.y()) <= 2, tile.name + " outside tile");
        require(!occupied.contains(p), tile.name + " duplicate position");
        occupied.append(p);
        CellType expected = CellType::NormalCell;
        if (inputs.removeOne(p)) expected = CellType::InputCell;
        if (outputs.removeOne(p)) expected = CellType::OutputCell;
        if (fixed && p == north) {
            expected = tile.kind == Kind::And ? CellType::FixedCell_0 : CellType::FixedCell_1;
            fixed = false;
        }
        require(site.type == expected, tile.name + " incorrect cell type");
        if (terminal)
            require(p.y() == 0 && (tile.kind == Kind::Input ? p.x() >= 0 : p.x() <= 0),
                    tile.name + " incorrect terminal direction");
    }
    require(inputs.isEmpty() && outputs.isEmpty() && !fixed, tile.name + " missing port or bias");

    // Check the complete transformed shape against its own canonical geometry.
    const QPoint axes[] = {{1, 0}, {0, 1}, {-1, 0}, {0, -1}};
    for (int turn = 0; turn < 4; ++turn) {
        for (bool mirror : {false, true}) {
            for (bool pins : {false, true}) {
                const auto actual = sites(tile.kind, turn, mirror, pins);
                const auto label = tile.name + " turn=" + std::to_string(turn)
                    + " mirror=" + std::to_string(mirror) + " pins=" + std::to_string(pins);
                require(actual.size() == base.size(), label + " changed cell count");
                const qca_tile::Declaration decl{tile.kind, turn, mirror, pins};
                require(matches(decl, actual), label + " failed its own signature");
                auto partial = actual;
                partial.removeLast();
                require(!matches(decl, partial), label + " accepted a partial shape");
                const auto logic = describe(decl);
                require(logic.fanIn == (terminal ? int(tile.kind == Kind::Output) : tile.inputs.size()) &&
                        logic.fanOut == (terminal ? int(tile.kind == Kind::Input) : tile.outputs.size()),
                        label + " wrong pin counts");
                const auto detected = qca_tile::recognize(actual);
                if (!pins && (tile.kind == Kind::Maj || tile.kind == Kind::Fan3))
                    require(detected.label.isEmpty(), label + " ambiguous unmarked cross");
                else
                    require(detected.label == logic.label, label + " wrong recognition");
                if (pins && !terminal) {
                    for (const auto &pin : actual) {
                        const int bit = qca_tile::side(pin.offset);
                        if (pin.type == CellType::InputCell) require(logic.inputs & bit, label + " wrong input");
                        if (pin.type == CellType::OutputCell) require(logic.outputs & bit, label + " wrong output");
                    }
                }
                for (const auto &site : base) {
                    const QPoint point = axes[turn] * site.offset.x()
                        + axes[(turn + 1) % 4] * (mirror ? -site.offset.y() : site.offset.y());
                    auto type = site.type;
                    if (!pins && !terminal && (type == CellType::InputCell || type == CellType::OutputCell))
                        type = CellType::NormalCell;
                    require(std::any_of(actual.begin(), actual.end(), [&](const Site &other) {
                        return other.offset == point && other.type == type;
                    }), label + " incorrect transformed site");
                }
            }
        }
    }
}

simon::QCADesign designFor(const Tile &tile)
{
    simon::QCADesign design;
    auto &cells = design.layers.emplace_back().cells;
    for (const auto &site : sites(tile.kind, 0, false, true)) {
        auto &cell = cells.emplace_back();
        cell.x = (site.offset.x() + 2) * GRID_SIZE;
        cell.y = (site.offset.y() + 2) * GRID_SIZE;
        cell.timezone = 0;
        // Simon uses absolute dot positions in QCADesigner order.
        const QPoint corners[] = {{1, -1}, {1, 1}, {-1, 1}, {-1, -1}};
        for (std::size_t i = 0; i < cell.dots.size(); ++i) {
            cell.dots[i].x = cell.x + corners[i].x() * cell.width / 4;
            cell.dots[i].y = cell.y + corners[i].y() * cell.height / 4;
        }
        if (site.type == CellType::InputCell || site.type == CellType::OutputCell) {
            cell.function = site.type == CellType::InputCell ? FCNCellFunction::INPUT : FCNCellFunction::OUTPUT;
            cell.name = "pin" + std::to_string(cells.size());
        } else if (site.type == CellType::FixedCell_0 || site.type == CellType::FixedCell_1) {
            cell.function = FCNCellFunction::FIXED;
            simon::update_cell_polarization(cell, site.type == CellType::FixedCell_0 ? -1.0 : 1.0);
        }
    }
    return design;
}

template<class Algorithm, class Options>
void checkTruth(const Tile &tile, const std::string &engine, Options options)
{
    auto design = designFor(tile);
    simon::Result result;
    simon::VectorTable vectors;
    Algorithm algorithm(options);
    algorithm.run(design, vectors, result, simon::SimulationMode::Exhaustive);

    const auto label = tile.name + " " + engine;
    require(result.inputs.size() == std::size_t(tile.inputs.size()) &&
            result.outputs.size() == std::size_t(tile.outputs.size()), label + " missing probes");
    std::string seen(tile.truth.size(), '?');
    const auto &clock = result.clocks.at(0).data;
    for (std::size_t i = 0; i < clock.size(); ++i) {
        // The polarization can legitimately relax toward zero outside hold.
        if (clock[i] > options.low) continue;
        std::size_t word = 0;
        for (const auto &input : result.inputs)
            word = 2 * word + (input.data.at(i) > 0);
        const char expected = tile.truth.at(word);
        for (const auto &output : result.outputs) {
            const double value = output.data.at(i);
            if (!(expected == '1' ? value > 0.5 : value < -0.5))
                throw std::runtime_error(label + " input " + std::to_string(word)
                    + " expected " + expected + " got " + std::to_string(value));
        }
        seen[word] = expected;
    }
    require(seen == tile.truth, label + " incomplete input coverage");
}
} // namespace

int main()
try {
    simon::QCACoherenceOption coherence;
    coherence.duration = 4e-12; // At least 2500 integration steps per input word.
    for (const auto &tile : tiles) {
        checkGeometry(tile);
        if (tile.truth.empty()) continue; // Standalone terminals have only one port.
        checkTruth<simon::BistableAlgorithm>(tile, "bistable", simon::QCABistableOption{});
        checkTruth<simon::CoherenceAlgorithm>(tile, "coherence", coherence);
    }
    std::cout << "QCA tile geometry and truth tables passed.\n";
    return 0;
} catch (const std::exception &error) {
    std::cerr << error.what() << '\n';
    return 1;
}
