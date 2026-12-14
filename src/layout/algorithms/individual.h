#pragma once
#include <cstdint>
#include "layout/grid/grid.h"
#include "parsing/parse.h"
#include "astar.h"
#include "phaseSolver.h"
#include "combinationalValidation.h"

namespace fcngraph {

template<typename T>
bool is_unique(std::vector<T> const& vec) {
    auto tmp = vec;
    std::sort(tmp.begin(), tmp.end());
    auto it = std::unique(tmp.begin(), tmp.end());
    return it == tmp.end();
}

class Individual {
public:
    using Routes = std::map<std::pair<unsigned, unsigned>, std::vector<position>>;

    Individual(Parse &_parse, GridChessboard &_chessboard, Astar &_astar) : 
        parse(_parse), 
        chessboard(_chessboard), 
        astar(_astar),
        fitness(.0), 
        is_placed(false),
        is_routed(false), 
        is_synced(false)
    {
        randomlyPlaceNodes();
    }

    Individual(Parse &_parse, GridChessboard &_chessboard, Astar &_astar, std::map<unsigned int, position> _nodeindex_pos) : 
        parse(_parse), 
        chessboard(_chessboard), 
        astar(_astar),
        fitness(.0), 
        is_placed(false),
        is_routed(false), 
        is_synced(false)
    {
        nodeindex_pos = _nodeindex_pos;
    }

    Individual(const Individual&) = default;

    Individual& operator=(const Individual& other) {
        if (this != &other) {
            fitness = other.fitness;
            is_placed = other.is_placed;
            is_routed = other.is_routed;
            is_synced = other.is_synced;
            nodeindex_pos = other.nodeindex_pos;
            layerRoutesLength = other.layerRoutesLength;
            routes = other.routes;
            layer_length = other.layer_length;
            cross_nodes_pos = other.cross_nodes_pos;
            validation_error = other.validation_error;
            metrics = other.metrics;
        }
        return *this;
    }

    bool operator<(const Individual &rhs) const noexcept {
        return this->fitness < rhs.fitness; 
    }


    inline long double getfitness() const noexcept {
        return fitness;
    }

    // 重新放置节点，刷新容器
    inline void newPlacement(std::map<unsigned int, position> _nodeindex_pos) {
        reset();
        assert(!_nodeindex_pos.empty());
        nodeindex_pos = _nodeindex_pos;
        for(auto&v : nodeindex_pos){
            chessboard.placeNode(v.second);
        }
    }

    inline auto& getNodeindex_pos() {
        return nodeindex_pos;
    }

    inline auto& getRoutes() {
        return routes;
    }

    inline bool isPr_synced(){
        return is_synced;
    }

   

public: 

    void randomlyPlaceNodes();
    void sameLevelRouting(); 
    void diffLevelRouting();
    
    void reset() {
        infoReset();
        nodeindex_pos.clear();
    }

    void infoReset(){
        fitness = .0;
        is_placed = false;
        is_routed = false;
        is_synced = false;
        chessboard.reset();
        astar.reset();
        routes.clear();
        layer_length.clear();
        layerRoutesLength.clear();
        cross_nodes_pos.clear();
        validation_error.clear();
        metrics = {};
    }
    
    void add_placement_value_to();
    bool validPlacement(bool requireLaunchDiagonal = false) const;
    void add_routing_value_to(const Routes* seed = nullptr);
    void add_synchronization_value_to();
    void add_area_value_to();
    void caculate_crossover_value();
    void computeFitness(const Routes* seed = nullptr);
    bool validateLayout();
    void mutateNodes(std::size_t count);
    bool placeClockReachableNodes(std::size_t variation = 0);


    bool is_placed;
    bool is_routed;
    bool is_synced;
    long double fitness;
    std::map<unsigned int, position> nodeindex_pos; 
    std::vector<unsigned int> layer_length;
    Routes routes;

    std::vector<position> cross_nodes_pos;
    std::string validation_error;
    CombinationalLayoutMetrics metrics;
private:
    bool findUnusedPosition(const std::set<position>& used, position& result,
                            bool primaryInput, std::int64_t launchDiagonal) const;
    std::int64_t primaryInputDiagonal() const;
    Parse &parse;
    GridChessboard &chessboard;
    Astar &astar;

    std::multimap<uint8_t, unsigned int> layerRoutesLength;

};

}
