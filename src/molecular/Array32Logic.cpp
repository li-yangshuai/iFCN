#include "Array32Logic.h"
#include "Array32.h"

#include <algorithm>
#include <array>
#include <stdexcept>

namespace mol::fpga
{
namespace
{

constexpr int digits = 304;
constexpr int width = 32;
constexpr int lutBanks = 4;
constexpr int stages = 5;

void validate(const QByteArray &hex)
{
    const auto isHex = [](char c) {
        return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
    };
    if (hex.size() != digits || !std::all_of(hex.cbegin(), hex.cend(), isHex))
        throw std::invalid_argument("Array32 requires 304 hexadecimal digits.");
}

void validatePort(int bank, int lane)
{
    if (bank < 0 || bank > lutBanks || lane < 0 || lane >= width)
        throw std::out_of_range("Array32 requires bank 0..4 and lane 0..31.");
}

struct Bank {
    int selector[stages][width]; // For each output lane, 1 selects the opposite input.
    int truth[8][4];
    int taps[8][3][2];
    int constant[width];
};

// Bind names once. Indices follow the ASCII order of the actual QLL pins,
// where e.g. S0_0_10_u sorts before S0_0_2_u.
const auto &wiring()
{
    static const auto banks = [] {
        const auto &pins = array32().controls;
        if (pins.size() != digits * 4)
            throw std::runtime_error("Invalid Array32 configuration width.");
        const auto index = [&](const QString &name) {
            const auto pos = std::lower_bound(pins.cbegin(), pins.cend(), name);
            if (pos == pins.cend() || *pos != name)
                throw std::runtime_error(("Missing Array32 control " + name).toStdString());
            return int(pos - pins.cbegin());
        };
        std::array<Bank, lutBanks + 1> result{};
        for (int b = 0; b <= lutBanks; ++b) {
            auto &bank = result[b];
            for (int s = 0; s < stages; ++s) {
                const int stride = 16 >> s;
                for (int lane = 0; lane < width; ++lane) {
                    const auto sw = QString("S%1_%2_%3").arg(b).arg(s).arg(lane & ~stride);
                    bank.selector[s][lane] = index(sw + ((lane & stride) ? "_v" : "_u"));
                }
            }
            if (b > 0)
                for (int lane = 8; lane < width; ++lane)
                    bank.constant[lane] = index(QString("Z%1_%2").arg(b).arg(lane));
            if (b == lutBanks)
                break;
            for (int i = 0; i < 8; ++i) {
                const auto lut = QString("L%1_%2_").arg(b).arg(i);
                for (int j = 0; j < 4; ++j)
                    bank.truth[i][j] = index(lut + "cfg" + QString::number(j));
                const char *tapNames[] = {"A0", "A1", "B"};
                for (int p = 0; p < 3; ++p)
                    for (int j = 0; j < 2; ++j)
                        bank.taps[i][p][j] = index(lut + tapNames[p] + "_" + QString::number(j));
            }
        }
        return result;
    }();
    return banks;
}

// The first eight switches have their two input sockets exchanged.
int socket(int lane)
{
    return (lane & 8) ? lane : lane ^ 16;
}

// At the final shuffle of each LUT bank, the two outer tracks in a group
// of four bypass eight cycles. Match those inputs with tap 01 (58 cycles)
// and the inner tracks with tap 11 (50 cycles). Code bit 0 is always high.
template <class Visit> void matchedTaps(const QByteArray &hex, Visit visit)
{
    for (int b = 0; b < lutBanks; ++b) {
        const auto &bank = wiring()[b];
        for (int i = 0; i < 8; ++i)
            for (int p = 0; p < 3; ++p) {
                const int selector = bank.selector[4][4 * i + p];
                const int source = p ^ int(bit(hex, selector));
                const bool inner = source == 1 || source == 2;
                visit(bank.taps[i][p], inner, selector);
            }
    }
}

} // namespace

quint32 evaluateArray32(const QByteArray &hex, quint32 inputs, quint32 *lutOutputs)
{
    if (lutOutputs)
        *lutOutputs = 0;
    validate(hex);
    bool lanes[width];
    for (int i = 0; i < width; ++i)
        lanes[i] = (inputs >> i) & 1u;
    const auto &banks = wiring();
    for (int b = 0; b <= lutBanks; ++b) {
        const auto &bank = banks[b];
        if (b)
            for (int i = 8; i < width; ++i)
                lanes[i] = bit(hex, bank.constant[i]);
        for (int i = 0; i < 8; ++i)
            std::swap(lanes[i], lanes[socket(i)]);
        for (int s = 0; s < stages; ++s) {
            const int stride = 16 >> s;
            for (int i = 0; i < width; ++i) {
                if (i & stride)
                    continue;
                const int j = i + stride;
                const bool a = lanes[i], bInput = lanes[j];
                // Independent selectors permit fanout as well as straight and crossed paths.
                if (bit(hex, bank.selector[s][i]))
                    lanes[i] = bInput;
                if (bit(hex, bank.selector[s][j]))
                    lanes[j] = a;
            }
        }
        if (b == lutBanks)
            break;
        for (int i = 0; i < 8; ++i) {
            // Abstract lanes A0,A1,B,P map to physical tracks A0,B,A1,P.
            const int j = 4 * i;
            const int address = lanes[j + 2] ? 2 + lanes[j + 1] : int(lanes[j]);
            lanes[i] = bit(hex, bank.truth[i][address]);
            if (lutOutputs)
                *lutOutputs |= quint32(lanes[i]) << (8 * b + i);
        }
    }
    quint32 outputs = 0;
    for (int i = 0; i < width; ++i)
        outputs |= quint32(lanes[i]) << i;
    return outputs;
}

int array32Source(const QByteArray &hex, int bank, int destination)
{
    validate(hex);
    validatePort(bank, destination);
    const auto &mux = wiring()[bank].selector;
    int lane = destination;
    for (int s = stages - 1; s >= 0; --s)
        if (bit(hex, mux[s][lane]))
            lane ^= 16 >> s;
    return socket(lane);
}

void routeArray32(QByteArray &hex, int bank, int source, int destination)
{
    validate(hex);
    validatePort(bank, source);
    validatePort(bank, destination);
    const auto &mux = wiring()[bank].selector;
    const int target = socket(source);
    int lane = destination;
    // Each reverse step chooses one bit of the source address.
    for (int s = stages - 1; s >= 0; --s) {
        const int stride = 16 >> s;
        const bool cross = (lane ^ target) & stride;
        setBit(hex, mux[s][lane], cross);
        if (cross)
            lane ^= stride;
    }
}

int array32DelayMismatches(const QByteArray &hex)
{
    validate(hex);
    int count = 0;
    matchedTaps(hex, [&](const int *tap, bool inner, int) {
        if (!bit(hex, tap[0]) || bit(hex, tap[1]) != inner)
            ++count;
    });
    return count;
}

void alignArray32Delays(QByteArray &hex)
{
    validate(hex);
    matchedTaps(hex, [&](const int *tap, bool inner, int) {
        setBit(hex, tap[0], true);
        setBit(hex, tap[1], inner);
    });
}

void updateRouteDelays(QByteArray &hex, const QByteArray &before)
{
    validate(before);
    validate(hex);
    matchedTaps(hex, [&](const int *tap, bool inner, int selector) {
        if (bit(hex, selector) != bit(before, selector)) {
            setBit(hex, tap[0], true);
            setBit(hex, tap[1], inner);
        }
    });
}

QByteArray blankArray32()
{
    QByteArray hex(digits, '0');
    alignArray32Delays(hex);
    return hex;
}

} // namespace mol::fpga
