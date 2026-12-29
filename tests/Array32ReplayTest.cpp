#include "molecular/Array32.h"
#include "molecular/Array32Logic.h"
#include "molecular/Array32Replay.h"

#include <QCryptographicHash>
#include <QDebug>
#include <QElapsedTimer>
#include <stdexcept>

namespace
{
using namespace mol::fpga;

void require(bool ok, const QString &message)
{
    if (!ok)
        throw std::runtime_error(message.toStdString());
}

QVector<quint32> stream(int count)
{
    QVector<quint32> inputs(count);
    quint32 value = 0x31415926u;
    for (auto &input : inputs) {
        value ^= value << 13;
        value ^= value >> 17;
        value ^= value << 5;
        input = value;
    }
    return inputs;
}

void checkC17(const Program &program)
{
    // physical_array.py replay: seed 20261212, 32 shuffled inputs
    // followed by 32 guard words for the short paths. PO1:PO0
    // sampled at cycle 5288 must show 25 wrong frames with the shortest paths.
    const QVector<quint32> inputs{
        21, 12, 8, 18, 27, 24, 10, 13, 1, 29, 26, 6, 7, 16, 28, 14,
        11, 4, 2, 0, 23, 19, 31, 25, 15, 20, 22, 5, 3, 30, 9, 17,
        4, 6, 29, 19, 23, 3, 1, 19, 2, 22, 9, 1, 16, 17, 15, 19,
        31, 27, 14, 0, 16, 9, 15, 3, 1, 24, 23, 3, 17, 10, 11, 29};
    const auto column = [&](const QByteArray &bits) {
        QByteArray result;
        for (auto po : replayArray32(bits, inputs).mid(0, 32))
            result.append(char('0' + (po & 3)));
        return result;
    };
    require(column(program.matched) == "30033231013332003030331212313002", "c17 aligned timing");
    require(column(program.unmatched) == "02333310103231220321333331322213", "c17 short timing");
}

void checkMixedTaps(const Program &program)
{
    // Independent, uncompressed Python tile replay. Each row of the
    // digest is the 32-bit PO word in lowercase hex followed by LF.
    const auto taps = stream(192);
    auto bits = program.matched;
    int j = 0;
    const auto &pins = array32().controls;
    for (int i = 0; i < pins.size(); ++i)
        if (pins[i].startsWith('L') && !pins[i].contains("cfg"))
            setBit(bits, i, taps.at(j++) & 1u);
    QByteArray trace;
    for (auto word : replayArray32(bits.toUpper(), stream(257)))
        trace += QByteArray::number(word, 16).rightJustified(8, '0') + '\n';
    require(j == taps.size() && QCryptographicHash::hash(trace, QCryptographicHash::Sha256).toHex()
                == "9ac2fd4c67c850b86440ab098c5c45c06e6f724da24768968637a679abe99fcc",
            "Mixed tap settings changed physical timing.");

    // Check early and late taps on both sides of the batch boundary.
    const auto longRun = stream(65536 + 257);
    const auto all = replayArray32(bits, longRun);
    const auto tail = replayArray32(bits, longRun.mid(65536 - 256));
    require(all.mid(65536 - 64) == tail.mid(192), "Batch boundary disturbed the pipeline.");
}

void checkPrograms()
{
    const auto random = stream(4096);
    int vectors = 0;
    bool c17 = false, parity = false;
    for (const auto &program : array32().programs) {
        QVector<quint32> words(1 << program.inputs.size());
        for (int i = 0; i < words.size(); ++i)
            words[i] = quint32(i);
        QElapsedTimer timer;
        timer.start();
        const auto exhaustive = replayArray32(program.matched, words);
        if (words.size() == 65536)
            qInfo() << "65536 frames in" << timer.elapsed() << "ms";
        vectors += words.size();
        require(exhaustive.size() == words.size(), "Lost frames in " + program.name);
        for (int i = 0; i < words.size(); ++i)
            require(exhaustive[i] == evaluateArray32(program.matched, words[i]),
                    "Physical replay differs from verified static logic in " + program.name);

        // Vary all 32 physical inputs, including the unassigned pins.
        timer.restart();
        const auto aligned = replayArray32(program.matched, random);
        if (program.name == "c17")
            qInfo() << "4096 frames in" << timer.elapsed() << "ms";
        const auto shortPaths = replayArray32(program.unmatched, random);
        const quint32 mask = (1u << program.outputs.size()) - 1u;
        int errors = 0;
        for (int i = 0; i < random.size(); ++i) {
            require(aligned.at(i) == evaluateArray32(program.matched, random[i]),
                    "Continuous stream mismatch in " + program.name);
            if ((aligned[i] ^ shortPaths.at(i)) & mask)
                ++errors;
        }
        require(errors > 0, "Negative control did not detect mistiming in " + program.name);

        if (program.name == "c17") {
            checkC17(program);
            c17 = true;
        }
        if (program.name == "parity16") {
            checkMixedTaps(program);
            parity = true;
        }
    }
    require(c17 && parity && vectors == 65692, "Incomplete array program coverage.");
}

void invalidInputs()
{
    const QByteArray hex(304, '0');
    const auto rejects = [](const QByteArray &word, const std::atomic_bool *cancel = nullptr) {
        try {
            replayArray32(word, {123}, cancel);
        } catch (const std::runtime_error &) {
            return true;
        }
        return false;
    };
    const std::atomic_bool cancel{true};
    require(rejects(hex, &cancel), "Cancelled replay succeeded.");
    require(rejects(hex.mid(1)) && rejects('g' + hex.mid(1)), "Invalid controls accepted.");
    require(replayArray32(hex, {}).isEmpty(), "Empty stream emitted output.");
}
} // namespace

int main()
try {
    checkPrograms();
    invalidInputs();
    qInfo() << "Array32 physical digital replay passed.";
    return 0;
} catch (const std::exception &error) {
    qCritical() << error.what();
    return 1;
}
