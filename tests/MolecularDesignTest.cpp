#include "molecular/MolecularDesign.h"

#include <QCoreApplication>
#include <QDebug>
#include <QFile>
#include <QSet>
#include <climits>
#include <stdexcept>

namespace
{
using namespace mol;

void require(bool ok, const QString &why)
{
    if (!ok)
        throw std::runtime_error(why.toStdString());
}

template <class F> void mustReject(F f, const QString &why)
{
    try {
        f();
    } catch (const std::runtime_error &) {
        return;
    }
    require(false, why);
}

Check valid(const Design &d)
{
    const auto result = check(d);
    require(result.errors.isEmpty(), result.errors.join("\n"));
    return result;
}

void libraryTest()
{
    QMap<QString, int> count;
    QSet<QString> interfaces;
    for (const auto &tile : library()) {
        ++count[tile.kind];
        interfaces.insert(tile.kind + ":" + tile.inputs + ">" + tile.outputs);
        require(findTile(tile.id) == &tile, tile.id + " lookup");
        const auto d = assemble({{{-35, 17}, tile.id}});
        const auto report = valid(d);
        require(report.inputs.size() == tile.inputs.size() && report.outputs.size() == tile.outputs.size(),
                tile.id + " terminal count");
        for (const auto &out : report.outputs)
            require(report.latency.value(out) == 1, tile.id + " latency");
        const auto xml = writeQll(d);
        const auto copy = readQll(xml);
        require(copy.tiles.size() == 1 && copy.tiles.front().id == tile.id, tile.id + " recognition");
        require(writeQll(copy) == xml, tile.id + " QLL round trip");
        valid(copy);
    }
    require(interfaces.size() == 56 &&
                count ==
                    QMap<QString, int>{
                        {"AND", 12}, {"OR", 12}, {"MAJ", 4}, {"INV", 4}, {"WIRE", 12}, {"FANOUT", 12}},
            "Incomplete or duplicate SIM(7) interfaces");
    require(!findTile("unknown"), "Unknown template found");
    mustReject([] { assemble({{{0, 0}, "unknown"}}); }, "Unknown template assembled");

    QFile file(":/molecular/sim7/AND/0_AND_dw.qll");
    require(file.open(QIODevice::ReadOnly), "Missing SIM(7) resources");
    const auto gate = readQll(file.readAll());
    const auto io = valid(gate);
    require(gate.tiles.size() == 1 && gate.sites.size() == 46 && io.inputs == QStringList{"A", "B"} &&
                io.outputs == QStringList{"Y"},
            "Bare AND interface");
    for (const auto &site : gate.sites) {
        if (site.name == "A")
            require(site.pos.x() == -1, "AND A is west");
        if (site.name == "B")
            require(site.pos.y() == -1, "AND B is north");
    }
}

void editTest()
{
    const Placement gate{{0, 0}, "0_AND_dw"};
    auto original = assemble({gate});
    for (Site &s : original.sites) {
        if (s.name == "A")
            s.name = "P & Q";
        if (s.name == "Y")
            s.name = "A";
    }
    const auto moved = assemble({{{-20, 30}, gate.id}}, original);
    require(valid(moved).inputs == valid(original).inputs && valid(moved).outputs == valid(original).outputs,
            "Dragging the gate renamed its terminals");
    const auto edited = assemble({{{30, 0}, "bus_horizontal_dx"}, gate}, original);
    const auto io = valid(edited);
    require(io.inputs == QStringList{"B", "C", "P & Q"} && io.outputs == QStringList{"A", "Y"},
            "An inserted tile reused or changed a terminal name");
    const auto restored = readQll(writeQll(edited));
    require(valid(restored).inputs == io.inputs && restored.tiles.size() == 2, "Escaped or translated pins");
    const auto reduced = assemble({gate}, edited);
    require(valid(reduced).inputs == valid(original).inputs &&
                valid(reduced).outputs == valid(original).outputs,
            "Removing a tile renamed surviving ports");

    const auto chain = assemble({gate, {{10, 0}, "inv_horizontal_dx"}, {{20, 0}, "0_T_dxdw"}});
    const auto results = valid(readQll(writeQll(chain)));
    require(results.inputs.size() == 2 && results.latency == QMap<QString, int>{{"Y", 3}, {"Y2", 3}},
            "Incorrect fanout latency");
    const auto balanced = assemble({gate, {{-10, 0}, "bus_horizontal_dx"}, {{0, -10}, "bus_vertical_dw"}});
    require(valid(balanced).latency.value("Y") == 2, "Incorrect balanced gate timing");
}

void siteTest()
{
    // Active sites alone match the raw SIM(7) resource, yet deleting the
    // terminals in a user draft must not cause them to come back on import.
    for (const auto &tile : library()) {
        const auto draft = fromSites(tile.sites);
        const auto xml = writeQll(draft);
        const auto copy = readQll(xml);
        require(draft.tiles.isEmpty() && copy.tiles.isEmpty() && copy.sites.size() == tile.sites.size() &&
                    writeQll(copy) == xml, "Lost a terminal-free draft: " + tile.id);
        const auto complete = assemble({{{0, 0}, tile.id}});
        // Recreate every two-lane pin with the manual tool. Its direction,
        // names and locations must agree with automatic assembly on all faces.
        auto sites = tile.sites;
        for (int i = sites.size(); i < complete.sites.size(); i += 2) {
            const auto &pin = complete.sites.at(i);
            const auto side = pin.pos.x() < 0 ? 'W' : pin.pos.x() >= 10 ? 'E' : pin.pos.y() < 0 ? 'N' : 'S';
            for (auto site : portPair(pin.role, side, pin.name)) {
                site.pos += pin.pos;
                sites.append(site);
            }
        }
        const auto recovered = fromSites(sites);
        require(recovered.tiles.size() == 1 && recovered.tiles.first().id == tile.id &&
                    writeQll(recovered) == writeQll(complete), "Could not recover tile: " + tile.id);
        sites.removeLast();
        require(fromSites(sites).tiles.isEmpty(), "Partial pin pair recognized: " + tile.id);
    }
}

void drcTest()
{
    const Placement gate{{0, 0}, "0_AND_dw"};
    auto error = [](const Design &d, const QString &expected) {
        const auto result = check(d);
        require(result.errors.join('\n').contains(expected) && result.latency.isEmpty(),
                "Missing DRC error " + expected + " in " + result.errors.join('\n'));
    };
    error(assemble({gate, gate}), "Overlapping");
    error(assemble({gate, {{15, 0}, "inv_horizontal_dx"}}), "off the");
    error(assemble({gate, {{10, 0}, "inv_horizontal_lh"}}), "phase 3 to 0");
    error(assemble({gate, {{-10, 0}, "bus_horizontal_dx"}}), "Unbalanced");
    error(assemble({{{0, 0}, "1_Lwire_dxdw"},
                    {{10, 0}, "0_Lwire_dxdw"},
                    {{10, 10}, "3_Lwire_dxdw"},
                    {{0, 10}, "2_Lwire_dxdw"}}),
          "Feedback loop");
    auto d = assemble({gate});
    d.sites.removeLast();
    error(d, "two adjacent pins");
    d = assemble({gate});
    d.sites.front().phase = 2;
    error(d, "site mismatch");
    d = assemble({gate});
    for (auto &s : d.sites)
        if (s.name == "B")
            s.name = "A";
    error(d, "two adjacent pins");
    d = assemble({gate});
    for (auto &s : d.sites)
        if (s.name == "Y")
            s.angle = 180;
    error(d, "two adjacent pins");
    d = assemble({gate});
    d.sites.back().pos = {INT_MIN, INT_MAX};
    error(d, "Invalid site position");
    mustReject([&] { writeQll(d); }, "Out-of-range coordinates exported");
}

void digitalTest()
{
    QFile file(":/molecular/examples/switch_2x2.qll");
    require(file.open(QIODevice::ReadOnly), "Missing switch example");
    const auto layout = readQll(file.readAll());
    const auto io = valid(layout);
    require(layout.tiles.size() == 30 && io.inputs == QStringList{"d0", "d1", "s0", "s1"} &&
                io.latency == QMap<QString, int>{{"y0", 8}, {"y1", 8}},
            "Incorrect switch geometry or timing");

    // Every ordered transition between all 16 input/configuration states.
    QStringList words, permuted;
    QMap<QString, QString> expected;
    for (int before = 0; before < 16; ++before) {
        for (int after = 0; after < 16; ++after) {
            for (int state : {before, after}) {
                const QString bits = QString::number(state, 2).rightJustified(4, '0');
                words.append(bits);
                permuted.append(QString(bits[3]) + bits[2] + bits[1] + bits[0]);
                expected["y0"].append(bits[bits[2] == '1' ? 1 : 0]);
                expected["y1"].append(bits[bits[3] == '1' ? 1 : 0]);
            }
        }
    }
    require(evaluate(layout, io.inputs, words) == expected, "Switch data or select logic");
    require(evaluate(layout, {"s1", "s0", "d1", "d0"}, permuted) == expected, "Input column mapping");
    const auto maj = assemble({{{0, 0}, "0_MV"}});
    require(
        evaluate(maj, {"A", "B", "C"}, {"000", "001", "010", "011", "100", "101", "110", "111"}).value("Y") ==
            "00010111",
        "Majority truth table");
    mustReject([&] { evaluate(layout, io.inputs, {}); }, "Empty vectors accepted");
    mustReject([&] { evaluate(layout, io.inputs, {"010"}); }, "Short vector accepted");
    mustReject([&] { evaluate(layout, io.inputs, {"01X1"}); }, "Nonbinary input accepted");
    mustReject([&] { evaluate(layout, {"d0", "d0", "s0", "s1"}, words); }, "Duplicate input accepted");
    const auto unbalanced = assemble({{{0, 0}, "0_AND_dw"}, {{-10, 0}, "bus_horizontal_dx"}});
    mustReject([&] { evaluate(unbalanced, {"A", "B"}, {"01"}); }, "Unbalanced timing simulated");
}

void importTest()
{
    auto d = assemble({{{0, 0}, "0_AND_dw"}});
    d.sites.removeFirst();
    const auto xml = writeQll(d);
    const auto raw = readQll(xml);
    require(raw.tiles.isEmpty() && raw.sites.size() == d.sites.size() && valid(raw).latency.isEmpty(),
            "Unknown geometry should stay raw, without automatic latency");
    mustReject([&] { evaluate(raw, {"A", "B"}, {"11"}); }, "Raw sites treated as digital cells");
    for (const auto &bad :
         {xml.left(xml.size() / 2), xml + "<extra/>", QByteArray(xml).replace("MolFCN", "QCA"),
          QByteArray(xml).replace("IdealMolecule", "Other"),
          QByteArray(xml).replace("value=\"4\"", "value=\"5\""),
          QByteArray(xml).replace("layer=\"0\"", "layer=\"1\""),
          QByteArray(xml).replace("value=\"1000\"", "value=\"2000\""),
          QByteArray(xml).replace("x=\"5\"", "x=\"2147483647\""),
          QByteArray(xml).replace("phase\" value=\"1\"", "phase\" value=\"-1\""),
          QByteArray(xml).replace("x=\"5\"", "x=\"bad\"")})
        mustReject([&] { readQll(bad); }, "Malformed or incompatible QLL accepted");
    mustReject([] { writeQll({}); }, "Empty layout exported");

    // Distinct record IDs do not disambiguate sites at the same position.
    Design rawSites;
    rawSites.sites = {{{0, 0}, Role::Active, 1, {}, 0}, {{1, 0}, Role::Active, 2, {}, 0}};
    const auto overlap = writeQll(rawSites).replace("x=\"1\"", "x=\"0\"");
    mustReject([&] { readQll(overlap); }, "Two phases imported at the same position");
    rawSites.sites.last().pos = rawSites.sites.first().pos;
    mustReject([&] { writeQll(rawSites); }, "Overlapping molecular sites exported");
}
} // namespace

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    try {
        libraryTest();
        editTest();
        siteTest();
        drcTest();
        digitalTest();
        importTest();
    } catch (const std::exception &error) {
        qCritical().noquote() << error.what();
        return 1;
    }
    return 0;
}
