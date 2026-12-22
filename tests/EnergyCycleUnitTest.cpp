#include <power/EnergyAnalysis.hpp>
#include <array>
#include <cmath>
#include <iostream>
#include <stdexcept>

namespace {
using namespace simon;
using Algorithm = COSEnergyAnalysisAlgorithm;

void require(bool ok, const char *message) {
    if (!ok) throw std::runtime_error(message);
}

void near(double actual, double expected) {
    require(std::isfinite(actual) && std::abs(actual - expected) < 1e-13 * std::max(1.0, std::abs(expected)),
            "Integrated energy differs from the sum over the expected samples");
}

void checkFixedCellMerge() {
    QCADesign design;
    auto &cells = design.layers.emplace_back().cells;
    cells.resize(2);
    cells[1].function = FCNCellFunction::FIXED;
    update_cell_polarization(cells[1], -1.0);
    EnergyAnalysisOption options;
    Algorithm algorithm(options);
    algorithm.initialize_sample_size();
    algorithm.initialize_design(design);
    require(cells.size() == 1 && cells.front().function == FCNCellFunction::FIXED,
            "Duplicate site lost its fixed cell");
    near(cells.front().polarization, -1.0);
}

// Four isolated cells let us inject the same constant rate or distinct pulses
// on either side of a cycle boundary, independently of the clock waveform.
void checkWindows(double steps, unsigned measured, bool pulses) {
    constexpr unsigned period = 8;
    EnergyAnalysisOption options;
    options.time_step = 1e-16;
    options.clock_period = period * options.time_step;
    options.duration = steps * options.time_step;
    Algorithm algorithm(options);
    QCADesign design;
    auto &cells = design.layers.emplace_back().cells;
    for (int phase = 0; phase < 4; ++phase) {
        auto &cell = cells.emplace_back();
        cell.x = 1000 * phase;
        cell.timezone = phase;
    }
    algorithm.initialize_sample_size();
    algorithm.initialize_design(design);
    algorithm.clock_generator = [pulses](std::size_t phase, std::size_t sample) {
        double value = 2e-22;
        if (pulses && (sample % period == 0 || sample % period == period - 1))
            value += 1e-24 * (phase + 1) * (sample + 1);
        return value;
    };

    Result result;
    std::vector<double> expectedBath(measured), expectedClock(measured);
    std::array<double, 4> cellBath{}, cellClock{};
    double constantRate = 0;
    for (std::size_t j = 0; j < algorithm.number_of_samples; ++j) {
        for (auto &cell : cells)
            std::any_cast<Algorithm::ExtrinsicProperty&>(cell.extrinsics).lambda_x = 0;
        algorithm.compute_current_iteration(j, design, result);
        for (const auto &cell : cells) {
            const auto &state = std::any_cast<const Algorithm::ExtrinsicProperty&>(cell.extrinsics);
            if (j == 0 && cell.timezone == 0) constantRate = state.diss_bath;
            if (!pulses) require(state.diss_bath == constantRate, "Expected a constant bath rate");
            for (unsigned i = 0; i < measured; ++i) {
                if (j < (i + 1) * period || j >= (i + 2) * period) continue;
                const auto bath = state.diss_bath * options.time_step / options.relaxation / constants::QCHARGE;
                const auto clock = state.diss_clk * options.time_step / constants::QCHARGE;
                expectedBath[i] += bath;
                expectedClock[i] += clock;
                cellBath[cell.timezone] += bath;
                cellClock[cell.timezone] += clock;
            }
        }
    }
    algorithm.after_iterations(design, result);
    const auto &summary = result.energy_analysis;
    require(summary.available && summary.cycle_count == int(measured) && summary.cycles.size() == measured,
            "Startup or a partial last period changed the cycle count");
    require(summary.cells.size() == 4 && constantRate > 0, "Missing test cells or empty fixture");
    double totalBath = 0, totalClock = 0;
    for (unsigned i = 0; i < measured; ++i) {
        const auto &cycle = summary.cycles[i];
        require(cycle.cycle_index == int(i + 2), "First measured period should be cycle 2");
        near(cycle.bath_eV, expectedBath[i]);
        near(cycle.clock_eV, expectedClock[i]);
        near(cycle.error_eV, expectedBath[i] + expectedClock[i]);
        totalBath += expectedBath[i];
        totalClock += expectedClock[i];
    }
    for (const auto &cell : summary.cells) {
        near(cell.bath_eV, cellBath.at(cell.clock));
        near(cell.clock_eV, cellClock.at(cell.clock));
    }
    near(summary.total_bath_eV, totalBath);
    near(summary.total_clock_eV, totalClock);
    near(summary.average_bath_eV, measured ? totalBath / measured : 0);
    near(summary.average_clock_eV, measured ? totalClock / measured : 0);
}
}

int main() {
    try {
        checkFixedCellMerge();
        require(simon::detail::energyPeriodSamples(3e-12, 1e-16) == 30000,
                "Floating-point rounding inserted a clock sample");
        require(simon::detail::energyPeriodSamples(8.25e-16, 1e-16) == 9,
                "Non-integral period no longer matches the clock generator");
        checkWindows(64, 7, false); // All four phases contribute through the last sample.
        checkWindows(24, 2, true);
        checkWindows(27, 2, true);  // Partial tail after two complete reporting periods.
        checkWindows(23.75, 1, true); // ceil(duration / dt) alone would count an extra period.
        checkWindows(15, 0, true);
        checkWindows(8, 0, true);
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
