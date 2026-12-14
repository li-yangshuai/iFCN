#pragma once

#include "layout/grid/grid.h"
#include <functional>
#include <map>
#include <vector>

namespace fcngraph {
class Parse;

// A routed chromosome for the initial GA population. The regular validator
// remains authoritative, including for shared trunks and physical crossings.
struct ClockTrackSeed {
    position size{}, offset{};
    std::map<unsigned, position> nodes;
    std::map<std::pair<unsigned, unsigned>, std::vector<position>> routes;
};

ClockTrackSeed makeClockTrackSeed(Parse& parse, CLOCK_SCHEME scheme, unsigned trials,
                                  const std::function<bool()>& stop);
}
