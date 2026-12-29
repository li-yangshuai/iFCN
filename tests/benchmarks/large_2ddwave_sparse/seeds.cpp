#include <bits/stdc++.h>
using namespace std;
struct Arc {
    int source, target;
};
using Axes = array<vector<int>, 2>;
#include "WaveOrders64.h"
int main(int argc, char **argv) {
    if (argc != 3)
        return 2;
    ifstream f(argv[1]);
    f.exceptions(ios::badbit | ios::failbit);
    int n, p, m;
    f >> n >> p >> m;
    Axes initial;
    for (auto &a : initial)
        a.assign(n, -1);
    for (int v = 0; v < n; ++v)
        for (auto &a : initial) {
            int x;
            f >> x;
            a.at(x) = v;
        }
    vector<Arc> arcs(m);
    for (auto &a : arcs) {
        int d;
        f >> a.source >> a.target >> d;
    }
    auto orders = waveOrders(n, p, arcs);
    orders.insert(orders.begin(), move(initial));
    ofstream out(argv[2], ios::binary);
    out.exceptions(ios::failbit | ios::badbit);
    for (auto &s : orders)
        for (auto &a : s) {
            if (int(a.size()) != n || *min_element(a.begin(), a.end()) < 0)
                throw logic_error("invalid order");
            out.write((char *)a.data(), n * sizeof(int));
        }
}
