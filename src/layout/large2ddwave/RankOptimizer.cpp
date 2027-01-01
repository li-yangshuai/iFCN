// One-bend 2DDWave routing. Input is a seed DAG with input vertices first:
//   vertex_count input_count edge_count
//   x y                         (one line per vertex)
//   source target first_axis    (one line per arc, 0 = right, 1 = down)
// Without flags, the legacy planner also accepts a trial count and schedules.
// The sa objective uses optional schedules to initialize ports, then runs three CPU stages.
// Optional --area-slack N for balance allows 0..100% growth over the area winner.
// Output: packed (x,y) rows and a final row of first axes in input arc order.
#include "RankOptimizer.h"
#include "LegacySearch.h"
#include "ObjectiveSearch.h"
#include "ThreeStageSA.h"

#include <charconv>
#include <iostream>
#include <numeric>
#include <stdexcept>
#include <string>

#include "InitialPlanner.h"
#include "CudaRefinement.h"

namespace ifcn::large2ddwave {

Optimizer::Optimizer(std::istream &input, Objective mode, int areaSlack)
    : objective(mode), areaSlack(areaSlack)
{
    readSeed(input);
    buildPortGroups();
    readSchedules(input);
    initializeRanks();
    if (objective == Objective::Legacy) {
        multiplicity.resize(n * (n - 1) / 2);
        recount(false);
    } else {
        recountOpenSegments();
    }
}

void Optimizer::readSeed(std::istream &input)
{
    constexpr int maxVertices = 8255;
    if (!(input >> n >> inputs >> m) || n < 2 || n > maxVertices ||
        inputs < 1 || inputs >= n || m < 1 || m > 2 * n)
        throw std::runtime_error("expected 2..8255 vertices, inputs and arcs");

    nodes.resize(n);
    arcs.resize(m);
    state.axis.resize(m);
    for (auto &r : state.rank)
        r.resize(n);
    auto &x = state.rank[0];
    auto &y = state.rank[1];
    for (int v = 0; v < n; ++v) {
        if (!(input >> x[v] >> y[v]) || x[v] < 0 || y[v] < 0)
            throw std::runtime_error("invalid vertex coordinates at " + std::to_string(v));
    }
    for (int i = 0; i < m; ++i) {
        auto &edge = arcs[i];
        int &p = state.axis[i];
        if (!(input >> edge.source >> edge.target >> p) || edge.source < 0 ||
            edge.source >= n || edge.target < inputs || edge.target >= n || (p != 0 && p != 1))
            throw std::runtime_error("invalid endpoint or axis at arc " + std::to_string(i));
        int u = edge.source, v = edge.target;
        if (x[u] >= x[v] || y[u] >= y[v])
            throw std::runtime_error("seed arc must advance on both axes");
        for (int j : nodes[u].out)
            if (state.axis[j] == p || arcs[j].target == v)
                throw std::runtime_error("duplicate arc or occupied output port");
        for (int j : nodes[v].in)
            if (state.axis[j] == p)
                throw std::runtime_error("occupied input port");
        nodes[u].out.add(i);
        nodes[v].in.add(i);
        nodes[u].all.add(i);
        nodes[v].all.add(i);
    }
    for (int v = inputs; v < n; ++v)
        if (!nodes[v].in.count)
            throw std::runtime_error("non-input vertex has no incoming arc");
}

void Optimizer::buildPortGroups()
{
    // Port assignments are coupled through common source or common target.
    // Only complete components can switch axes while retaining valid ports.
    for (int i = 0; i < m; ++i) {
        if (arcs[i].group >= 0)
            continue;
        const int group = static_cast<int>(groups.size());
        groups.emplace_back();
        vector<int> stack{i};
        while (!stack.empty()) {
            int j = stack.back();
            stack.pop_back();
            auto &edge = arcs[j];
            if (edge.group >= 0)
                continue;
            edge.group = group;
            groups.back().push_back(j);
            for (int k : nodes[edge.target].in)
                if (k != j)
                    stack.push_back(k);
            for (int k : nodes[edge.source].out)
                if (k != j)
                    stack.push_back(k);
        }
    }
}

void Optimizer::readSchedules(std::istream &input)
{
    // A precomputed seed can be optimized on its own. The Verilog backend
    // also supplies topological orders for the initial track search.
    input >> std::ws;
    if (!input.eof()) {
        if (objective != Objective::Legacy && objective != Objective::Anneal)
            throw std::runtime_error("this objective expects a seed without trial schedules");
        int trials;
        if (!(input >> trials) || trials < 1 || trials > 240)
            throw std::runtime_error("invalid number of initial orders");
        for (const auto &coord : state.rank)
            if (*std::max_element(coord.begin(), coord.end()) >= n)
                throw std::runtime_error("initial seed outside track bounds");
        std::cerr << "Planning tracks from " << trials << " initial orders\n";
        InitialPlanner(inputs, arcs, nodes, state.axis).run(input, trials, state.rank, state.axis);
        input >> std::ws;
        if (!input.eof())
            throw std::runtime_error("unexpected trailing data");
    }
}

void Optimizer::initializeRanks()
{
    for (int a : {0, 1}) {
        auto &order = state.order[a];
        auto &rank = state.rank[a];
        order.resize(n);
        std::iota(order.begin(), order.end(), 0);
        std::stable_sort(order.begin(), order.end(), [&](int u, int v) {
            if (objective == Objective::Legacy && (u < inputs) != (v < inputs))
                return u < inputs;
            return rank[u] < rank[v];
        });
        int previous = -1;
        for (int v : order) {
            if (v >= inputs)
                continue;
            if (rank[v] == previous)
                throw std::runtime_error("input ranks must be distinct");
            previous = rank[v];
        }
        for (int j = 0; j < n; ++j)
            rank[order[j]] = j;
    }
    int j = n;
    for (int v : state.order[0]) {
        if (v >= inputs)
            continue;
        while (j > 0 && state.order[1][j - 1] >= inputs)
            --j;
        if (j == 0 || state.order[1][--j] != v)
            throw std::runtime_error("inputs must have opposite x and y orders");
    }
}

void Optimizer::run()
{
    if (objective == Objective::Legacy)
        optimizeLegacy();
    else if (objective == Objective::Anneal)
        optimizeAnnealing();
    else
        optimizeObjective();
}

void Optimizer::write(std::ostream &output) const
{
    for (int v = 0; v < n; ++v)
        output << location[0][v] << ' ' << location[1][v] << '\n';
    for (int i = 0; i < m; ++i)
        output << state.axis[i] << (i + 1 == m ? '\n' : ' ');
}

} // namespace ifcn::large2ddwave

int main(int argc, char **argv)
{
    using ifcn::large2ddwave::Objective;
    using ifcn::large2ddwave::Optimizer;

    try {
        Objective mode = Objective::Legacy;
        constexpr auto usage = "usage: ifcn_large_2ddwave [--objective initial|cross|area|balance|sa "
                               "[--area-slack 0..100]]";
        std::string name;
        int slack = 0;
        bool hasSlack = false;
        for (int i = 1; i < argc; i += 2) {
            if (i + 1 == argc)
                throw std::runtime_error(usage);
            const std::string flag = argv[i], value = argv[i + 1];
            if (flag == "--objective" && mode == Objective::Legacy) {
                name = value;
                if (name == "initial") mode = Objective::Initial;
                else if (name == "area") mode = Objective::Area;
                else if (name == "cross") mode = Objective::Cross;
                else if (name == "balance") mode = Objective::Balance;
                else if (name == "sa") mode = Objective::Anneal;
                else throw std::runtime_error(usage);
            } else if (flag == "--area-slack" && !hasSlack) {
                const auto end = value.data() + value.size();
                const auto parsed = std::from_chars(value.data(), end, slack);
                if (parsed.ec != std::errc{} || parsed.ptr != end || value.front() == '-' || slack > 100)
                    throw std::runtime_error("--area-slack must be an integer from 0 to 100");
                hasSlack = true;
            } else {
                throw std::runtime_error(usage);
            }
        }
        if (hasSlack && mode != Objective::Balance)
            throw std::runtime_error("--area-slack requires --objective balance");
#ifdef IFCN_LARGE_CUDA
        if (mode == Objective::Initial || mode == Objective::Legacy || mode == Objective::Anneal)
            throw std::runtime_error("CUDA refinement requires area, cross or balance");
#endif
        Optimizer optimizer(std::cin, mode, slack);
        optimizer.run();
        optimizer.write(std::cout);
        if (mode != Objective::Legacy && std::cout)
            std::cerr << "IFCN_OBJECTIVE " << name << '\n';
        return std::cout ? 0 : 1;
    } catch (const std::exception &error) {
        std::cerr << "2DDWave-LGD Large: " << error.what() << '\n';
        return 1;
    }
}
