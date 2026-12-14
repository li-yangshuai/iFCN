#include "grid.h"

namespace fcngraph{

GridChessboard::GridChessboard(CLOCK_SCHEME scheme, position northWest, position southEast, position offset)
    : chessboard_nw(northWest), chessboard_se(southEast)
{
    selectClockPattern(scheme);
    setPatternOffset(offset.first, offset.second);
}

void GridChessboard::selectClockPattern(CLOCK_SCHEME scheme) {
    clockScheme = ClockSchemeFactory::createClockScheme(scheme);
    patternData = clockScheme->getPattern(patternWidth, patternHeight);
}

void GridChessboard::set_clockType(CLOCK_SCHEME scheme) {
    selectClockPattern(scheme);
    patternOffset.first %= static_cast<unsigned int>(patternWidth);
    patternOffset.second %= static_cast<unsigned int>(patternHeight);
    rebuildFixedClockGrid(true);
}

void GridChessboard::setPatternOffset(unsigned int x, unsigned int y) {
    if (patternData == nullptr || patternWidth <= 0 || patternHeight <= 0) {
        throw std::logic_error("A fixed clock scheme must be selected before setting its pattern offset");
    }
    patternOffset = {
        x % static_cast<unsigned int>(patternWidth),
        y % static_cast<unsigned int>(patternHeight)
    };
    rebuildFixedClockGrid(false);
}

void GridChessboard::rebuildFixedClockGrid(bool resetOccupancy) {
    directionMap.clear();
    if (chessboard_nw.first >= chessboard_se.first || chessboard_nw.second >= chessboard_se.second) return;
    const auto cells = std::uint64_t(chessboard_se.first - chessboard_nw.first)
                     * (chessboard_se.second - chessboard_nw.second);
    if (cells > gridMap.max_size() || cells > directionMap.max_size())
        throw std::length_error("Fixed clock grid is too large");
    directionMap.reserve(cells);
    gridMap.reserve(cells);
    for (unsigned x = chessboard_nw.first; x < chessboard_se.first; ++x) {
        for (unsigned y = chessboard_nw.second; y < chessboard_se.second; ++y) {
            const position pos{x, y};
            directionMap.emplace(pos, getPosssibleDirection(pos));
            auto& cell = gridMap[pos];
            if (resetOccupancy) {
                // Existing three-argument callers expect unset stored phases.
                cell = GridCell();
            } else {
                cell.setPhase(getPatternAt(x, y).value);
            }
        }
    }
}



std::vector<position> GridChessboard::getPosssibleDirection(const position& pos, bool regularClockScheme)  {
    unsigned int x = pos.first, y = pos.second;
    static const std::vector<Direction> allDirections{
        Direction::LEFT, Direction::RIGHT, Direction::UP, Direction::DOWN};
    const auto& vecDir = regularClockScheme ? getPatternAt(x, y).directions : allDirections;

    std::vector<position> wirePossiblePos;
    wirePossiblePos.reserve(vecDir.size());
    for (auto dir : vecDir) {
        unsigned int target_x = x, target_y = y;
        switch (dir) {
            case Direction::UP:
                if (y == 0)
                    continue;
                target_y = y - 1;
                break;
            case Direction::DOWN:
                target_y = y + 1;
                break;
            case Direction::LEFT:
                if (x == 0)
                    continue;
                target_x = x - 1;
                break;
            case Direction::RIGHT:
                target_x = x + 1;
                break;
        }
        if(regularClockScheme){
            // Board bounds are half open: [northWest, southEast).  The fixed
            // grid is initialized with the same convention in
            // rebuildFixedClockGrid(), so a target on either south/east limit
            // must never be exposed to the router.
            if(target_x < chessboard_nw.first || target_x >= chessboard_se.first ||
               target_y < chessboard_nw.second || target_y >= chessboard_se.second)
                continue;
        }
        wirePossiblePos.push_back({target_x, target_y});
    }
    return wirePossiblePos;
}


};
