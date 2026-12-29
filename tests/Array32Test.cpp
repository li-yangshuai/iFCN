#include "molecular/Array32.h"

#include <QCoreApplication>
#include <QDebug>
#include <QFile>
#include <QSet>
#include <QTemporaryDir>
#include <algorithm>
#include <stdexcept>

namespace
{
using namespace mol::fpga;

void require(bool ok, const char *reason)
{
    if (!ok)
        throw std::runtime_error(reason);
}

void geometry(const Array32 &a)
{
    require(a.width == 2674 && a.height == 396 && a.latency == 5288, "Unexpected Array32 geometry");
    require(!a.tile(-1, 0) && !a.tile(a.width, 0) && !a.tile(0, -1) && !a.tile(0, a.height), "Bounds");
    require(a.sha256 == "4afd16bca4f71bfc1d508da6115fdfc93a7030120737004687516f31a224d4bb" &&
                a.rawSha256 == "a686548e5843900c875fed025fc8a7cbdccf6af6b374fb445cfe5e48d320e495",
            "Unexpected QLL fingerprint");
    QMap<QString, int> blocks;
    for (const auto &b : a.blocks)
        ++blocks[b.kind];
    require(blocks == QMap<QString, int>{{"sw", 400}, {"cross", 1232}, {"lut", 32}}, "Block counts");
    int tiles = 0, active = 0, fixed = 0;
    for (int y = 0; y < a.height; ++y) {
        for (int x = 0; x < a.width; ++x) {
            const auto *t = a.tile(x, y);
            if (!t)
                continue;
            ++tiles;
            for (const auto &s : t->sites)
                s.role == mol::Role::Active ? ++active : ++fixed;
        }
    }
    require(tiles == 274432 && tiles == a.tileCount && active == 6309824 && fixed == 42496, "Site counts");
    require(a.pads.size() == 1312 && a.siteCount == active + fixed + 2 * a.pads.size(), "Pad count");
    for (const auto &p : a.pads) {
        require(!a.tile(p.tile.x(), p.tile.y()), "Overlapping pad");
        const auto *t = a.tile(p.tile.x() + (p.output ? -1 : 1), p.tile.y());
        require(t && (p.output ? t->outputs.contains('E') : t->inputs.contains('W')), "Disconnected pad");
    }
}

void configuration(const Array32 &a)
{
    require(a.controls.size() == 1216 && std::is_sorted(a.controls.cbegin(), a.controls.cend()) &&
                a.controls.first() == "L0_0_A0_0" && a.controls.last() == "Z4_9",
            "Control bit order");
    QSet<QString> names;
    for (const auto &p : a.programs) {
        names.insert(p.name);
        require(!p.inputs.isEmpty() && !p.outputs.isEmpty(), "Missing port names");
        for (const auto &word : {p.matched, p.unmatched}) {
            QByteArray copy(304, '0');
            for (int i = 0; i < 1216; ++i)
                setBit(copy, i, bit(word, i));
            require(copy == word, "Configuration round trip");
        }
    }
    require(names.size() == 12 && names.contains("c17") && names.contains("parity16"), "Missing programs");
    QByteArray test(304, '0');
    setBit(test, 0, true);
    setBit(test, 1215, true);
    require(test.startsWith('8') && test.endsWith('1'), "Bit numbering");
    setBit(test, 0, false);
    require(!bit(test, 0) && bit(test, 1215), "Bit clear");
    for (int index : {-1, 1216}) {
        try {
            bit(test, index);
            throw std::logic_error("Invalid index accepted");
        } catch (const std::runtime_error &) {
        }
    }
}

void cancellation()
{
    QTemporaryDir dir;
    require(dir.isValid(), "Temporary directory");
    QFile file(dir.filePath("existing.qll"));
    require(file.open(QIODevice::WriteOnly) && file.write("old") == 3, "Test file");
    file.close();
    bool started = false;
    try {
        exportQll(file.fileName(), [&](int done, int total) {
            started = total == 274432 && done > 0;
            return done == 0;
        });
        throw std::logic_error("Cancellation ignored");
    } catch (const std::runtime_error &) {
        require(started && file.open(QIODevice::ReadOnly) && file.readAll() == "old",
                "Lost original on cancel");
    }
}
} // namespace

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    try {
        const auto &a = array32();
        geometry(a);
        configuration(a);
        cancellation();
        // Explicit opt-in for the 691 MiB export and SHA-256 verification.
        if (argc == 3 && app.arguments()[1] == "--export")
            exportQll(app.arguments()[2]);
    } catch (const std::exception &e) {
        qCritical() << e.what();
        return 1;
    }
    return 0;
}
