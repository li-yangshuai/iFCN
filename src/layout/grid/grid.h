#pragma once
#include <cstdint>
#include <utility>
#include <functional>
#include "patterns.h"
#include "gridCell.h"
// #include "circuitGraph.h"
#include <unordered_map>
#include <random>
#include <unordered_set>
#include <map>
#include <queue>
#include <cmath>
#include <algorithm>
#include <vector>
#include <set>
#include <iostream>
#include <stack>

namespace fcngraph{

using position = std::pair<unsigned int, unsigned int>;

struct PositionHash {
    size_t operator()(const position& pos) const noexcept {
        // Mix the packed coordinates before bucket selection. On a 512²
        // board x ^ (y << 1) gives just 1024 distinct keys for 262144 cells.
        std::uint64_t key = (std::uint64_t(pos.first) << 32) | pos.second;
        key = (key ^ (key >> 30)) * 0xbf58476d1ce4e5b9ULL;
        key = (key ^ (key >> 27)) * 0x94d049bb133111ebULL;
        return static_cast<size_t>(key ^ (key >> 31));
    }
};

class Astar;
class Individual;
// class CircuitGraph;

class GridChessboard{

public:
    friend class Astar; 
    friend class Individual;
    // friend class CircuitGraph;

    GridChessboard(CLOCK_SCHEME  _clockType, position _northWest = {0,0}, position _southEast = {1024,1024} ): 
        chessboard_nw(_northWest),
        chessboard_se(_southEast),
        patternData(nullptr), 
        patternWidth(0), 
        patternHeight(0),
        clockScheme(nullptr)
    {
        set_clockType(_clockType);
    }

    // Equivalent to constructing a board and immediately calling
    // setPatternOffset, but materializes cells and routing directions once.
    GridChessboard(CLOCK_SCHEME scheme, position northWest, position southEast, position offset);

    GridChessboard(){}

    
    // 选择时钟方案
    void set_clockType(CLOCK_SCHEME  _clockType);

    // Select which periodic copy of the fixed clock pattern is aligned with
    // coordinate (0, 0).  Offsets are normalized by the active pattern size.
    // Updating the alignment refreshes both fixed-routing directions and the
    // phases stored in the board cells while preserving cell occupancy.
    void setPatternOffset(unsigned int x, unsigned int y);

    position getPatternOffset() const noexcept {
        return patternOffset;
    }

    inline position randomPosition(){
        std::random_device rd;
        std::mt19937 gen(rd());
        std::uniform_int_distribution<> disX(chessboard_nw.first, chessboard_se.first);
        std::uniform_int_distribution<> disY(chessboard_nw.second, chessboard_se.second);
        return {static_cast<unsigned int>(disX(gen)), static_cast<unsigned int>(disY(gen))};
    }

    std::unordered_map<position, GridCell, PositionHash>& getGridMap() {
        return gridMap;
    }

    uint8_t getCoorPos_Phase(unsigned int x, unsigned int y) const {
       return getPatternAt(x,y).value;
    }
    std::unordered_map<position, GridCell, PositionHash> gridMap; 

public:
    /***************************规律时钟方案*************************/
    // 放置节点的方法,(x,y)表示的是要放置的位置
    inline bool is_placeNode(const position& pos) {
        auto& cell = gridMap[pos];
        return cell.can_put_node();
    }

    inline void placeNode(const position& pos){
        auto& cell = gridMap[pos];
        cell.put_node();
    }

    // 删除节点的方法
    inline void removeNode(const position& pos) {
        auto& cell = gridMap[pos];
        cell.remove_node();
    }

    inline bool is_addWire(const position& pos) const {
        // Probing an unoccupied tile during A* must not materialize a cell.
        const auto cell = gridMap.find(pos);
        return cell == gridMap.end() || cell->second.can_put_wire();
    }

    inline void addWire(const position& pos) {
        auto& cell = gridMap[pos];
        cell.put_wire();
    }

    // 删除线的方法
    inline void removeWire(const position& pos){
        auto& cell = gridMap[pos];
        return cell.remove_wire();
    }   

    // 重置
    inline void reset(){
        for(auto &v: gridMap){
            v.second.reset();
        }
    }
    /***************************规律时钟方案*************************/

public:
    /***************************不规则时钟方案**********************/
    inline void addNodeCell(const position& pos){
        GridCell cell;
        cell.put_node();
        if(gridMap.find(pos) == gridMap.end()){
            gridMap[pos] = cell;
        }
    }

    inline void addWireCell(const position& pos){
        GridCell cell;
        cell.put_wire();
        if(gridMap.find(pos) == gridMap.end()){
            gridMap[pos] = cell;
        }
    }

    inline void removeNodeCell(const position& pos){
        if(gridMap.find(pos) != gridMap.end()){
            gridMap.erase(pos);
        }
    }

    //因为可以放置两根线，所以需要判断是否还有线
    inline void removeWireCell(const position& pos){
        if(gridMap.find(pos) != gridMap.end()){
            GridCell& cell = gridMap[pos];
            cell.remove_wire();
            if(cell.get_current_weight() == 0){
                gridMap.erase(pos);
            }
        }
    }

    inline bool is_placeWire(const position& pos){
        if(gridMap.find(pos) == gridMap.end()){
            return true;
        }
        return gridMap[pos].can_put_wire();
    }

    /***************************不规则时钟方案***********************/

    //根据坐标获取可通行区域的坐标,用于初始化容器directionMap
    std::vector<position> getPosssibleDirection(const position& pos, bool regularClockScheme = true);
    
private:
    //获取时钟方案可以布线的方向
    inline const Pattern& getPatternAt(unsigned int x, unsigned int y) const {
        const auto width = static_cast<unsigned int>(patternWidth);
        const auto height = static_cast<unsigned int>(patternHeight);
        const unsigned int patternX = (x % width + patternOffset.first) % width;
        const unsigned int patternY = (y % height + patternOffset.second) % height;
        return patternData[patternY * patternWidth + patternX];
    }

    void selectClockPattern(CLOCK_SCHEME scheme);
    void rebuildFixedClockGrid(bool resetOccupancy);



    //根据时钟方案，从私有成员gridMap中获取当前坐标的所有可布线区域
    inline std::vector<position> getDirectionsForPosition(const position& pos) const {
        auto result = directionMap.find(pos);
        return (result != directionMap.end()) ? result->second : std::vector<position>{};
    }

private:

    //chessborad 定位坐标：左上角和右下角
    position chessboard_nw, chessboard_se;
    std::unique_ptr<ClockScheme> clockScheme; //时钟设定
    int patternWidth{0}, patternHeight{0};     //该时钟类型的宽、高
    const Pattern* patternData{nullptr};       //获取pattern时钟方案的的数据
    position patternOffset{0, 0};
    //当前位置坐标和下一步可以布线的坐标集合
    std::unordered_map<position, std::vector<position>, PositionHash> directionMap;





};


};
