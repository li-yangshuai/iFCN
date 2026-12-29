// Matched-input wall-clock timings for trial packing alone.
// The same Proposal instances feed both CPU reference implementations and CUDA.
#define main giant_solver_main
#include "solve.cpp"
#undef main
#include <omp.h>

int main(int argc, char **argv) {
    if (argc != 2)
        return 2;
    string name = argv[1];
    ifstream f("inputs/" + name + "/seed.txt"), bin("work/" + name + ".bin", ios::binary);
    f.exceptions(ios::badbit | ios::failbit);
    bin.exceptions(ios::badbit | ios::failbit);
    f >> n >> q >> m;
    if (n < 2 || n > 1000000 || q < 1 || q >= n || m < 1 || m > 2 * n)
        throw logic_error("input size");
    int x, y;
    for (int i = 0; i < n; ++i)
        f >> x >> y;
    vector<Axes> seeds(4);
    for (auto &seed : seeds)
        for (auto &o : seed) {
            o.resize(n);
            bin.read((char *)o.data(), n * sizeof(int));
            vector<bool> seen(n);
            for (int v : o) {
                if (v < 0 || v >= n || seen[v])
                    throw logic_error("invalid permutation");
                seen[v] = true;
            }
        }
    nodes.resize(n);
    arcs.resize(m);
    degree.assign(n, 0);
    component.assign(m, -1);
    Ports orig(m);
    for (int i = 0; i < m; ++i) {
        int u, v, d;
        f >> u >> v >> d;
        if (u < 0 || u >= n || v < q || v >= n || (d != 0 && d != 1))
            throw logic_error("arc");
        arcs[i] = {u, v};
        orig[i] = d;
        nodes[u].add(i);
        nodes[v].add(i);
        --degree[u];
        ++degree[v];
    }
    for (int k = 0; k < m; k++)
        if (component[k] < 0) {
            vector<int> stack{k};
            component[k] = k;
            while (!stack.empty()) {
                int i = stack.back();
                stack.pop_back();
                auto [u, v] = arcs[i];
                for (int a : {u, v})
                    for (int j : nodes[a])
                        if (component[j] < 0 && (arcs[j].u == u || arcs[j].v == v)) {
                            component[j] = k;
                            stack.push_back(j);
                        }
            }
        }
    constexpr int variants = 16, B = 4 * variants;
    omp_set_dynamic(0);
    omp_set_num_threads(8);
    vector<int> slots(size_t(B) * 8 * n);
    vector<Proposal> s(B);
#pragma omp parallel for schedule(dynamic)
    for (int k = 0; k < B; ++k) {
        s[k].data = slots.data() + size_t(k) * 8 * n;
        s[k].init(seeds[k / variants], orig, k % variants);
    }
    vector<ll> ref(3 * B), score(3 * B);
    auto cpu = [&](int threads, int count) {
// Allocate the working wall once per thread inside the timing window.
#pragma omp parallel num_threads(threads) if (threads > 1)
        {
            if (omp_get_num_threads() != threads)
                abort();
            Engine e;
#pragma omp for schedule(dynamic, 1)
            for (int k = 0; k < count; k++) {
                const auto t = e.pack(s[k]);
                score[3 * k] = t.w;
                score[3 * k + 1] = t.h;
                score[3 * k + 2] = t.L;
            }
        }
    };
    auto gpu = [&] {
        if (trial_gpu(n, q, B, degree.data(), slots.data(), score.data()))
            throw logic_error("CUDA failure");
    };
    // Exclude context creation and PTX JIT. Every measured call includes
    // GPU allocation, initialization, both transfers and cudaFree.
    gpu();
    ref = score;
    cpu(1, 1);
    cpu(8, 8);
    array<array<double, 3>, 3> times;
    for (int rep = 0; rep < 3; ++rep) {
        // Rotate timing order to sample all three positions for each method.
        for (int j = 0; j < 3; ++j) {
            const int method = (j + rep) % 3;
            fill(score.begin(), score.end(), -1);
            auto start = Clock::now();
            if (method == 2)
                gpu();
            else
                cpu(method == 0 ? 1 : 8, B);
            times[method][rep] = elapsed(start);
            if (score != ref)
                throw logic_error("CPU/CUDA trial mismatch");
        }
    }
    auto median = [](array<double, 3> a) {
        sort(a.begin(), a.end());
        return a[1];
    };
    double c1 = median(times[0]), c8 = median(times[1]), g = median(times[2]);
    cout << name << ',' << n << ',' << B << ",3,64," << fixed << setprecision(9) << c1 << ',' << c8
         << ',' << g << ',' << c1 / g << ',' << c8 / g;
    for (auto &row : times)
        for (auto t : row)
            cout << ',' << t;
    cout << '\n';
}
