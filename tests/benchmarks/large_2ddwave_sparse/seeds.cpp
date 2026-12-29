// Store ALAP, adaptive low, adaptive high and opposed orders, in that order.
#include "sparse/SparseSearch.h"

#include <fstream>
#include <iostream>

using namespace ifcn::topowave::sparse;

int main(int argc, char **argv) try
{
    if (argc != 3)
        return 2;
    std::ifstream input(argv[1]);
    const Circuit graph = readSeed(input);
    // Rank * H^2 + k * depth can exceed int64 on a million-node DAG.
    const auto orders = ifcn::topowave::waveOrders<__int128_t>(graph.n, graph.inputs, graph.arcs);
    std::ofstream out(argv[2], std::ios::binary);
    out.exceptions(std::ios::failbit | std::ios::badbit);
    auto write = [&](const auto &axes) {
        for (const auto &axis : axes)
            out.write(reinterpret_cast<const char *>(axis.data()), graph.n * sizeof(int));
    };
    write(graph.initial);
    for (const auto &axes : orders)
        write(axes);
    return 0;
}
catch (const std::exception &e)
{
    std::cerr << "seeds: " << e.what() << '\n';
    return 1;
}
