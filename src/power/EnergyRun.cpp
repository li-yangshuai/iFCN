#include "EnergyRun.h"
#include <simulation/Option.hpp>
#include <algorithm>
#include <cmath>
#include <stdexcept>

EnergyRunInfo previewEnergyRun(const EnergySettings &settings, std::size_t cellCount)
{
    using Mode = EnergySettings::Mode;
    if (!std::isfinite(settings.clockPeriodPs) || settings.clockPeriodPs < 2 ||
        settings.clockPeriodPs > 100 || settings.cycles < 3 || settings.cycles > 128)
        throw std::invalid_argument("Invalid energy analysis period or cycle count");
    if (!std::isfinite(settings.temperatureK) || settings.temperatureK <= 0 ||
        !std::isfinite(settings.relaxationFs) || settings.relaxationFs <= 0)
        throw std::invalid_argument("Temperature and relaxation time must be finite and positive.");

    const simon::EnergyAnalysisOption defaults;
    EnergyRunInfo info;
    info.clockPeriod = settings.clockPeriodPs * 1e-12;
    info.temperatureK = settings.temperatureK;
    info.relaxationFs = settings.relaxationFs;
    info.duration = settings.cycles * info.clockPeriod;
    info.cellCount = cellCount;
    info.mode = settings.mode;
    // Keep the previous workload thresholds and environment overrides for
    // Automatic. An explicit UI choice applies only to this simulation.
    if (info.mode == Mode::Automatic) {
        const auto overrideMode = qgetenv("IFCN_ENERGY_MODE").toLower();
        const auto work = std::ceil(info.duration / defaults.time_step)
                        * std::max<std::size_t>(1, cellCount);
        if (overrideMode == "exact" || overrideMode == "accurate") info.mode = Mode::Accurate;
        else if (overrideMode == "fast" || work > 1e9) info.mode = Mode::Fast;
        else if (overrideMode == "balanced" || work > 1e8) info.mode = Mode::Balanced;
        else info.mode = Mode::Accurate;
    }
    info.timeStep = info.mode == Mode::Fast ? defaults.fast_time_step :
                    info.mode == Mode::Balanced ? 1e-16 : defaults.time_step;
    // Compare in attoseconds so an exact 0.2 fs input cannot round above the Fast step.
    if (info.relaxationFs * 1e3 <= info.timeStep * 1e18)
        throw std::invalid_argument("Relaxation time must exceed the selected energy time step.");
    info.sampleCount = static_cast<std::size_t>(std::ceil(info.duration / info.timeStep));
    return info;
}
