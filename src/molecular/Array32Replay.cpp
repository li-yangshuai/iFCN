#include "Array32Replay.h"
#include "Array32.h"

#include <algorithm>
#include <array>
#include <limits>
#include <stdexcept>
#include <vector>

namespace mol::fpga
{
namespace
{
constexpr int lanes = 32;
constexpr int missing = std::numeric_limits<int>::min();

void checkCancel(const std::atomic_bool *cancel)
{
    if (cancel && cancel->load(std::memory_order_relaxed))
        throw std::runtime_error("Array32 replay cancelled.");
}

enum class Op { Pass, Invert, And, Or };
struct Step {
    Op op;
    int a, b, out;
    int cycles = 1;
};

struct Circuit {
    std::vector<Step> steps;
    std::array<int, lanes> outputs;
    int registers = lanes; // PI0..31, then reusable intermediate streams
    int depth = 0;
};

int delta(QChar side, int width)
{
    switch (side.unicode()) {
    case 'N': return -width;
    case 'S': return width;
    case 'E': return 1;
    case 'W': return -1;
    default: throw std::runtime_error("Invalid Array32 port side.");
    }
}

int laneOf(const Pad &pin)
{
    bool ok = false;
    const int lane = pin.name.mid(2).toInt(&ok);
    if (!ok || lane < 0 || lane >= lanes)
        throw std::runtime_error("Invalid physical Array32 lane.");
    return lane;
}

// Derive the topology directly from oriented SIM(7) templates. A fixed
// crossover, programmable switch or delay tap is just a set of these tiles.
Circuit buildCircuit(const std::atomic_bool *cancel)
{
    const auto &board = array32();
    Circuit circuit;
    circuit.outputs.fill(missing);
    struct Node {
        int signal = missing;
        int pending = 0;
        int users = 0;
    };
    std::vector<Node> nodes(board.plane.size());
    std::vector<int> ready;
    ready.reserve(board.tileCount + board.pads.size());
    const auto tile = [&](int p) {
        if (p < 0 || p >= board.plane.size())
            throw std::runtime_error("Array32 connection outside the board.");
        const auto code = static_cast<unsigned char>(board.plane.at(p));
        return code ? board.templates.at(code - 1) : nullptr;
    };
    for (int p = 0; p < board.plane.size(); ++p) {
        if (const auto *t = tile(p)) {
            nodes[p].pending = t->inputs.size();
            nodes[p].users = t->outputs.size();
        }
    }
    for (const auto &pin : board.pads) {
        const int pos = pin.tile.y() * board.width + pin.tile.x();
        if (pin.output) {
            nodes[pos].pending = 1;
            continue;
        }
        // Negative signal numbers identify the actual, lexically sorted
        // configuration pads, including sparse Z inputs between banks.
        if (pin.name.startsWith("PI")) {
            nodes[pos].signal = laneOf(pin);
        } else {
            const auto it = std::lower_bound(board.controls.cbegin(), board.controls.cend(), pin.name);
            if (it == board.controls.cend() || *it != pin.name)
                throw std::runtime_error("Unknown Array32 control pin.");
            nodes[pos].signal = -1 - int(it - board.controls.cbegin());
        }
        ready.push_back(pos);
    }

    std::vector<int> free, writer(lanes), depth(lanes);
    const auto allocate = [&]() {
        if (free.empty()) {
            writer.push_back(0);
            depth.push_back(0);
            return circuit.registers++;
        }
        const int reg = free.back();
        free.pop_back();
        return reg;
    };
    int visited = 0;
    const QString padOutput = QStringLiteral("E");
    for (std::size_t head = 0; head < ready.size(); ++head) {
        if ((head & 4095) == 0)
            checkCancel(cancel);
        const int p = ready[head];
        const auto *t = tile(p);
        if (t) {
            ++visited;
            Op op;
            if (t->kind == "WIRE" || t->kind == "FANOUT")
                op = Op::Pass;
            else if (t->kind == "INV")
                op = Op::Invert;
            else if (t->kind == "AND")
                op = Op::And;
            else if (t->kind == "OR")
                op = Op::Or;
            else
                throw std::runtime_error("Unsupported Array32 primitive.");
            const int first = p + delta(t->inputs.front(), board.width);
            const int last = p + delta(t->inputs.back(), board.width);
            const auto source = [&](int src) {
                if (const auto *driver = tile(src)) {
                    for (const auto side : driver->outputs)
                        if (src + delta(side, board.width) == p)
                            return nodes[src].signal;
                } else if (src + 1 == p) {
                    return nodes[src].signal; // Input pads always face east.
                }
                throw std::runtime_error("Disconnected Array32 input.");
            };
            const int a = source(first), b = first == last ? a : source(last);
            if (a == missing || b == missing)
                throw std::runtime_error("Array32 signal read before its driver.");
            // A wire chain before the next split costs one shift. A split
            // itself must keep its value until both branches have read it.
            if (op == Op::Pass && a >= lanes && tile(first)->outputs.size() == 1) {
                nodes[p].signal = a;
                ++circuit.steps[writer[a]].cycles;
                ++depth[a];
            } else {
                const int out = allocate();
                nodes[p].signal = out;
                writer[out] = int(circuit.steps.size());
                circuit.steps.push_back({op, a, b, out});
                depth[out] = 1 + std::max(a < 0 ? 0 : depth[a], b < 0 ? 0 : depth[b]);
                const auto release = [&](int src) {
                    if (nodes[src].signal >= lanes && --nodes[src].users == 0)
                        free.push_back(nodes[src].signal);
                };
                release(first);
                if (first != last)
                    release(last);
            }
            circuit.depth = std::max(circuit.depth, depth[nodes[p].signal]);
        }
        for (const auto side : t ? t->outputs : padOutput) {
            const int next = p + delta(side, board.width);
            const auto *destination = tile(next);
            if (--nodes[next].pending < 0)
                throw std::runtime_error("Unconnected or multiply driven Array32 port.");
            if (destination && nodes[next].pending == 0)
                ready.push_back(next);
        }
    }
    if (visited != board.tileCount)
        throw std::runtime_error("Incomplete or cyclic Array32 layout.");
    for (const auto &pin : board.pads) {
        if (!pin.output || !pin.name.startsWith("PO"))
            continue; // P{bank}_{site} terminates a spare lane.
        const int p = pin.tile.y() * board.width + pin.tile.x();
        circuit.outputs[laneOf(pin)] = nodes[p + delta(pin.side, board.width)].signal;
    }
    for (int out : circuit.outputs)
        if (out < lanes)
            throw std::runtime_error("Missing physical Array32 output.");
    return circuit;
}

// Bit i is cycle i. A gate or pass-through emits a zero before its first
// cycle, including inverters. This matches the QLL replay's v << 1 rule.
template<class F>
void shift(quint64 *out, int words, int cycles, F value)
{
    const int whole = std::min(words, cycles / 64);
    const int rest = cycles % 64;
    std::fill_n(out, whole, 0);
    quint64 carry = 0;
    for (int i = 0; i < words - whole; ++i) {
        const quint64 v = value(i);
        out[i + whole] = (v << rest) | carry;
        carry = rest ? v >> (64 - rest) : 0;
    }
}
} // namespace

QVector<quint32> replayArray32(const QByteArray &hex, const QVector<quint32> &inputs,
                               const std::atomic_bool *cancel)
{
    checkCancel(cancel);
    const auto &board = array32();
    std::vector<int> controls(board.controls.size());
    for (int i = 0; i < board.controls.size(); ++i)
        controls[i] = bit(hex, i);
    static const Circuit circuit = buildCircuit(cancel);
    QVector<quint32> results(inputs.size());
    // Each batch includes the entire dependency window, even for taps longer
    // or shorter than the nominal read cycle. Memory is independent of run length.
    for (int offset = 0; offset < inputs.size();) {
        checkCancel(cancel);
        const int count = std::min(65536, inputs.size() - offset);
        const int history = std::min(offset, std::max(0, circuit.depth - board.latency));
        const int first = offset - history;
        const int read = history + board.latency;
        const int words = (read + count + 63) / 64;
        std::vector<quint64> data((circuit.registers + 2) * words);
        std::fill_n(data.end() - words, words, ~quint64(0));
        const auto stream = [&](int index) {
            const int reg = index < 0 ? circuit.registers + controls[-1 - index] : index;
            return data.data() + reg * words;
        };
        for (int i = 0; i < std::min(inputs.size() - first, read + count); ++i) {
            const auto frame = inputs.at(first + i);
            for (int lane = 0; lane < lanes; ++lane)
                stream(lane)[i / 64] |= quint64((frame >> lane) & 1u) << (i % 64);
        }
        int done = 0;
        for (const auto &step : circuit.steps) {
            if ((++done & 1023) == 0)
                checkCancel(cancel);
            const auto *a = stream(step.a), *b = stream(step.b);
            auto *out = stream(step.out);
            switch (step.op) {
            case Op::Pass:   shift(out, words, step.cycles, [&](int i) { return a[i]; }); break;
            case Op::Invert: shift(out, words, step.cycles, [&](int i) { return ~a[i]; }); break;
            case Op::And:    shift(out, words, step.cycles, [&](int i) { return a[i] & b[i]; }); break;
            case Op::Or:     shift(out, words, step.cycles, [&](int i) { return a[i] | b[i]; }); break;
            }
        }
        for (int lane = 0; lane < lanes; ++lane) {
            const auto *bits = stream(circuit.outputs[lane]);
            for (int i = 0; i < count; ++i) {
                const int pos = read + i;
                results[offset + i] |= quint32((bits[pos / 64] >> (pos % 64)) & 1u) << lane;
            }
        }
        offset += count;
    }
    return results;
}
} // namespace mol::fpga
