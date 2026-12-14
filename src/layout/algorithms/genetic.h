#pragma once
#include <cstdint>

#include "individual.h"
#include <random>
#include "layout/grid/grid.h"
#include <functional>
#include <utility>

namespace fcngraph{

class GeneticAlgorithm{

public:
    GeneticAlgorithm(Parse &_parse, GridChessboard &_chessboard, Astar &_astar,
    uint64_t _generationSize, uint64_t _populationSize, 
    double _crossoverRate, double _mutationRate):
        parse(_parse), 
        chessboard(_chessboard), 
        astar(_astar),
        generationSize(_generationSize),
        populationSize(_populationSize),
        crossoverRate(_crossoverRate),
        mutationRate(_mutationRate)
    {
        genSize = parse.getEffectiveNodes().size();
        populations.reserve(populationSize);
        best_individuals.reserve(generationSize);
    }

    
    uint64_t getRandomNumber(uint64_t m, uint64_t n);
    void crossover(Individual &parent1, Individual &parent2);
    void mutate(Individual &individual);

    void reserve_the_best();
    void select_next_generation();
    void evolve_next_generation();
    bool gaRun();

    //print node_pos
    auto getNodePos() const {
        return  best_individuals.back().nodeindex_pos;
    }

    auto getRoutes() const {
        return best_individuals.back().routes;
    }

    auto getCrossPos() {
        best_individuals.back().caculate_crossover_value();
        return best_individuals.back().cross_nodes_pos;
    }

    
    void printLaTex(CLOCK_SCHEME  _clockType, position _northWest, position _southEast, 
        std::map<unsigned int, position> nodeIndex_pos, std::map<std::pair<unsigned int, unsigned int>, 
        std::vector<position>> routes, std::vector<position> cross_nodes,
        const std::map<position, int> &phaseMap = {});
    

    std::vector<Individual> populations;       //种群
    std::vector<Individual> best_individuals;  //一代产生一个最优

    //回调函数
    void setFitnessCallback(const std::function<void(double)> &callback);
    void setStopCallback(std::function<bool()> callback) { stopCallback = std::move(callback); }
    // Called for every evaluated individual, including partial routes.
    // Copy any data to retain before the next individual reuses the board.
    void setEvaluationCallback(std::function<void(Individual&)> callback) {
        evaluationCallback = std::move(callback);
    }
    void setInitialPlacement(const std::map<unsigned int, position>& placement,
                             const Individual::Routes& routes = {}) {
        initialPlacement = placement;
        initialRoutes = routes;
    }


private:
    Parse &parse;
    GridChessboard &chessboard;
    Astar &astar;
    uint64_t generationSize;
    uint64_t populationSize;
    double crossoverRate;
    double mutationRate;
    uint64_t genSize;

    //回调打印的信息用；
    std::function<void(double)> fitnessCallback;
    std::function<bool()> stopCallback;
    std::function<void(Individual&)> evaluationCallback;
    std::map<unsigned int, position> initialPlacement;
    Individual::Routes initialRoutes;
    bool shouldStop() const { return stopCallback && stopCallback(); }
    void reserveEvaluatedBest(std::size_t count);

};

};
