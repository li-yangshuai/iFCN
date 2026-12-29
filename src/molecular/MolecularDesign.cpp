#include "MolecularDesign.h"

#include <QDirIterator>
#include <QFile>
#include <QHash>
#include <QQueue>
#include <QSet>
#include <QXmlStreamReader>
#include <QXmlStreamWriter>
#include <algorithm>
#include <climits>
#include <stdexcept>

// Reference the resource explicitly so static-library linkers retain it.
static void initSim7()
{
    Q_INIT_RESOURCE(sim7);
}

namespace mol
{
namespace
{
constexpr int pitch = 10;
// Leave headroom for signed point differences, adjacent faces and footprint bounds.
constexpr int limit = INT_MAX / 2 - 32;
using Key = QPair<int, int>;
Key key(QPoint p)
{
    return {p.x(), p.y()};
}
bool inRange(QPoint p)
{
    return qAbs(qint64(p.x())) <= limit && qAbs(qint64(p.y())) <= limit;
}
QString where(QPoint p)
{
    return QString("(%1, %2)").arg(p.x()).arg(p.y());
}
bool external(Role r)
{
    return r == Role::Input || r == Role::Output;
}
bool constant(const QString &name)
{
    return name == "C0" || name == "C1";
}

[[noreturn]] void fail(const QString &message)
{
    throw std::runtime_error(message.toStdString());
}

void occupy(QSet<Key> &positions, QPoint pos)
{
    const auto k = key(pos);
    if (positions.contains(k))
        fail("Overlapping QLL sites at " + where(pos));
    positions.insert(k);
}

struct Face {
    QChar side, opposite;
    QPoint step, first, lane;
    int angle;
};

// Input drivers lie on the substrate axis. Only the east driver is reversed.
// Output probes point away from the tile. Each interface has two adjacent sites.
const Face faces[] = {{'W', 'E', {-1, 0}, {0, 4}, {0, 1}, 180},
                      {'N', 'S', {0, -1}, {4, 0}, {1, 0}, 270},
                      {'E', 'W', {1, 0}, {9, 4}, {0, 1}, 0},
                      {'S', 'N', {0, 1}, {4, 9}, {1, 0}, 90}};

int integer(const QXmlStreamAttributes &attrs, const QString &name)
{
    bool ok = false;
    const int value = attrs.value(name).toInt(&ok);
    if (!ok)
        fail("Missing or invalid QLL integer: " + name);
    return value;
}

Site readSite(QXmlStreamReader &xml)
{
    const auto attrs = xml.attributes();
    Site site;
    site.pos = {integer(attrs, "x"), integer(attrs, "y")};
    if (site.pos.x() < 0 || site.pos.y() < 0 || !inRange(site.pos))
        fail("Invalid QLL position " + where(site.pos));
    if (integer(attrs, "layer") != 0)
        fail("Only planar MolFCN layouts are supported.");
    if (attrs.hasAttribute("angle"))
        site.angle = integer(attrs, "angle");
    if (site.angle < 0 || site.angle >= 360 || site.angle % 90)
        fail("Invalid QLL orientation at " + where(site.pos));
    if (xml.name() == "item" && attrs.value("comp") == "0") {
        if (!xml.readNextStartElement() || xml.name() != "property" ||
            xml.attributes().value("name") != "phase")
            fail("Missing molecular phase at " + where(site.pos));
        site.phase = integer(xml.attributes(), "value");
        if (site.phase < 0 || site.phase > 3)
            fail("Invalid molecular phase at " + where(site.pos));
        xml.skipCurrentElement();
    } else if (xml.name() == "pin" && attrs.value("tech") == "MolFCN") {
        site.name = attrs.value("name").toString();
        const int direction = integer(attrs, "direction");
        if (site.name.trimmed().isEmpty() || (direction != 0 && direction != 1) ||
            (direction == 1 && constant(site.name)))
            fail("Invalid QLL pin at " + where(site.pos));
        site.role = direction == 1 ? Role::Output : constant(site.name) ? Role::Constant : Role::Input;
    } else {
        fail("Unsupported QLL component at " + where(site.pos));
    }
    if (xml.readNextStartElement())
        fail("Unexpected QLL site property at " + where(site.pos));
    return site;
}

QVector<Site> readSites(const QByteArray &bytes)
{
    QXmlStreamReader xml(bytes);
    if (!xml.readNextStartElement() || xml.name() != "qcalayout")
        fail("Expected a QLL qcalayout document.");
    QVector<Site> sites;
    bool clock = false, component = false, layout = false;
    while (xml.readNextStartElement()) {
        if (xml.name() == "technologies" && !clock) {
            if (!xml.readNextStartElement() || xml.name() != "settings" ||
                xml.attributes().value("tech") != "MolFCN")
                fail("Expected MolFCN technology settings.");
            while (xml.readNextStartElement()) {
                const auto attrs = xml.attributes();
                if (xml.name() != "property")
                    fail("Unexpected QLL technology setting.");
                if (attrs.value("name") == "PhaseNumber") {
                    if (clock || integer(attrs, "value") != 4)
                        fail("Expected four molecular clock phases.");
                    clock = true;
                } else if (attrs.value("name") == "Intermolecular Distance" &&
                           integer(attrs, "value") != 1000) {
                    fail("SIM(7) requires an intermolecular distance of 1000 pm.");
                } else if (attrs.value("name") == "layersEnabled" && attrs.value("value") != "false") {
                    fail("Only planar MolFCN layouts are supported.");
                }
                xml.skipCurrentElement();
            }
            if (xml.readNextStartElement())
                fail("Multiple QLL technologies are unsupported.");
        } else if (xml.name() == "components" && !component) {
            if (!xml.readNextStartElement() || xml.name() != "item" ||
                xml.attributes().value("tech") != "MolFCN" || xml.attributes().value("name") != "IdealMolecule")
                fail("Expected an IdealMolecule component.");
            component = true;
            xml.skipCurrentElement();
            if (xml.readNextStartElement())
                fail("Multiple molecular component types are unsupported.");
        } else if (xml.name() == "layout" && !layout) {
            layout = true;
            // Canvas selection and simulation both address a site by its
            // planar position. Never load two components into one slot.
            QSet<Key> positions;
            while (xml.readNextStartElement()) {
                const auto site = readSite(xml);
                occupy(positions, site.pos);
                sites.append(site);
            }
        } else {
            fail("Unexpected QLL element: " + xml.name().toString());
        }
    }
    while (!xml.atEnd())
        xml.readNext();
    if (xml.hasError())
        fail(QString("QLL line %1: %2").arg(xml.lineNumber()).arg(xml.errorString()));
    if (!clock || !component || !layout || sites.isEmpty())
        fail("The molecular QLL is empty or missing technology, components or clock settings.");
    return sites;
}

QVector<Tile> loadTiles()
{
    initSim7();
    const QMap<QString, QString> kinds = {{"AND", "AND"},         {"OR", "OR"},         {"MV", "MAJ"},
                                          {"INVERTER", "INV"},    {"BUS", "WIRE"},      {"LWIRE_DXDW", "WIRE"},
                                          {"LWIRE_DXUP", "WIRE"}, {"T_dxdw", "FANOUT"}, {"T_dxup", "FANOUT"},
                                          {"T_updw", "FANOUT"}};
    QDirIterator files(":/molecular/sim7", {"*.qll"}, QDir::Files, QDirIterator::Subdirectories);
    QVector<Tile> tiles;
    while (files.hasNext()) {
        QFile file(files.next());
        if (!file.open(QIODevice::ReadOnly))
            fail("Cannot load " + file.fileName());
        Tile tile;
        tile.id = files.fileInfo().completeBaseName();
        tile.kind = kinds.value(files.fileInfo().dir().dirName());
        tile.sites = readSites(file.readAll());
        QHash<Key, const Site *> sites;
        for (const auto &site : qAsConst(tile.sites)) {
            if (site.pos.x() >= pitch || site.pos.y() >= pitch || sites.contains(key(site.pos)) ||
                external(site.role) || (site.role == Role::Active && site.angle))
                fail("Invalid SIM(7) geometry: " + tile.id);
            sites.insert(key(site.pos), &site);
        }
        for (const auto &face : faces) {
            const auto a = sites.value(key(face.first));
            const auto b = sites.value(key(face.first + face.lane));
            if (!a && !b)
                continue;
            if (!a || !b || a->role != b->role || a->phase != b->phase || a->name != b->name ||
                a->angle != b->angle)
                fail("Incomplete SIM(7) interface: " + tile.id);
            if (a->role == Role::Constant)
                continue;
            if (a->phase == 0)
                tile.inputs += face.side;
            else if (a->phase == 3)
                tile.outputs += face.side;
            else
                fail("Invalid SIM(7) interface phase: " + tile.id);
        }
        std::sort(tile.inputs.begin(), tile.inputs.end());
        std::sort(tile.outputs.begin(), tile.outputs.end());
        if (tile.kind.isEmpty() || tile.inputs.isEmpty() || tile.outputs.isEmpty())
            fail("Invalid SIM(7) template: " + tile.id);
        tiles.append(tile);
    }
    if (tiles.isEmpty())
        fail("The SIM(7) resource library is unavailable.");
    std::sort(tiles.begin(), tiles.end(), [](const Tile &a, const Tile &b) { return a.id < b.id; });
    return tiles;
}

// A tile signature includes empty sites, phases and oriented constants. This
// recovers placements from ordinary QLL without private XML annotations.
char signature(const Site &site)
{
    if (site.role == Role::Active)
        return site.angle ? 0 : char(1 + site.phase);
    if (site.angle != 0 && site.angle != 180)
        return 0;
    return char(5 + (site.name == "C1" ? 1 : 0) + (site.angle ? 2 : 0));
}

QVector<Placement> recognize(const QVector<Site> &sites)
{
    static const auto ids = [] {
        QHash<QByteArray, QString> map;
        for (const Tile &tile : library()) {
            QByteArray data(pitch * pitch, 0);
            for (const Site &s : tile.sites)
                data[s.pos.y() * pitch + s.pos.x()] = signature(s);
            map.insert(data, tile.id);
        }
        return map;
    }();
    int minX = INT_MAX, minY = INT_MAX;
    for (const Site &s : sites) {
        if (external(s.role))
            continue;
        minX = std::min(minX, s.pos.x());
        minY = std::min(minY, s.pos.y());
    }
    if (minX == INT_MAX)
        return {};
    // The outermost occupied column/row of a SIM(7) tile starts at 0, 2 or 4.
    // Probe all margins because QLL may have translated the layout to fit pins.
    for (int mx : {0, 2, 4})
        for (int my : {0, 2, 4}) {
            const QPoint start(minX - mx, minY - my);
            QMap<Key, QByteArray> blocks;
            for (const Site &s : sites) {
                if (external(s.role))
                    continue;
                const QPoint d = s.pos - start;
                const QPoint local(d.x() % pitch, d.y() % pitch);
                QByteArray &block = blocks[key(s.pos - local)];
                if (block.isEmpty())
                    block.fill(0, pitch * pitch);
                const int i = local.y() * pitch + local.x();
                if (block.at(i) || !signature(s))
                    return {};
                block[i] = signature(s);
            }
            QVector<Placement> result;
            for (auto it = blocks.cbegin(); it != blocks.cend(); ++it) {
                const auto id = ids.constFind(it.value());
                if (id == ids.cend())
                    break;
                result.append({{it.key().first, it.key().second}, *id});
            }
            if (result.size() == blocks.size())
                return result;
        }
    return {};
}

struct Port {
    int owner;
    Role role;
    QPoint pos, lane;
    int angle;
    QString name;
};

struct Circuit {
    QVector<const Tile *> tiles;
    QVector<Port> ports;
    QVector<QVector<int>> successors;
    QVector<int> order;
    QStringList errors;
};

Circuit connectTiles(const QVector<Placement> &placements)
{
    Circuit c;
    QHash<Key, int> index;
    c.successors.resize(placements.size());
    for (const Placement &p : placements) {
        const auto *tile = findTile(p.id);
        if (!tile)
            fail("Unknown SIM(7) template: " + p.id);
        if (!inRange(p.origin))
            fail("Invalid tile position " + where(p.origin));
        const auto d = p.origin - placements.front().origin;
        if (d.x() % pitch || d.y() % pitch)
            c.errors << "Tile is off the 10 x 10 grid at " + where(p.origin);
        if (index.contains(key(p.origin)))
            c.errors << "Overlapping tiles at " + where(p.origin);
        index.insert(key(p.origin), c.tiles.size());
        c.tiles.append(tile);
    }
    for (int i = 0; i < placements.size(); ++i) {
        const QPoint pos = placements[i].origin;
        for (const auto &face : faces) {
            const bool input = c.tiles[i]->inputs.contains(face.side);
            if (!input && !c.tiles[i]->outputs.contains(face.side))
                continue;
            const int j = index.value(key(pos + face.step * pitch), -1);
            if (j >= 0) {
                const auto &other = input ? c.tiles[j]->outputs : c.tiles[j]->inputs;
                if (!other.contains(face.opposite))
                    c.errors << QString("Expected phase 3 to 0 at %1 face %2.").arg(where(pos), face.side);
                else if (!input)
                    c.successors[i].append(j);
            } else {
                const int angle = input ? (face.side == 'E' ? 180 : 0) : face.angle;
                c.ports.append({i,
                                input ? Role::Input : Role::Output,
                                pos + face.first + face.step,
                                face.lane,
                                angle,
                                {}});
            }
        }
    }
    return c;
}

void namePorts(QVector<Port> &ports, const QVector<Placement> &tiles, const Design &previous)
{
    QHash<Key, const Site *> old;
    for (const auto &s : previous.sites)
        if (external(s.role))
            old.insert(key(s.pos), &s);
    QSet<QString> used = {"C0", "C1"};
    for (auto &p : ports) {
        QPoint oldPos = p.pos;
        // Dragging a tile keeps its slot in the editor's placement vector.
        // Insertion and removal instead match surviving ports by position.
        if (tiles.size() == previous.tiles.size() && tiles[p.owner].id == previous.tiles[p.owner].id &&
            inRange(previous.tiles[p.owner].origin)) {
            oldPos = previous.tiles[p.owner].origin + (p.pos - tiles[p.owner].origin);
        }
        const auto *s = old.value(key(oldPos));
        if (!s || s->role != p.role || s->name.trimmed().isEmpty() || used.contains(s->name))
            continue;
        p.name = s->name;
        used.insert(p.name);
    }
    int in = 0, out = 0;
    for (auto &p : ports) {
        if (!p.name.isEmpty())
            continue;
        do {
            if (p.role == Role::Output) {
                ++out;
                p.name = out == 1 ? QString("Y") : "Y" + QString::number(out);
            } else {
                p.name = in < 24 ? QString(QChar('A' + in)) : "I" + QString::number(in + 1);
                ++in;
            }
        } while (used.contains(p.name));
        used.insert(p.name);
    }
}

void checkTiming(Circuit &c, const QVector<Placement> &tiles, Check &report)
{
    // A SIM(7) template, including a bend or a straight wire, spans one
    // clock period. All external stimuli launch together at cycle zero.
    QVector<int> pending(tiles.size()), arrival(tiles.size(), -1);
    for (const Port &p : c.ports)
        if (p.role == Role::Input)
            arrival[p.owner] = 0;
    for (const auto &targets : c.successors)
        for (int j : targets)
            ++pending[j];
    QQueue<int> queue;
    for (int i = 0; i < pending.size(); ++i)
        if (!pending[i])
            queue.enqueue(i);
    c.order.reserve(tiles.size());
    while (!queue.isEmpty()) {
        const int i = queue.dequeue();
        c.order.append(i);
        for (int j : c.successors[i]) {
            const int cycle = arrival[i] + 1;
            if (arrival[j] >= 0 && arrival[j] != cycle)
                report.errors << QString("Unbalanced input timing at %1 (cycles %2 and %3).")
                                     .arg(where(tiles[j].origin))
                                     .arg(arrival[j])
                                     .arg(cycle);
            arrival[j] = std::max(arrival[j], cycle);
            if (--pending[j] == 0)
                queue.enqueue(j);
        }
    }
    if (c.order.size() != tiles.size())
        report.errors << "Feedback loop in a combinational SIM(7) layout.";
    if (!report.errors.isEmpty())
        return;
    for (const Port &p : c.ports)
        if (p.role == Role::Output)
            report.latency.insert(p.name, arrival[p.owner] + 1);
}

using Sites = QHash<Key, const Site *>;

bool paired(const Site &a, const Site &b, const Sites &sites)
{
    const auto distance = qAbs(qint64(a.pos.x()) - b.pos.x()) + qAbs(qint64(a.pos.y()) - b.pos.y());
    if (a.role != b.role || a.angle != b.angle || distance != 1)
        return false;
    const bool output = a.role == Role::Output;
    for (const auto &face : faces) {
        const int angle = output ? face.angle : face.side == 'E' ? 180 : 0;
        if (a.angle != angle || QPoint::dotProduct(a.pos - b.pos, face.step) != 0)
            continue;
        auto matches = [&](QPoint p) {
            const auto *s = sites.value(key(p - face.step));
            return s && s->role == Role::Active && s->phase == (output ? 3 : 0);
        };
        if (matches(a.pos) && matches(b.pos))
            return true;
    }
    return false;
}

} // namespace

const QVector<Tile> &library()
{
    static const QVector<Tile> tiles = loadTiles();
    return tiles;
}

const Tile *findTile(const QString &id)
{
    const auto &tiles = library();
    const auto it = std::lower_bound(tiles.begin(), tiles.end(), id,
                                     [](const Tile &t, const QString &name) { return t.id < name; });
    return it != tiles.end() && it->id == id ? &*it : nullptr;
}

Design assemble(const QVector<Placement> &tiles, const Design &previous)
{
    auto c = connectTiles(tiles);
    Design design;
    design.tiles = tiles;
    for (int i = 0; i < tiles.size(); ++i) {
        for (auto site : c.tiles[i]->sites) {
            site.pos += tiles[i].origin;
            design.sites.append(site);
        }
    }
    namePorts(c.ports, tiles, previous);
    for (const auto &p : qAsConst(c.ports)) {
        design.sites.append({p.pos, p.role, 0, p.name, p.angle});
        design.sites.append({p.pos + p.lane, p.role, 0, p.name, p.angle});
    }
    return design;
}

QVector<Site> portPair(Role role, QChar side, const QString &name)
{
    for (const auto &face : faces) {
        if (face.side != side || !external(role))
            continue;
        const int angle = role == Role::Input ? (side == 'E' ? 180 : 0) : face.angle;
        return {{{}, role, 0, name, angle}, {face.lane, role, 0, name, angle}};
    }
    return {};
}

namespace
{
// The tile recognizer matches active sites and constants. Match every terminal
// as well so that a subsequent template move cannot silently replace hand wiring.
Design identify(QVector<Site> sites, bool allowBareTemplate)
{
    Design result{std::move(sites), {}};
    const auto tiles = recognize(result.sites);
    if (tiles.isEmpty())
        return result;
    Sites pins;
    int count = 0;
    for (const auto &s : qAsConst(result.sites)) {
        if (!external(s.role))
            continue;
        ++count;
        pins.insert(key(s.pos), &s);
    }
    if (allowBareTemplate && tiles.size() == 1 && !count)
        return assemble(tiles);
    auto circuit = connectTiles(tiles);
    if (count != 2 * circuit.ports.size() || pins.size() != count)
        return result;
    namePorts(circuit.ports, tiles, result);
    for (const auto &port : qAsConst(circuit.ports))
        for (auto pos : {port.pos, port.pos + port.lane}) {
            const auto *s = pins.value(key(pos));
            if (!s || s->role != port.role || s->angle != port.angle || s->name != port.name)
                return result;
        }
    result.tiles = tiles;
    return result;
}

constexpr auto noPads = "iFCN explicit geometry without terminals";
} // namespace

Design fromSites(QVector<Site> sites)
{
    return identify(std::move(sites), false);
}

Design readQll(const QByteArray &xml)
{
    return identify(readSites(xml), !xml.contains(noPads));
}

static Check validate(const Design &d, Circuit &c)
{
    Check report;
    Sites sites;
    QMap<QString, QVector<const Site *>> pins;
    for (const Site &s : d.sites) {
        if (!inRange(s.pos)) {
            report.errors << "Invalid site position " + where(s.pos);
            return report;
        }
        if (sites.contains(key(s.pos)))
            report.errors << "Overlapping sites at " + where(s.pos);
        sites.insert(key(s.pos), &s);
        if (external(s.role)) {
            if (s.name.trimmed().isEmpty() || constant(s.name))
                report.errors << "Invalid terminal at " + where(s.pos);
            pins[s.name].append(&s);
        } else if (s.role == Role::Active) {
            if (s.phase < 0 || s.phase > 3 || s.angle != 0)
                report.errors << "Invalid phase or unsupported active site rotation at " + where(s.pos);
        } else if (!constant(s.name) || (s.angle != 0 && s.angle != 180)) {
            report.errors << "Invalid constant driver at " + where(s.pos);
        }
    }
    for (auto it = pins.cbegin(); it != pins.cend(); ++it) {
        const auto &pair = it.value();
        if (pair.size() != 2 || !paired(*pair[0], *pair[1], sites))
            report.errors
                << QString("Terminal %1 needs two adjacent pins facing matching clock phases.").arg(it.key());
        (pair.first()->role == Role::Input ? report.inputs : report.outputs).append(it.key());
    }
    if (report.inputs.isEmpty())
        report.errors << "No molecular input ports.";
    if (report.outputs.isEmpty())
        report.errors << "No molecular output ports.";
    if (d.tiles.isEmpty())
        return report;
    try {
        c = connectTiles(d.tiles);
        report.errors.append(c.errors);
        namePorts(c.ports, d.tiles, d);
        int count = 2 * c.ports.size();
        for (int i = 0; i < d.tiles.size(); ++i) {
            count += c.tiles[i]->sites.size();
            for (const auto &local : c.tiles[i]->sites) {
                const auto pos = local.pos + d.tiles[i].origin;
                const auto *s = sites.value(key(pos));
                if (!s || s->role != local.role || s->phase != local.phase || s->name != local.name ||
                    s->angle != local.angle) {
                    report.errors << "SIM(7) site mismatch at " + where(pos);
                    break;
                }
            }
        }
        for (const auto &p : qAsConst(c.ports)) {
            for (QPoint pos : {p.pos, p.pos + p.lane}) {
                const auto *s = sites.value(key(pos));
                if (!s || s->role != p.role || s->angle != p.angle || s->name != p.name)
                    report.errors << "Missing or incorrect terminal at " + where(pos);
            }
        }
        if (d.sites.size() != count)
            report.errors << "Site count differs from the placed SIM(7) templates.";
        checkTiming(c, d.tiles, report);
    } catch (const std::runtime_error &e) {
        report.errors << QString::fromUtf8(e.what());
    }
    return report;
}

Check check(const Design &design)
{
    Circuit circuit;
    return validate(design, circuit);
}

QMap<QString, QString> evaluate(const Design &design, const QStringList &inputs, const QStringList &words)
{
    Circuit c;
    const auto report = validate(design, c);
    if (!report.errors.isEmpty())
        fail(report.errors.join('\n'));
    if (c.tiles.isEmpty())
        fail("Digital verification requires recognizable SIM(7) templates.");
    QStringList names = inputs;
    names.sort();
    if (names != report.inputs)
        fail("Provide each molecular input name exactly once.");
    if (words.isEmpty())
        fail("Supply at least one binary input vector.");

    QMap<QString, QString> outputs;
    QHash<QString, int> columns;
    for (int i = 0; i < inputs.size(); ++i)
        columns.insert(inputs[i], i);
    QVector<int> drivers(inputs.size());
    for (const auto &port : qAsConst(c.ports)) {
        if (port.role == Role::Input)
            drivers[columns.value(port.name)] = port.owner;
        else
            outputs[port.name].reserve(words.size());
    }
    // Once the timing check has established equal arrival cycles at every
    // gate, each frame can propagate independently in topological order.
    // A paired port contributes one logical vote, regardless of lane count.
    QVector<int> threshold(c.tiles.size(), 1); // OR, WIRE and FANOUT
    for (int i = 0; i < c.tiles.size(); ++i) {
        const auto &kind = c.tiles[i]->kind;
        if (kind == "INV")
            threshold[i] = 0; // only the all-zero case is true
        else if (kind == "MAJ" || kind == "AND")
            threshold[i] = 2;
    }
    QVector<int> votes(c.tiles.size());
    for (const QString &word : words) {
        if (word.size() != drivers.size())
            fail("Input vector width does not match the terminal count.");
        votes.fill(0);
        for (int i = 0; i < drivers.size(); ++i) {
            if (word[i] == '1')
                ++votes[drivers[i]];
            else if (word[i] != '0')
                fail("Use only 0 and 1 in digital input vectors.");
        }
        for (int i : qAsConst(c.order)) {
            votes[i] = threshold[i] ? votes[i] >= threshold[i] : votes[i] == 0;
            for (int next : qAsConst(c.successors[i]))
                votes[next] += votes[i];
        }
        for (const auto &port : qAsConst(c.ports))
            if (port.role == Role::Output)
                outputs[port.name].append(votes[port.owner] ? '1' : '0');
    }
    return outputs;
}

QByteArray writeQll(const Design &design)
{
    if (design.sites.isEmpty())
        fail("Cannot export an empty molecular layout.");
    auto low = design.sites.front().pos, high = low;
    auto include = [&](QPoint p) {
        if (!inRange(p))
            fail("Invalid molecular position " + where(p));
        low = {std::min(low.x(), p.x()), std::min(low.y(), p.y())};
        high = {std::max(high.x(), p.x()), std::max(high.y(), p.y())};
    };
    QSet<Key> positions;
    for (const Site &s : design.sites) {
        occupy(positions, s.pos);
        include(s.pos);
    }
    for (const Placement &p : design.tiles) {
        include(p.origin);
        include(p.origin + QPoint(pitch - 1, pitch - 1));
    }
    if (!inRange(high - low))
        fail("The molecular layout is too large for QLL export.");
    QByteArray bytes;
    QXmlStreamWriter xml(&bytes);
    xml.setAutoFormatting(true);
    xml.setAutoFormattingIndent(2);
    xml.writeStartDocument();
    // A draft with all pads removed may look exactly like a bare library
    // template. Preserve that choice in plain QLL as well as saved projects.
    if (design.tiles.isEmpty() &&
        std::none_of(design.sites.cbegin(), design.sites.cend(), [](const Site &s) { return external(s.role); }))
        xml.writeComment(noPads);
    xml.writeStartElement("qcalayout");
    xml.writeStartElement("technologies");
    xml.writeStartElement("settings");
    xml.writeAttribute("tech", "MolFCN");
    auto property = [&](const QString &name, const QString &value) {
        xml.writeEmptyElement("property");
        xml.writeAttribute("name", name);
        xml.writeAttribute("value", value);
    };
    property("Layoutwidth", QString::number(high.x() - low.x() + 1));
    property("Layoutheight", QString::number(high.y() - low.y() + 1));
    property("PhaseNumber", "4");
    property("Intermolecular Distance", "1000");
    property("layersEnabled", "false");
    xml.writeEndElement();
    xml.writeEndElement();
    xml.writeStartElement("components");
    xml.writeEmptyElement("item");
    xml.writeAttribute("tech", "MolFCN");
    xml.writeAttribute("name", "IdealMolecule");
    xml.writeEndElement();
    xml.writeStartElement("layout");
    int index = 0;
    for (const Site &s : design.sites) {
        // Preserve the order expected by SCERPA's QLL reader.
        if (s.role == Role::Active) {
            xml.writeStartElement("item");
            xml.writeAttribute("comp", "0");
        } else {
            xml.writeStartElement("pin");
            xml.writeAttribute("tech", "MolFCN");
            xml.writeAttribute("name", s.name);
            xml.writeAttribute("direction", s.role == Role::Output ? "1" : "0");
        }
        xml.writeAttribute("id", QString::number(++index));
        if (s.angle)
            xml.writeAttribute("angle", QString::number(s.angle));
        xml.writeAttribute("x", QString::number(s.pos.x() - low.x()));
        xml.writeAttribute("y", QString::number(s.pos.y() - low.y()));
        xml.writeAttribute("layer", "0");
        if (s.role == Role::Active)
            property("phase", QString::number(s.phase));
        xml.writeEndElement();
    }
    xml.writeEndElement();
    xml.writeEndElement();
    xml.writeEndDocument();
    if (xml.hasError())
        fail("Failed to write molecular QLL.");
    return bytes;
}
} // namespace mol
