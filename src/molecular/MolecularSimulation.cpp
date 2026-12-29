#include "MolecularSimulation.h"

#include <QCryptographicHash>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>

#include <algorithm>
#include <array>
#include <cmath>
#include <iterator>
#include <limits>
#include <map>
#include <stdexcept>
#include <tuple>
#include <utility>
#include <vector>

namespace mol
{
namespace
{

constexpr int period = 28;
constexpr double tolerance = 5e-6;
constexpr double mixing = 0.4;
constexpr int iterationLimit = 4000;
constexpr int extraIterations = 1000;

[[noreturn]] void fail(const QString &message)
{
    throw std::runtime_error(message.toStdString());
}

QByteArray verified(const QDir &dir, const QString &name, const QByteArray &sha256)
{
    QFile file(dir.filePath(name));
    if (!QFileInfo(file).isFile() || !file.open(QIODevice::ReadOnly))
        fail("Cannot read DB17 file " + file.fileName() +
             ". Select the SCERPA root or its 17.ideal_zwitterionic directory.");
    QByteArray data = file.read(8192); // Each verified file is smaller than 4 KiB, including CRLF.
    if (file.error() != QFileDevice::NoError)
        fail("Cannot read DB17 file " + file.fileName() + ": " + file.errorString());
    data.replace("\r\n", "\n");
    if (!file.atEnd() || QCryptographicHash::hash(data, QCryptographicHash::Sha256).toHex() != sha256)
        fail("Unexpected SHA-256 for " + file.fileName() + ". Select the verified SCERPA DB17 model.");
    return data;
}

// Only this specific DB17 geometry and transfer function support the reduction
// below. ck1 is identically zero and ck3 has charges (q, 1-q, -1, 0).
class Transfer
{
    std::array<double, 100> levels{};

public:
    explicit Transfer(const QString &path)
    {
        if (path.trimmed().isEmpty())
            fail("Select a SCERPA directory for the DB17 molecular model.");
        QDir dir(path);
        if (dir.exists("Database/17.ideal_zwitterionic"))
            dir = QDir(dir.filePath("Database/17.ideal_zwitterionic"));
        verified(dir, "info.txt", "d40b51ecf06f40a577b2f1c059ce7bc31ddb8c4b74611aa106fd312973f7bee3");
        verified(dir, "ck1.txt", "5350253209ced4b42662bbf3bbaf4cafccaacab8d3860959b8c5396863228656");
        const auto high =
            verified(dir, "ck3.txt", "68b379b38d9d05e3a1d704048a914c7682b5c14341de6b79fb358def9f21dead");

        // SCERPA first resamples onto 100 uniform voltages in [-2, 2].
        std::map<double, double> samples;
        for (const auto &line : high.split('\n')) {
            if (line.trimmed().isEmpty())
                continue;
            const auto fields = line.simplified().split(' ');
            bool vok = false, qok = false;
            const double v = fields.value(0).toDouble(&vok), q = fields.value(1).toDouble(&qok);
            if (!vok || !qok)
                fail("Invalid DB17 transfer table in ck3.txt.");
            samples.emplace(v, q);
        }
        for (size_t i = 0; i < levels.size(); ++i) {
            const double v = -2.0 + i * (4.0 / 99.0);
            const auto hi = samples.upper_bound(v);
            if (hi == samples.end() || hi == samples.begin())
                fail("Incomplete DB17 transfer table.");
            const auto lo = std::prev(hi);
            levels[i] = lo->second + (v - lo->first) * ((hi->second - lo->second) / (hi->first - lo->first));
        }
    }

    double centered(double v) const
    {
        const double u = std::clamp((v + 2.0) * 0.25, 0.0, 1.0) * 99.0;
        const int i = std::min(int(u), 98);
        return levels[i] + (u - i) * (levels[i + 1] - levels[i]) - 0.5;
    }
};

struct Plan {
    int count, steps;
    QMap<QString, int> delays;
};

Plan validate(const Design &design, const Simulation &config)
{
    if (config.load < 0)
        fail("The DB17 output load must be nonnegative.");
    if (config.holdStep < 1 || config.holdStep > period)
        fail("Select a DB17 hold step from 1 to 28.");
    if (config.words.isEmpty())
        fail("Supply at least one DB17 input vector.");
    const auto drc = check(design);
    if (!drc.errors.isEmpty())
        fail(drc.errors.join("\n"));
    if (drc.outputs.isEmpty())
        fail("DB17 requires a paired output probe.");
    QStringList names = config.inputs, expected = drc.inputs;
    names.sort();
    expected.sort();
    if (names != expected)
        fail("DB17 input names must match the layout, each exactly once.");
    if (!drc.latency.isEmpty() && !config.latency.isEmpty() && drc.latency != config.latency)
        fail("The requested DB17 latency differs from the SIM(7) path delays.");
    const auto delays = config.latency.isEmpty() ? drc.latency : config.latency;
    int drain = 0;
    for (const auto &name : drc.outputs) {
        const int delay = delays.value(name, -1);
        if (delay < 0)
            fail("Missing or negative DB17 latency for output " + name + ".");
        drain = std::max(drain, delay);
    }
    if (delays.size() != drc.outputs.size())
        fail("DB17 latency contains an unknown output.");
    const qint64 steps = (qint64(config.words.size()) + drain) * period;
    if (steps > std::numeric_limits<int>::max())
        fail("Too many DB17 steps. Reduce the vectors or output delays.");

    // Budget the triangular FP64 matrix, per-input fields, working arrays,
    // geometry and both output lanes before constructing any load extensions.
    quint64 count = 0;
    for (const auto &s : design.sites) {
        if (s.role == Role::Active)
            count += 2;
        if (s.role == Role::Output)
            count += 2ULL * config.load;
    }
    if (!count)
        fail("DB17 requires active molecular sites.");
    constexpr double mib = 1024.0 * 1024.0;
    constexpr int budget = 512;
    const double bytes = double(count) * (4.0 * (count - 1) + 8.0 * names.size() + 256.0) +
                         128.0 * design.sites.size() + 17.0 * steps * drc.outputs.size();
    if (bytes > budget * mib)
        fail(QString("DB17 needs about %1 MiB for %2 active molecules and %3 steps (CPU limit %4 MiB). "
                     "Use a smaller layout, load or vector set.")
                 .arg(std::ceil(bytes / mib), 0, 'f', 0)
                 .arg(count)
                 .arg(steps)
                 .arg(budget));

    for (const auto &word : config.words)
        if (word.size() != names.size() ||
            std::any_of(word.begin(), word.end(), [](QChar c) { return c != '0' && c != '1'; }))
            fail(QString("Each DB17 input vector must contain %1 binary digits.").arg(names.size()));
    return {int(count), int(steps), delays};
}

class Monitor
{
    const Progress &callback;
    const int total;
    QElapsedTimer timer;

public:
    Monitor(const Progress &progress, int steps) : callback(progress), total(steps) { timer.start(); }
    void update(int done, bool force = false)
    {
        if (!callback || (!force && timer.elapsed() < 30))
            return;
        if (!callback(done, total))
            fail("DB17 simulation cancelled.");
        timer.restart();
    }
};

struct Position {
    double y, z; // Angstroms in the SCERPA importQLL frame
};
struct Molecule {
    Position pos;
    int phase;
};
struct Driver {
    Position pos;
    int input; // -1 and -2 are C0 and C1
    double sign;
    bool rotated;
};
struct Geometry {
    std::vector<Molecule> active;
    std::vector<Driver> drivers;
    QMap<QString, QVector<int>> taps;
};

Geometry geometry(const Design &design, const Simulation &config)
{
    Geometry g;
    using Key = std::pair<qint64, qint64>;
    std::map<Key, int> occupied;
    QMap<QString, int> inputs;
    for (int i = 0; i < config.inputs.size(); ++i)
        inputs.insert(config.inputs[i], i);
    auto addPair = [&](Key p, int phase) {
        for (double dz : {10., 0.})
            g.active.push_back({{20. * p.second, 20. * p.first + dz}, phase});
    };
    for (const auto &s : design.sites) {
        const Key p(s.pos.x(), s.pos.y());
        const bool active = s.role == Role::Active;
        if (!occupied.emplace(p, active ? int(g.active.size()) : -1).second)
            fail("Overlapping DB17 sites.");
        if (active) {
            if (s.phase < 0 || s.phase >= 4 || s.angle != 0)
                fail("DB17 requires unrotated sites in phases 0 to 3.");
            addPair(p, s.phase);
        } else if (s.role == Role::Input || s.role == Role::Constant) {
            if (s.angle != 0 && s.angle != 180)
                fail("DB17 supports only 0 or 180 degree drivers: " + s.name);
            int input = inputs.value(s.name, -3);
            if (s.role == Role::Constant)
                input = s.name == "C0" ? -1 : s.name == "C1" ? -2 : -3;
            if (input == -3)
                fail("Unknown DB17 driver " + s.name + ".");
            // Driver order is left to right, opposite to active pairs.
            g.drivers.push_back({{20. * p.second, 20. * p.first}, input, -1., s.angle == 180});
            g.drivers.push_back({{20. * p.second, 20. * p.first + 10.}, input, 1., s.angle == 180});
        } else if (s.role != Role::Output)
            fail("Unknown molecular site type.");
    }

    for (const auto &s : design.sites) {
        if (s.role != Role::Output)
            continue;
        int dx = 0, dy = 0;
        switch (s.angle) {
        case 0:
            dx = 1;
            break;
        case 90:
            dy = 1;
            break;
        case 180:
            dx = -1;
            break;
        case 270:
            dy = -1;
            break;
        default:
            fail("Invalid DB17 output direction for " + s.name + ".");
        }
        const qint64 x = s.pos.x(), y = s.pos.y();
        const auto edge = occupied.find({x - dx, y - dy});
        if (edge == occupied.end() || edge->second < 0 || g.active[edge->second].phase != 3)
            fail("DB17 probe " + s.name + " must face a phase-3 active site.");
        auto &lanes = g.taps[s.name];
        lanes.append(edge->second);
        for (int i = 0; i < config.load; ++i) {
            const Key p(x + i * dx, y + i * dy);
            // At offset zero the load occupies its own probe marker.
            if (i && !occupied.emplace(p, -1).second)
                fail(QString("DB17 load for %1 overlaps a site at (%2, %3).")
                         .arg(s.name)
                         .arg(p.first)
                         .arg(p.second));
            addPair(p, 0);
        }
    }
    for (auto it = g.taps.begin(); it != g.taps.end(); ++it) {
        auto &lanes = it.value();
        if (lanes.size() != 2 || lanes[0] == lanes[1])
            fail("DB17 needs two independent lanes for " + it.key() + ".");
        const auto &a = g.active[lanes[0]].pos, &b = g.active[lanes[1]].pos;
        if (std::tie(a.z, a.y) > std::tie(b.z, b.y))
            std::swap(lanes[0], lanes[1]);
    }
    return g;
}

// Potential difference at target dots (-5,-5,0) and (-5,+5,0) from
// source charges w*(q,1-q,-1,0). The third dot is at (0,0,0).
// This equals w * (odd + even*(q-1/2)). Only the even term varies with
// voltage. Store it once per unordered pair, without truncating distances.
struct Coupling {
    double even, odd;
};

Coupling coupling(Position target, Position source)
{
    const double y = target.y - source.y, z = target.z - source.z;
    const auto potential = [z](double dy, double x2 = 0.) {
        return 14.380387900781148 / std::sqrt(x2 + dy * dy + z * z);
    };
    const double mid = potential(y);
    const double k0 = mid - potential(y + 10.);
    const double k1 = potential(y - 10.) - mid;
    const double k2 = potential(y - 5., 25.) - potential(y + 5., 25.);
    return {k0 - k1, (k0 + k1) * .5 - k2};
}

double clockWeight(int t, int phase)
{
    const int offset = t - 7 * phase;
    if (offset < 0)
        return 0.25;
    const int s = offset % period;
    const double clock = s < 7 ? -1. + s / 3. : s < 14 ? 1. : s < 21 ? 1. - (s - 14) / 3. : -1.;
    return (clock + 2.) * 0.25;
}

using Values = std::vector<double>;

class Kernel
{
    const int n;
    Values pairs, fixed, delta;
    std::vector<std::array<double, 4>> phases;

public:
    Kernel(const Geometry &g, int inputs, const Transfer &table, Monitor &monitor)
        : n(int(g.active.size())), fixed(n), delta(size_t(n) * inputs), phases(n)
    {
        pairs.reserve(size_t(n) * (n - 1) / 2);
        for (int i = 0; i < n; ++i) {
            const auto &target = g.active[i];
            for (int j = i + 1; j < n; ++j) {
                const auto &source = g.active[j];
                const auto k = coupling(target.pos, source.pos);
                pairs.push_back(k.even);
                phases[i][source.phase] += k.odd;
                phases[j][target.phase] -= k.odd;
            }
            for (size_t j = 0; j < g.drivers.size(); ++j) {
                if ((j & 16383) == 16383)
                    monitor.update(0);
                const auto &driver = g.drivers[j];
                const auto k = coupling(target.pos, driver.pos);
                // Rotation swaps both molecules of the pair and both outer dots.
                auto drive = [&](double sign) {
                    const double v = sign * driver.sign;
                    return driver.rotated ? -table.centered(-v) : table.centered(v);
                };
                const double q = drive(driver.input == -2 ? -1. : 1.);
                fixed[i] += k.odd + k.even * q;
                if (driver.input >= 0)
                    delta[size_t(driver.input) * n + i] += k.even * (drive(-1.) - q);
            }
            monitor.update(0);
        }
    }

    void bias(const QString &word, Values &field) const
    {
        field = fixed;
        for (int b = 0; b < word.size(); ++b)
            if (word[b] == '1')
                for (int i = 0; i < n; ++i)
                    field[i] += delta[size_t(b) * n + i];
    }

    void clock(const std::vector<Molecule> &active, int t, const Values &field, Values &base,
               Values &weights) const
    {
        std::array<double, 4> w;
        for (int p = 0; p < 4; ++p)
            w[p] = clockWeight(t, p);
        for (int i = 0; i < n; ++i) {
            weights[i] = w[active[i].phase];
            base[i] = field[i];
            for (int p = 0; p < 4; ++p)
                base[i] += phases[i][p] * w[p];
        }
    }

    void accumulate(const Values &q, Values &field, int t, Monitor &monitor) const
    {
        const double *k = pairs.data();
        for (int i = 0; i < n; ++i) {
            double sum = 0.;
            for (int j = i + 1; j < n; ++j, ++k) {
                sum += *k * q[j];
                field[j] += *k * q[i];
            }
            field[i] += sum;
            if ((i & 127) == 0)
                monitor.update(t);
        }
    }
};

} // namespace

bool validDb17(const QString &path)
{
    if (path.isEmpty()) return false;
    try {
        const Transfer table(path);
        return true;
    } catch (const std::runtime_error &) {
        return false;
    }
}

Result simulate(const Design &design, const Simulation &config, Progress progress)
try {
    const Plan plan = validate(design, config);
    Monitor monitor(progress, plan.steps);
    monitor.update(0, true);
    const Geometry g = geometry(design, config);
    const int n = plan.count;
    if (int(g.active.size()) != n || g.taps.keys() != plan.delays.keys())
        fail("DB17 geometry does not match the simulation plan.");
    const Transfer table(config.database);
    const Kernel kernel(g, config.inputs.size(), table, monitor);
    Values field(n), voltage(n), base(n), weights(n), q(n), residual(n);
    Result result;
    result.molecules = n;
    for (const auto &name : g.taps.keys()) {
        auto &out = result.outputs[name];
        out.first.reserve(plan.steps);
        out.second.reserve(plan.steps);
        out.bits.reserve(config.words.size());
    }
    for (int t = 0; t < plan.steps; ++t) {
        const int cycle = t / period;
        if (t % period == 0) {
            // Repeat the first vector while the last requested input propagates.
            kernel.bias(config.words[cycle < config.words.size() ? cycle : 0], field);
            if (!t)
                for (int i = 0; i < n; ++i)
                    voltage[i] = mixing * field[i];
        }
        kernel.clock(g.active, t, field, base, weights);
        double error = 0., previousBlockError = 0.;
        int budget = iterationLimit;
        for (int iter = 0; iter < budget; ++iter) {
            for (int i = 0; i < n; ++i)
                q[i] = weights[i] * table.centered(voltage[i]);
            residual = base;
            kernel.accumulate(q, residual, t, monitor);
            error = 0.;
            for (int i = 0; i < n; ++i) {
                residual[i] -= voltage[i];
                if (!std::isfinite(residual[i]))
                    fail(QString("Nonfinite DB17 residual at step %1.").arg(t + 1));
                error = std::max(error, std::abs(residual[i]));
            }
            if (error < tolerance)
                break;
            // A slow switching step can still be approaching the fixed point
            // at the usual limit. Give it one final block only if the residual
            // is decreasing and already within a factor of two of tolerance.
            if (iter + 1 == iterationLimit - extraIterations)
                previousBlockError = error;
            if (iter + 1 == iterationLimit && error < previousBlockError && error < 2 * tolerance)
                budget += extraIterations;
            for (int i = 0; i < n; ++i)
                voltage[i] += mixing * residual[i];
        }
        if (error >= tolerance)
            fail(QString("DB17 did not converge at step %1 after %2 iterations (residual %3 V).")
                     .arg(t + 1)
                     .arg(budget)
                     .arg(error, 0, 'g', 8));
        result.maxResidual = std::max(result.maxResidual, error);
        for (auto tap = g.taps.cbegin(); tap != g.taps.cend(); ++tap) {
            const auto read = [&](int i) { return (voltage[i + 1] - voltage[i]) * 0.5; };
            const double a = read(tap.value()[0]), b = read(tap.value()[1]);
            auto &out = result.outputs[tap.key()];
            out.first.append(a);
            out.second.append(b);
            const int vector = cycle - plan.delays.value(tap.key());
            if (t % period + 1 == config.holdStep && vector >= 0 && vector < config.words.size())
                out.bits += a > 0. && b > 0. ? '1' : a < 0. && b < 0. ? '0' : 'X';
        }
        monitor.update(t + 1, true);
    }
    return result;
} catch (const std::bad_alloc &) {
    fail("Not enough memory for the DB17 CPU simulation. Use a smaller layout or vector set.");
}

} // namespace mol
