#include <simulation/Simulation.hpp>

#include <iostream>
#include <sstream>
#include <stdexcept>

namespace {

using namespace simon;
using Labels = std::vector<std::string>;

void require(bool condition, const char *message) {
    if (!condition) throw std::runtime_error(message);
}

template<typename Error = std::invalid_argument, typename Fn>
void require_rejection(Fn operation) {
    try {
        operation();
    } catch (const Error &) {
        return;
    }
    throw std::runtime_error("Expected the invalid simulation data to be rejected");
}

void check_sample_and_waveform_limits() {
    require(exhaustiveClockCycles(2, 8) == 8, "Incorrect exhaustive cycle count");
    for (const auto inputs : {16, 31, 64})
        require_rejection([&] { exhaustiveClockCycles(inputs, 12800); });
    require_rejection<std::runtime_error>([] { Result{}.write_text_file("empty-waveform.rst"); });
}

void check_fixed_cell_import() {
    QCALayer layer;
    detail::LayerObjectVisitor read(layer);
    QCADCellRawData raw;
    raw.num_dots = 4;
    raw.cell_dots.resize(4);
    raw.function = FCNCellFunction::FIXED;
    for (const int sign : {-1, 1}) {
        raw.label.psz = sign < 0 ? "-1.00" : "1.00";
        require(read(raw), "Could not read a legacy fixed cell");
        require(std::abs(calculate_cell_polarization(layer.cells.back()) - sign) < 1e-12,
                "Lost the fixed value of an older GUI layout");
    }
    // Explicit charges take precedence even if the label says the opposite.
    raw.cell_dots[1].charge = raw.cell_dots[3].charge = constants::QCHARGE;
    require(read(raw) && calculate_cell_polarization(layer.cells.back()) < -0.99,
            "A label overrode existing dot charges");
    raw.cell_dots[1].charge = raw.cell_dots[3].charge = 0.0;
    raw.function = FCNCellFunction::NORMAL;
    require(read(raw) && calculate_cell_polarization(layer.cells.back()) == 0,
            "Inferred a fixed value from a normal cell's label");
    raw.cell_dots.pop_back();
    require(!read(raw), "Accepted an incomplete QCA cell");
}

void check_optional_ports() {
    // Reproduce a partially drawn device layout in an assertions-enabled build.
    // The shared engine must be usable for energy analysis without I/O probes.
    QCABistableOption option;
    option.number_of_samples = 32;
    QCADesign design;
    auto &cells = design.layers.emplace_back().cells;
    auto &cell = cells.emplace_back();
    VectorTable table;
    for (const auto function : {FCNCellFunction::NORMAL, FCNCellFunction::INPUT,
                                FCNCellFunction::OUTPUT}) {
        cell.function = function;
        cell.name = "probe";
        Result result;
        BistableAlgorithm engine(option);
        engine.run(design, table, result, SimulationMode::Exhaustive);
        require(result.clocks.size() == 4 && result.clocks.front().data.size() == 32,
                "Incomplete clock data for a circuit with optional ports");
        require(result.inputs.size() == (function == FCNCellFunction::INPUT) &&
                result.outputs.size() == (function == FCNCellFunction::OUTPUT),
                "The simulator lost a probe or fabricated a missing port");
        if (result.outputs.empty())
            require_rejection<std::runtime_error>([&] { result.write_text_file("no-probe.rst"); });
    }
}

void check_input_mapping() {
    QCADesign design;
    auto &cells = design.layers.emplace_back().cells;
    for (const auto &label : {"A", "B", "C", "X", "Y"}) {
        auto &cell = cells.emplace_back();
        cell.name = label;
        cell.function = cells.size() <= 3 ? FCNCellFunction::INPUT : FCNCellFunction::OUTPUT;
    }
    VectorTable table;
    std::istringstream source(" C, A, B\r\n0,1,0\r\n1,0,0\r\n");
    require(parse_vector_table(source, table), "Valid vector table was rejected");
    QCABistableOption option;
    BistableAlgorithm engine(option);
    const auto selective = SimulationMode::Selective;
    engine.initialize_io(design, table, {}, {}, selective);
    require(table.names == Labels{"A", "B", "C"} && engine.inames == table.names,
            "Default input order must follow the design");
    require(table.test_vectors == std::vector<std::vector<int>>{{1, 0, 0}, {0, 0, 1}},
            "Input values did not follow the column labels");

    // Energy and benchmark CLIs provide their own order for both sides.
    engine.initialize_io(design, table, {"C", "A", "B"}, {"Y", "X"}, selective);
    require(engine.inputs[0] == &cells[2] && engine.outputs[0] == &cells[4] &&
            table.names == engine.inames && table(0, 1) == 1.0 && table(1, 0) == 1.0,
            "Explicit order must align port pointers, values and labels");
    engine.initialize_io(design, table, table.names, {}, selective);
    require(engine.onames == Labels{"X", "Y"} && table(0, 1) == 1.0,
            "Input-only order lost output labels or permuted the values twice");
    engine.initialize_io(design, table, {}, {"Y", "X"}, selective);
    require(engine.inames == Labels{"A", "B", "C"} && table(0, 0) == 1.0,
            "Output-only order lost the design input order");

    for (auto labels : {Labels{"A", "B"}, Labels{"A", "B", "Z"}, Labels{"A", "B", "B"},
                        Labels{"A", "", "C"}, Labels{"A", "B", "C", "D"}}) {
        VectorTable invalid(labels, {std::vector<int>(labels.size())});
        require_rejection([&] { engine.initialize_io(design, invalid, {}, {}, selective); });
    }
    require_rejection([&] { engine.initialize_io(design, table, {"A", "A", "C"}, {}, selective); });
    require_rejection([&] { engine.initialize_io(design, table, {}, {"Y", "Z"}, selective); });
    VectorTable empty;
    require_rejection([&] { engine.initialize_io(design, empty, {}, {}, selective); });
    engine.initialize_io(design, empty, {}, {}, SimulationMode::Exhaustive);
    require(engine.inputs.size() == 3 && engine.outputs.size() == 2,
            "Exhaustive initialization should not need a vector table");
    cells[2].name = "B";
    require_rejection([&] { engine.initialize_io(design, table, {}, {}, selective); });
}

void check_invalid_tables() {
    VectorTable table({"A", "B"}, {{0, 1}});
    for (auto text : {"A, A\n0,1\n", "A,\n0\n", "A,,B\n0,1,0\n", "A,B\n0,1,\n", "A,B\n1\n"}) {
        std::istringstream source(text);
        require(!parse_vector_table(source, table), "Accepted an invalid vector table");
        require(table.names == Labels{"A", "B"} && table(1, 0) == 1.0,
                "Failed parsing must preserve the previous table");
    }
    table.test_vectors.push_back({1});
    require_rejection([&] { table.reset_names_order({"B", "A"}); });
    require(table(1, 0) == 1.0, "Rejected table was partially reordered");
}

} // namespace

int main() {
    try {
        check_fixed_cell_import();
        check_optional_ports();
        check_input_mapping();
        check_invalid_tables();
        check_sample_and_waveform_limits();
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
