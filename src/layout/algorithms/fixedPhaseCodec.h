#pragma once

#include <layout/algorithms/phase_codec.h>
#include <layout/grid/grid.h>
#include <optional>

namespace fcngraph::phase_codec {

// The stored period starts at the cropped layout origin, even for a layout
// smaller than one period. Check the actual phases before replacing them.
inline std::optional<std::string> encodeFixedClockTemplate(
    const std::map<PhaseCoord, int> &phases, CLOCK_SCHEME scheme, int phaseCount,
    PhaseCoord patternOffset, PhaseCoord origin = {})
{
    const bool threePhaseWave = phaseCount == 3 && scheme == CLOCK_SCHEME::TDD;
    if (phases.empty() || (phaseCount != 4 && !threePhaseWave))
        return std::nullopt;

    const GridChessboard board(scheme, {0, 0}, {0, 0}, patternOffset);
    const auto period = static_cast<unsigned int>(phaseCount);
    const auto shift = patternOffset.first % period + patternOffset.second % period;
    PhaseMatrix matrix(period, std::vector<int>(period));
    for (unsigned int row = 0; row < period; ++row) {
        for (unsigned int col = 0; col < period; ++col) {
            const auto x = origin.first % period + col;
            const auto y = origin.second % period + row;
            matrix[row][col] = threePhaseWave
                ? static_cast<int>((x + y + shift) % period)
                : board.getCoorPos_Phase(x, y) - 1;
        }
    }
    for (const auto &[coord, phase] : phases) {
        if (coord.first < origin.first || coord.second < origin.second ||
            matrix[(coord.second - origin.second) % period][(coord.first - origin.first) % period] != phase)
            return std::nullopt;
    }

    const std::string size = std::to_string(phaseCount);
    return "#phase codec: phase_count=" + size + ", block_size=" + size +
           ", encoding=periodic_hex_2bit_row_major\ntile(0,0):0x" +
           encodeMatrixToPackedHex(matrix, phaseCount, phaseCount) + ";\n";
}

} // namespace fcngraph::phase_codec
