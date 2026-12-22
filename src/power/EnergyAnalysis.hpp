#if !defined(HFUT_SIMON_QCAD_COHERENCE_ENERGY_HPP)
#define      HFUT_SIMON_QCAD_COHERENCE_ENERGY_HPP

#include <cstddef>
#include <memory>
#include <string>
#include <vector>
#include <map>
#include <tuple>
#include <utility>
#include <array>
#include <algorithm>
#include <cmath>
#include <cassert>
#include <limits>
#include <stdexcept>
#include <type_traits>
#include <iostream>

#include "simulation/Model.hpp"
#include "simulation/IO.hpp"
#include "simulation/Option.hpp"
#include "simulation/Util.hpp"
#include "simulation/Simulation.hpp"

namespace simon 
{
    namespace detail {
        // Avoid adding a spurious sample for integer ratios such as 3 ps / 0.1 fs.
        inline double energySampleRatio(double interval, double step) {
            const double ratio = interval / step;
            const double rounded = std::round(ratio);
            const double tolerance = 4 * std::numeric_limits<double>::epsilon() * ratio;
            return std::abs(ratio - rounded) <= tolerance ? rounded : ratio;
        }

        inline int energyPeriodSamples(double period, double step) {
            const double samples = std::ceil(energySampleRatio(period, step));
            if (!(samples >= 1 && samples <= std::numeric_limits<int>::max()))
                throw std::invalid_argument("Invalid sample count for energy period");
            return static_cast<int>(samples);
        }
    }

    template<typename Host>
        struct EnergyInputPolicy : public FCNInputPolicy<Host> {

            void initialize_input_generator(SimulationMode mode, std::size_t sample_n, const VectorTable &vector_table) {
                std::function<double(std::size_t, std::size_t)> generator;
                auto &self = static_cast<Host&>(*this);

                int number_samples_per_in_period = detail::energyPeriodSamples(self.eoption.input_period, self.eoption.time_step);
                int inputs_n = self.inputs.size();

                switch(mode) {
                    case SimulationMode::Exhaustive:
                        generator = [sample_n, inputs_n, number_samples_per_in_period](std::size_t i, std::size_t j) -> double {
                            assert(j>=0 && j < sample_n);

                            // Wide inputs can have periods beyond the range of an int.
                            // Scale in floating point without an overflowing shift or product.
                            const double period = std::ldexp(double(number_samples_per_in_period),
                                                             inputs_n - static_cast<int>(i));
                            const double omiga = std::fmod(double(j), period) / period * constants::TWO_PI;
                            double ret = (sin(omiga) >= 0) ? -1 : 1; 
                            //the above equation is the same as cos(omiga-pi/2) > 0, omiga is in the right side of y axis
                            return ret;
                        };
                        break;
                    case SimulationMode::Selective:
                        generator = [sample_n, &vector_table](std::size_t i, std::size_t j) -> double {
                            assert(j >= 0 && j < sample_n);
                            double vector_table_size_over_samples = static_cast<double>(vector_table.test_vectors.size())
                                / static_cast<double>(sample_n);
                            return vector_table(i, static_cast<std::size_t>(j*vector_table_size_over_samples));
                        };
                        break;
                };
                self.input_generator = generator;
            }
        };

    template<typename Host>
        struct ClockCOSPolicy  : public FCNClockPolicy<Host> {

            void initialize_clock_generator(SimulationMode mode, std::size_t sample_n,
                    const VectorTable &vector_table, const std::vector<std::string> &inames) {
                auto &self = static_cast<Host&>(*this);

                // The energy clock is periodic with ``clock_period`` and is independent
                // of whether the input source enumerates all combinations or replays a
                // supplied vector table.  Selective mode is required for fair, common
                // workload comparisons between layouts.
                (void) mode;
                (void) sample_n;
                (void) vector_table;
                (void) inames;

                const auto number_samples_per_period = detail::energyPeriodSamples(
                        self.eoption.clock_period, self.eoption.time_step);
                auto generator = [&option=self.eoption, number_samples_per_period](std::size_t i, std::size_t j) -> double {
                    double clock_prefactor = (option.high - option.low) * option.amplitude;
                    double clock_shift = (option.high + option.low) * 0.5; 

                    j = j + number_samples_per_period;
                    j = (j - i * (number_samples_per_period>>2)) % number_samples_per_period;

                    double tmp = clock_prefactor * (
                            std::cos(
                                constants::TWO_PI / static_cast<double>(number_samples_per_period) * j
                                + constants::PI * option.jitters[i] / 180.0
                                //- PI * static_cast<double>(i) / 2.0
                                )
                            ) + clock_shift + option.shift;

                    return std::clamp(tmp, option.low, option.high);
                };

                self.clock_generator = generator;
            }
        };

    template<typename Host>
        struct ClockRAMPPolicy  : public FCNClockPolicy<Host> {

            void initialize_clock_generator(SimulationMode mode, std::size_t sample_n,
                    const VectorTable &vector_table, const std::vector<std::string> &inames) {
                auto &self = static_cast<Host&>(*this);

                assert ( mode == SimulationMode::Exhaustive );
                (void) mode;
                (void) sample_n;
                (void) vector_table;
                (void) inames;

                const auto number_samples_per_period = detail::energyPeriodSamples(
                        self.eoption.clock_period, self.eoption.time_step);
                auto generator = [&option=self.eoption, number_samples_per_period](std::size_t i, std::size_t j) -> double {
                    double slope_factor = (option.high - option.low)/option.clock_slope*option.time_step; 

                    j = j + number_samples_per_period;
                    j = (j - i * (number_samples_per_period>>2)) % number_samples_per_period;

                    double tmp = 0;
                    if((int)(j) < (number_samples_per_period>>1))
                        tmp = option.low + slope_factor * (double)(j) + option.shift;
                    else {
                        j = j - (number_samples_per_period>>1);
                        tmp = option.high - slope_factor * (double)(j) + option.shift;
                    }
                    return std::clamp(tmp, option.low, option.high);
                };
                self.clock_generator = generator;
            }
        };

    template<typename Host>
        struct ClockGAUSSPolicy  : public FCNClockPolicy<Host> {

            void initialize_clock_generator(SimulationMode mode, std::size_t sample_n,
                    const VectorTable &vector_table, const std::vector<std::string> &inames) {
                auto &self = static_cast<Host&>(*this);
                assert ( mode == SimulationMode::Exhaustive );
                (void) mode;
                (void) sample_n;
                (void) vector_table;
                (void) inames;

                const auto number_samples_per_period = detail::energyPeriodSamples(
                        self.eoption.clock_period, self.eoption.time_step);
                auto generator = [&option=self.eoption, number_samples_per_period](std::size_t i, std::size_t j) -> double {
                    double sigma = option.clock_slope / (3.0 * option.time_step);

                    j = j + number_samples_per_period;
                    j = (j - i * (number_samples_per_period>>2)) % number_samples_per_period;

                    double tmp = 0;
                    if((int)(j) < (number_samples_per_period>>1)){
                        if((j == 0) || (j==1))
                            tmp = option.low + option.shift;
                        else tmp = option.high - (option.high - option.low) * exp(-0.5*(std::pow(((double)j)/sigma, 2))) + option.shift;
                    }
                    else {
                        j = j - (number_samples_per_period>>1);
                        if((j == 0) || (j==1))
                            tmp = option.high + option.shift;
                        else tmp = option.low + (option.high - option.low) * exp(-0.5*(std::pow(((double)j)/sigma, 2))) + option.shift;
                    }
                    return std::clamp(tmp, option.low, option.high);
                };
                self.clock_generator = generator;
            }
        };

    template<typename Host>
        struct EnergyAnalysisPolicy : public CoherenceEngine<Host> {
            EnergyAnalysisOption const &eoption;

            struct CycleIntegral {
                double bath = 0, clock = 0, io = 0, input = 0, output = 0;
            };

            struct ExtrinsicProperty : public CoherenceEngine<Host>::ExtrinsicProperty {
                double diss_bath = 0.0;
                double diss_clk = 0.0;
                double diss_io = 0.0;
                double diss_in = 0.0;
                double diss_out = 0.0;
                double Old_Gamma = 0.0;
                double Old_PEK_io = 0.0;
                double Old_PEK_in = 0.0;
                double Old_PEK_out = 0.0;
                std::vector<CycleIntegral> integrals;
            };

            explicit EnergyAnalysisPolicy(const EnergyAnalysisOption &option) : CoherenceEngine<Host>(option), eoption{option}
            {}

            void initialize_design(QCADesign &design) {
                remove_duplicate_cells(design);
                QCAEnginePolicy<Host>::initialize_design(design);

                // All phases share the physical time axis. Skip one startup period
                // and do not count a partial final interval as a whole cycle.
                samplesPerClock = detail::energyPeriodSamples(eoption.clock_period, eoption.time_step);
                const double completeCycles = std::floor(
                        detail::energySampleRatio(eoption.duration, eoption.time_step) / samplesPerClock);
                if (!(completeCycles >= 0 && completeCycles <= std::numeric_limits<int>::max()))
                    throw std::invalid_argument("Invalid number of energy cycles");
                measuredCycles = completeCycles > 1 ? static_cast<std::size_t>(completeCycles) - 1 : 0;
                for (auto &layer : design)
                    for (auto &cell : layer)
                        std::any_cast<ExtrinsicProperty&>(extrinsics(cell)).integrals.resize(measuredCycles);
            }

            using CoherenceEngine<Host>::lambda_x_next;
            using CoherenceEngine<Host>::lambda_y_next;
            using CoherenceEngine<Host>::lambda_z_next;


            void compute_current_iteration(std::size_t j, QCADesign &design, Result &result) const {
                (void)result;

                double PEK = 0;
                double lambda_x_    = 0;
                double lambda_y_    = 0;
                double lambda_z_    = 0;
                double lambda_x_new = 0;
                double lambda_y_new = 0;
                double lambda_z_new = 0;
                //int num_neighbours = 0;
                double t = eoption.time_step * static_cast<double>(j);
                const auto period = j / samplesPerClock;
                const bool measured = period > 0 && period <= measuredCycles;
                const bool endOfPeriod = (j + 1) % samplesPerClock == 0;
                double old_clock_value = 0;
                double old_PEK_io  = 0;
                double old_PEK_in  = 0;
                double old_PEK_out = 0;
                double PEK_in      = 0;
                double PEK_out     = 0;
                int cell_x         = 0;
                //int cell_y = 0;
                int cell_x_nb      = 0;
                double Pol_in      = 0;
                double Pol_out     = 0;

                auto &self = static_cast<const Host&>(*this);
                std::array<double, 4> clock_values{};
                for (std::size_t phase = 0; phase < clock_values.size(); ++phase) {
                    clock_values[phase] = self.clock_generator(phase, j);
                }
                auto clock_value_for_phase = [&](int phase) -> double {
                    if (phase >= 0 && phase < static_cast<int>(clock_values.size())) {
                        return clock_values[static_cast<std::size_t>(phase)];
                    }
                    return self.clock_generator(static_cast<std::size_t>(phase), j);
                };

                for(auto &layer : design) {
                    for(auto &cell : layer) {

                        if(function(cell) == FCNCellFunction::INPUT || function(cell) == FCNCellFunction::FIXED)
                            continue;

                        const int cell_phase = simon::timezone(cell);
                        const double clock_value = clock_value_for_phase(cell_phase);
                        PEK = 0;

                        //calculate the sum of neighboring polarizations
                        auto &vec_n = neighbours(cell);
                        auto &vec_k = kink_energies(cell);

                        //FST: determine PEK of left cells = in and out
                        cell_x  = x(cell);
                        //cell_y = cell.template get<field::y>();
                        PEK_in  = 0;
                        PEK_out = 0;
                        Pol_in  = 0;
                        Pol_out = 0;
                        std::size_t neighbour_size = vec_n.size();
                        for(std::size_t i=0; i<neighbour_size; ++i) {
                            QCACell *neighbour = vec_n[i];
                            const double neighbour_polarization = polarization(*neighbour);
                            const double kink_energy = vec_k[i];
                            const double kinked_polarization = kink_energy * neighbour_polarization;
                            PEK += kinked_polarization;

                            cell_x_nb = x(*neighbour);
                            if (cell_x_nb < cell_x) {
                                PEK_in += kinked_polarization;
                                Pol_in += neighbour_polarization;
                            }

                            if (cell_x_nb > cell_x) {
                                PEK_out += kinked_polarization;
                                Pol_out += neighbour_polarization;
                            }
                        }

                        //FST
                        old_clock_value  = Old_Gamma(cell);
                        Old_Gamma(cell)  = clock_value;
                        old_PEK_io       = Old_PEK_io(cell);
                        Old_PEK_io(cell) = PEK;

                        old_PEK_in        = Old_PEK_in(cell);
                        old_PEK_out       = Old_PEK_out(cell);
                        Old_PEK_in(cell)  = PEK_in;
                        Old_PEK_out(cell) = PEK_out;

                        lambda_x_ = lambda_x(cell);
                        lambda_y_ = lambda_y(cell);
                        lambda_z_ = lambda_z(cell);

                        lambda_x_new = lambda_x_next(t, PEK, clock_value, lambda_x_, lambda_y_, lambda_z_);
                        lambda_y_new = lambda_y_next(t, PEK, clock_value, lambda_x_, lambda_y_, lambda_z_);
                        lambda_z_new = lambda_z_next(t, PEK, clock_value, lambda_x_, lambda_y_, lambda_z_);

                        lambda_x(cell) = lambda_x_new;
                        lambda_y(cell) = lambda_y_new;
                        lambda_z(cell) = lambda_z_new;

                        polarization(cell) = lambda_z_new;

                        diss_bath(cell) = calculate_diss_bath(lambda_x_new, lambda_z_new, clock_value, PEK);
                        diss_clk(cell)  = calculate_diss_clk(lambda_x_new, clock_value, old_clock_value);
                        diss_io(cell)   = calculate_diss_io(lambda_z_, PEK, old_PEK_io);
                        diss_in(cell)   = calculate_diss_io(lambda_z_, PEK_in, old_PEK_in);
                        diss_out(cell)  = calculate_diss_io(lambda_z_, PEK_out, old_PEK_out);

                        // Always evolve the cell, including warmup and the trailing
                        // fraction. Integrate only complete, shared reporting windows.
                        if (!measured) continue;
                        auto &state = std::any_cast<ExtrinsicProperty&>(extrinsics(cell));
                        auto &integral = state.integrals[period - 1];
                        integral.bath += state.diss_bath;
                        integral.clock += state.diss_clk;
                        integral.io += state.diss_io;
                        integral.input += state.diss_in;
                        integral.output += state.diss_out;
                        if (endOfPeriod) {
                            const double dt = eoption.time_step;
                            integral.bath = integral.bath * dt / eoption.relaxation;
                            integral.clock *= dt;
                            integral.io *= dt;
                            integral.input *= dt;
                            integral.output *= dt;
                        }
                    }
                }
            }

            void after_iterations(const QCADesign &design, Result &result) const {
                using constants::QCHARGE;
                auto &summary = result.energy_analysis;
                summary = EnergyAnalysisSummary{};
                summary.available = true;
                summary.cycle_count = static_cast<int>(measuredCycles);
                summary.cycles.resize(measuredCycles);
                for (std::size_t i = 0; i < measuredCycles; ++i)
                    summary.cycles[i].cycle_index = static_cast<int>(i + 2);

                // The per-cell and per-cycle tables derive from the same integrals.
                for (const auto &layer : design) {
                    for (const auto &cell : layer) {
                        EnergyCellDissipation energy;
                        energy.name = name(cell);
                        energy.x = x(cell);
                        energy.y = y(cell);
                        energy.layer_index = layer_index(cell);
                        energy.clock = timezone(cell);
                        energy.function = function(cell);

                        const auto &integrals = std::any_cast<const ExtrinsicProperty&>(extrinsics(cell)).integrals;
                        for (std::size_t i = 0; i < measuredCycles; ++i) {
                            auto &cycle = summary.cycles[i];
                            const auto &integral = integrals[i];
                            const double bath = integral.bath / QCHARGE;
                            const double clock = integral.clock / QCHARGE;
                            const double io = integral.io / QCHARGE;
                            cycle.bath_eV += bath;
                            cycle.clock_eV += clock;
                            cycle.io_eV += io;
                            energy.bath_eV += bath;
                            energy.clock_eV += clock;
                            energy.io_eV += io;
                        }
                        energy.bath_clock_eV = energy.bath_eV + energy.clock_eV;
                        energy.error_eV = energy.bath_clock_eV + energy.io_eV;
                        summary.cells.push_back(std::move(energy));
                    }
                }

                for (auto &cycle : summary.cycles) {
                    cycle.bath_clock_eV = cycle.bath_eV + cycle.clock_eV;
                    cycle.error_eV = cycle.bath_clock_eV + cycle.io_eV;
                    summary.total_bath_eV += cycle.bath_eV;
                    summary.total_clock_eV += cycle.clock_eV;
                    summary.total_io_eV += cycle.io_eV;
                    summary.total_error_eV += cycle.error_eV;
                }
                summary.total_bath_clock_eV = summary.total_bath_eV + summary.total_clock_eV;
                if (measuredCycles) {
                    summary.average_bath_eV = summary.total_bath_eV / measuredCycles;
                    summary.average_clock_eV = summary.total_clock_eV / measuredCycles;
                    summary.average_io_eV = summary.total_io_eV / measuredCycles;
                    summary.average_error_eV = summary.total_error_eV / measuredCycles;
                    summary.average_bath_clock_eV = summary.total_bath_clock_eV / measuredCycles;
                }
            }

            private:
            std::size_t samplesPerClock = 0;
            std::size_t measuredCycles = 0;

            protected:
            using QCAEnginePolicy<Host>::kink_energies;
            using QCAEnginePolicy<Host>::neighbours;
            using CoherenceEngine<Host>::lambda_x;
            using CoherenceEngine<Host>::lambda_y;
            using CoherenceEngine<Host>::lambda_z;

            static long long cell_coordinate_key(double value) {
                return static_cast<long long>(std::llround(value * 1000.0));
            }

            static int function_priority(FCNCellFunction value) {
                switch (value) {
                    case FCNCellFunction::FIXED:
                        return 3;
                    case FCNCellFunction::INPUT:
                    case FCNCellFunction::OUTPUT:
                        return 2;
                    case FCNCellFunction::NORMAL:
                    default:
                        return 1;
                }
            }

            static void merge_duplicate_cell(QCACell &target, const QCACell &source) {
                if (function_priority(source.function) > function_priority(target.function)) {
                    target.function = source.function;
                    target.name = source.name;
                    target.polarization = source.polarization;
                    if (source.function == FCNCellFunction::FIXED)
                        target.dots = source.dots;
                    target.timezone = source.timezone;
                } else if (target.name.empty() && !source.name.empty()) {
                    target.name = source.name;
                }

                if (target.cellMode == QCACellMode::NORMAL && source.cellMode != QCACellMode::NORMAL) {
                    target.cellMode = source.cellMode;
                }
            }

            static void remove_duplicate_cells(QCADesign &design) {
                for (auto &layer : design) {
                    std::map<std::pair<long long, long long>, std::size_t> indexByPosition;
                    std::vector<QCACell> uniqueCells;
                    uniqueCells.reserve(layer.cells.size());

                    for (const auto &cell : layer.cells) {
                        const auto key = std::make_pair(cell_coordinate_key(cell.x), cell_coordinate_key(cell.y));
                        const auto [it, inserted] = indexByPosition.emplace(key, uniqueCells.size());
                        if (inserted) {
                            uniqueCells.push_back(cell);
                        } else {
                            merge_duplicate_cell(uniqueCells[it->second], cell);
                        }
                    }

                    layer.cells = std::move(uniqueCells);
                }
            }

            static inline double &diss_bath(QCACell &cell) {
                return std::any_cast<typename Host::ExtrinsicProperty>(&extrinsics(cell))->diss_bath;
            }
            static inline const double &diss_bath(const QCACell &cell) {
                return std::any_cast<typename Host::ExtrinsicProperty>(&extrinsics(cell))->diss_bath;
            }
            static inline double &diss_clk(QCACell &cell) {
                return std::any_cast<typename Host::ExtrinsicProperty>(&extrinsics(cell))->diss_clk;
            }
            static inline const double &diss_clk(const QCACell &cell) {
                return std::any_cast<typename Host::ExtrinsicProperty>(&extrinsics(cell))->diss_clk;
            }
            static inline double &diss_io(QCACell &cell) {
                return std::any_cast<typename Host::ExtrinsicProperty>(&extrinsics(cell))->diss_io;
            }
            static inline const double &diss_io(const QCACell &cell) {
                return std::any_cast<typename Host::ExtrinsicProperty>(&extrinsics(cell))->diss_io;
            }
            static inline double &diss_in(QCACell &cell) {
                return std::any_cast<typename Host::ExtrinsicProperty>(&extrinsics(cell))->diss_in;
            }
            static inline const double &diss_in(const QCACell &cell) {
                return std::any_cast<typename Host::ExtrinsicProperty>(&extrinsics(cell))->diss_in;
            }
            static inline double &diss_out(QCACell &cell) {
                return std::any_cast<typename Host::ExtrinsicProperty>(&extrinsics(cell))->diss_out;
            }
            static inline const double &diss_out(const QCACell &cell) {
                return std::any_cast<typename Host::ExtrinsicProperty>(&extrinsics(cell))->diss_out;
            }
            static inline double &Old_Gamma(QCACell &cell) {
                return std::any_cast<typename Host::ExtrinsicProperty>(&extrinsics(cell))->Old_Gamma;
            }
            static inline const double &Old_Gamma(const QCACell &cell) {
                return std::any_cast<typename Host::ExtrinsicProperty>(&extrinsics(cell))->Old_Gamma;
            }
            static inline double &Old_PEK_io(QCACell &cell) {
                return std::any_cast<typename Host::ExtrinsicProperty>(&extrinsics(cell))->Old_PEK_io;
            }
            static inline const double &Old_PEK_io(const QCACell &cell) {
                return std::any_cast<typename Host::ExtrinsicProperty>(&extrinsics(cell))->Old_PEK_io;
            }
            static inline double &Old_PEK_in(QCACell &cell) {
                return std::any_cast<typename Host::ExtrinsicProperty>(&extrinsics(cell))->Old_PEK_in;
            }
            static inline const double &Old_PEK_in(const QCACell &cell) {
                return std::any_cast<typename Host::ExtrinsicProperty>(&extrinsics(cell))->Old_PEK_in;
            }
            static inline double &Old_PEK_out(QCACell &cell) {
                return std::any_cast<typename Host::ExtrinsicProperty>(&extrinsics(cell))->Old_PEK_out;
            }
            static inline const double &Old_PEK_out(const QCACell &cell) {
                return std::any_cast<typename Host::ExtrinsicProperty>(&extrinsics(cell))->Old_PEK_out;
            }
            using CoherenceEngine<Host>::temp_ratio;

            double slope_x(double t, double PEK, double Gamma,
                    double lambda_x, double lambda_y, double lambda_z) const {
                (void)t;
                (void)lambda_z;

                double mag_noh = std::hypot(2.0*Gamma, PEK);
                double ret = (-2.0*Gamma / mag_noh * tanh(temp_ratio(PEK, Gamma, eoption.T)) - lambda_x)
                    / eoption.relaxation + (PEK * lambda_y * constants::over_hbar);
                return ret;
            }

            double slope_y(double t, double PEK, double Gamma,
                    double lambda_x, double lambda_y, double lambda_z) const {
                (void)t;

                double ret = constants::over_hbar * (PEK * lambda_x + 2.0 * Gamma * lambda_z) - lambda_y / eoption.relaxation;
                return ret;
            }

            double slope_z(double t, double PEK, double Gamma,
                    double lambda_x, double lambda_y, double lambda_z) const {
                (void)t;
                (void)lambda_x;

                double mag_noh = std::hypot(2.0*Gamma, PEK);
                double ret = -2.0 * Gamma * lambda_y * constants::over_hbar - (lambda_z - PEK/mag_noh*tanh(temp_ratio(PEK, Gamma, eoption.T))) / eoption.relaxation; 
                return ret;
            }

            friend class CoherenceEngine<Host>;//for lambda_x_next, lambda_y_next, lambda_z_next

            double calculate_diss_bath(double lambda_x, double lambda_z, double Gamma, double PEK) const{
                double mag_noh = std::hypot(2.0*Gamma, PEK);
                //double l_ss_x = -2.0 * Gamma / mag_noh * tanh(temp_ratio(PEK, Gamma, opt.T));
                //double l_ss_z = PEK / mag_noh * tanh(temp_ratio(PEK, Gamma, opt.T));
                //double ret = 0.5 * (-2.0*Gamma*(l_ss_x-lambda_x) + PEK*(l_ss_z-lambda_z));
                double ret = 0.5 * (2.0*Gamma*lambda_x - PEK*lambda_z + tanh(temp_ratio(PEK, Gamma, eoption.T)) * mag_noh);
                return ret;
            }

            double calculate_diss_clk(double lambda_x, double Gamma, double Old_Gamma) const{
                double ret = -1.0 * lambda_x * (Gamma - Old_Gamma) / eoption.time_step;
                return ret;
            }

            double calculate_diss_io(double lambda_z, double PEK, double Old_PEK) const{
                double ret = 0.5 * lambda_z * (PEK- Old_PEK) / eoption.time_step;
                return ret;
            }
        };

    //////////////////////////6. simulation driver definition//////////////////////////////////
    template<template<typename> class ClockPolicy>
        using EnergyAnalysisAlgorithm = SimulationDriver<EnergyAnalysisPolicy, ContinuousSamplingPolicy, EnergyInputPolicy, ClockPolicy>;
    using COSEnergyAnalysisAlgorithm = EnergyAnalysisAlgorithm<ClockCOSPolicy>;
    using RAMPEnergyAnalysisAlgorithm = EnergyAnalysisAlgorithm<ClockRAMPPolicy>;
    using GAUSSEnergyAnalysisAlgorithm = EnergyAnalysisAlgorithm<ClockGAUSSPolicy>;


}//namespace simon

#endif
