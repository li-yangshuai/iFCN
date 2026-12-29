#include "Array32.h"

#include <QCryptographicHash>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QSet>
#include <charconv>
#include <stdexcept>

// Keep the resource linked when ifcn_molecular is a static library.
static void initArray32()
{
    Q_INIT_RESOURCE(array32);
}

namespace mol::fpga
{
namespace
{
constexpr int controlCount = 1216;
constexpr char digits[] = "0123456789abcdef";

void require(bool valid, const QString &message)
{
    if (!valid)
        throw std::runtime_error(message.toStdString());
}

int nibble(const QByteArray &hex, int index)
{
    if (hex.size() != controlCount / 4 || index < 0 || index >= controlCount)
        throw std::runtime_error("Array32 configuration bit is out of range.");
    const char c = hex.at(hex.size() - 1 - index / 4);
    if (c >= '0' && c <= '9')
        return c - '0';
    if (c >= 'a' && c <= 'f')
        return c - 'a' + 10;
    if (c >= 'A' && c <= 'F')
        return c - 'A' + 10;
    throw std::runtime_error("Invalid hexadecimal Array32 configuration.");
}

QStringList labels(const QJsonValue &value)
{
    QStringList names;
    for (const auto &name : value.toArray())
        names << name.toString();
    return names;
}

Array32 loadArray()
{
    initArray32();
    QFile file(":/molecular/array32/fabric.bin");
    require(file.open(QIODevice::ReadOnly), "Cannot open the Array32 layout resource.");
    const auto root = QJsonDocument::fromJson(qUncompress(file.readAll())).object();
    Array32 a;
    a.width = root["width"].toInt();
    a.height = root["height"].toInt();
    a.latency = root["latency"].toInt();
    a.sha256 = root["sha256"].toString();
    a.rawSha256 = root["rawSha256"].toString();
    a.plane = QByteArray::fromBase64(root["plane"].toString().toLatin1());
    require(a.width == 2674 && a.height == 396 && a.latency == 5288 && a.plane.size() == a.width * a.height,
            "Invalid Array32 geometry or readout cycle.");
    for (const auto &id : labels(root["templates"])) {
        const auto *tile = findTile(id);
        require(tile != nullptr, "Missing Array32 SIM(7) template " + id);
        a.templates.append(tile);
    }
    for (unsigned char code : qAsConst(a.plane)) {
        if (!code)
            continue;
        if (code > a.templates.size())
            throw std::runtime_error("Invalid Array32 tile index.");
        ++a.tileCount;
        a.siteCount += a.templates.at(code - 1)->sites.size();
    }

    const QRect plane(0, 0, a.width, a.height);
    for (const auto &record : root["blocks"].toArray()) {
        const auto fields = record.toArray();
        require(fields.size() == 7, "Invalid Array32 block record.");
        const QRect bounds(fields[2].toInt(), fields[3].toInt(), fields[4].toInt(), fields[5].toInt());
        require(plane.contains(bounds), "Array32 block outside the layout.");
        a.blocks.append({fields[0].toString(), fields[1].toInt(), bounds, fields[6].toString()});
    }
    QSet<QString> names;
    for (const auto &record : root["pads"].toArray()) {
        const auto fields = record.toArray();
        require(fields.size() == 5, "Invalid Array32 pad record.");
        const QString name = fields[0].toString();
        const QPoint pos(fields[1].toInt(), fields[2].toInt());
        const bool output = fields[4].toBool();
        const QChar side = output ? 'W' : 'E';
        require(!name.isEmpty() && !names.contains(name) && plane.contains(pos) && fields[3].toString() == side,
                "Invalid Array32 pad " + name);
        names.insert(name);
        a.pads.append({name, pos, side, output});
        a.siteCount += 2;
        if (!output && !name.startsWith("PI"))
            a.controls << name;
    }
    // All names are ASCII. The first name in lexical order is bit 0.
    a.controls.sort(Qt::CaseSensitive);
    for (const auto &record : root["programs"].toArray()) {
        const auto p = record.toObject();
        Program program{p["name"].toString(), labels(p["inputs"]), labels(p["outputs"]),
                        p["matched"].toString().toLatin1(), p["unmatched"].toString().toLatin1()};
        for (const auto *word : {&program.matched, &program.unmatched})
            for (int i = 0; i < controlCount; i += 4)
                nibble(*word, i);
        a.programs.append(program);
    }
    require(a.templates.size() == 56 && a.tileCount == 274432 && a.siteCount == 6354944 &&
                a.blocks.size() == 1664 && a.pads.size() == 1312 && a.controls.size() == controlCount &&
                a.programs.size() == 12,
            "Incomplete Array32 layout or configuration set.");
    return a;
}
} // namespace

const Array32 &array32()
{
    static const Array32 array = loadArray();
    return array;
}

const Tile *Array32::tile(int x, int y) const
{
    if (x < 0 || x >= width || y < 0 || y >= height)
        return nullptr;
    const unsigned char code = plane.at(y * width + x);
    return code ? templates.at(code - 1) : nullptr;
}

bool bit(const QByteArray &hex, int index)
{
    const int value = nibble(hex, index);
    return (value & (1 << (index % 4))) != 0;
}

void setBit(QByteArray &hex, int index, bool value)
{
    const int old = nibble(hex, index);
    const int mask = 1 << (index % 4);
    hex[hex.size() - 1 - index / 4] = digits[value ? (old | mask) : (old & ~mask)];
}

void exportQll(const QString &path, std::function<bool(int, int)> progress)
{
    const auto &a = array32();
    QSaveFile file(path);
    require(file.open(QIODevice::WriteOnly), "Cannot write Array32 QLL to " + path);
    QCryptographicHash digest(QCryptographicHash::Sha256);
    QByteArray buffer;
    constexpr int chunk = 1 << 20;
    buffer.reserve(chunk + 16384);
    const auto flush = [&] {
        if (file.write(buffer) != buffer.size())
            throw std::runtime_error(file.errorString().toStdString());
        digest.addData(buffer);
        buffer.clear();
        buffer.reserve(chunk + 16384);
    };
    const auto advance = [&](int count) {
        if (progress && !progress(count, a.tileCount))
            throw std::runtime_error("Array32 QLL export cancelled.");
    };
    advance(0);
    // Match the archived array_qll writer, including its site bounds (which
    // exclude empty margins), x-major traversal and ordered sites per tile.
    buffer += R"(<?xml version='1.0' encoding='utf-8'?>
<qcalayout>
  <technologies>
    <settings tech="MolFCN">
      <property name="Layoutwidth" value="26731"/>
      <property name="Layoutheight" value="3890"/>
      <property name="PhaseNumber" value="4"/>
      <property name="Intermolecular Distance" value="1000"/>
      <property name="layersEnabled" value="false"/>
    </settings>
  </technologies>
  <components>
    <item tech="MolFCN" name="IdealMolecule"/>
  </components>
  <layout>
)";
    const auto number = [&](int value) {
        char data[16];
        const auto result = std::to_chars(data, data + sizeof(data), value);
        buffer.append(data, int(result.ptr - data));
    };
    int id = 0;
    const auto location = [&](int x, int y, int angle) {
        number(++id);
        if (angle) {
            buffer += "\" angle=\"";
            number(angle);
        }
        buffer += "\" x=\"";
        number(x);
        buffer += "\" y=\"";
        number(y);
        buffer += "\" layer=\"0\"";
    };
    const auto pin = [&](const QByteArray &name, bool output, int x, int y, int angle) {
        buffer += "    <pin tech=\"MolFCN\" name=\"";
        buffer += name;
        buffer += "\" direction=\"";
        buffer += output ? '1' : '0';
        buffer += "\" id=\"";
        location(x, y, angle);
        buffer += "/>\n";
    };

    int done = 0;
    for (int x = 0; x < a.width; ++x) {
        for (int y = 0; y < a.height; ++y) {
            const Tile *tile = a.tile(x, y);
            if (!tile)
                continue;
            for (const auto &site : tile->sites) {
                const QPoint pos = 10 * QPoint(x, y) + site.pos;
                if (site.role == Role::Constant) {
                    pin(site.name.toLatin1(), false, pos.x(), pos.y(), site.angle);
                } else {
                    buffer += "    <item comp=\"0\" id=\"";
                    location(pos.x(), pos.y(), 0);
                    buffer += ">\n      <property name=\"phase\" value=\"";
                    buffer += char('0' + site.phase);
                    buffer += "\"/>\n    </item>\n";
                }
            }
            if (buffer.size() >= chunk)
                flush();
            if (++done % 1024 == 0 && done < a.tileCount)
                advance(done);
        }
    }
    // Every external Array32 pad is horizontal. Both lanes face its tile.
    for (const Pad &pad : a.pads)
        for (int lane : {4, 5})
            pin(pad.name.toLatin1(), pad.output, 10 * pad.tile.x() + (pad.output ? 0 : 9),
                10 * pad.tile.y() + lane, 0);
    buffer += "  </layout>\n</qcalayout>\n";
    flush();
    require(id == a.siteCount && digest.result().toHex() == a.rawSha256.toLatin1(),
            "Exported Array32 QLL differs from the archived layout.");
    advance(done);
    if (!file.commit())
        throw std::runtime_error(file.errorString().toStdString());
}
} // namespace mol::fpga
