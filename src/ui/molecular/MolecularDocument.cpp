#include "ui/mainwindow/DesignFile.h"
#include "MolecularEditor.h"
#include "MolecularCanvas.h"
#include "ui/UiScale.h"
#include <QAction>
#include <QCloseEvent>
#include <QCryptographicHash>
#include <QFileDialog>
#include <QFileInfo>
#include <QHash>
#include <QInputDialog>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMessageBox>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSet>
#include <QTabWidget>
#include <algorithm>
#include <stdexcept>

namespace
{
// Assign one fresh name per pair, including when stamping an entire template
// into a hand-drawn layout with existing custom signals.
void nameNewPorts(QVector<mol::Site> &stamp, const mol::Check &rules)
{
    QSet<QString> used;
    for (const auto &s : rules.inputs + rules.outputs)
        used.insert(s);
    QHash<QString, QString> names;
    int in = 0, out = 0;
    for (auto &s : stamp) {
        if (s.role != mol::Role::Input && s.role != mol::Role::Output)
            continue;
        auto &name = names[s.name];
        if (name.isEmpty()) {
            do {
                if (s.role == mol::Role::Input) {
                    name = in < 24 ? QString(QChar('A' + in)) : "I" + QString::number(in + 1);
                    ++in;
                } else {
                    ++out;
                    name = out == 1 ? QString("Y") : "Y" + QString::number(out);
                }
            } while (used.contains(name));
            used.insert(name);
        }
        s.name = name;
    }
}

QString geometryMode(const mol::Design &design)
{
    if (design.sites.isEmpty())
        return "empty";
    return design.tiles.isEmpty() ? "raw" : "sim7";
}

QStringList defaultVectors(int width)
{
    if (!width)
        return {};
    if (width > 6)
        return {QString(width, '0')};
    QStringList words;
    for (int i = 0; i < (1 << width); ++i)
        words << QString::number(i, 2).rightJustified(width, '0');
    return words;
}

QJsonObject timings(const QMap<QString, int> &latency)
{
    QJsonObject out;
    for (auto i = latency.begin(); i != latency.end(); ++i)
        out.insert(i.key(), i.value());
    return out;
}

void require(bool valid)
{
    if (!valid)
        throw std::runtime_error("Invalid molecular project or inconsistent simulation settings.");
}
} // namespace

class DocumentEdit final : public QUndoCommand
{
public:
    DocumentEdit(MolecularEditor *owner, const MolecularEditor::Document &doc, const QString &label)
        : QUndoCommand(label), editor(owner), before(owner->state), after(doc)
    {
    }
    void undo() override { editor->apply(before); }
    void redo() override { editor->apply(after); }

private:
    MolecularEditor *editor;
    MolecularEditor::Document before, after;
};

QString MolecularEditor::documentName() const
{
    return filePath.isEmpty() ? tr("Untitled · MolFCN") : filePath;
}

void MolecularEditor::sync(Document &doc, const mol::Check &report)
{
    auto &s = doc.sim;
    if (report.inputs.isEmpty() || s.words.isEmpty())
        doc.customWords = false;
    if (!doc.customWords) {
        s.words = defaultVectors(report.inputs.size());
    } else if (s.inputs != report.inputs) {
        // Signal identity survives row reordering. New pins start at zero.
        QHash<QString, int> columns;
        for (int i = 0; i < s.inputs.size(); ++i)
            columns.insert(s.inputs[i], i);
        QVector<int> order;
        for (const auto &name : report.inputs)
            order.append(columns.value(name, -1));
        for (auto &word : s.words) {
            QString next;
            next.reserve(order.size());
            for (int pos : qAsConst(order))
                next += pos < 0 ? QChar('0') : word.at(pos);
            word = next;
        }
    }
    s.inputs = report.inputs;
    if (!report.latency.isEmpty() || !doc.design.tiles.isEmpty()) {
        s.latency = report.latency;
    } else {
        for (auto it = s.latency.begin(); it != s.latency.end();)
            if (!report.outputs.contains(it.key()))
                it = s.latency.erase(it);
            else
                ++it;
    }
}

void MolecularEditor::apply(const Document &doc)
{
    ++revision;
    sampled = {};
    resultPath.clear();
    lastWave->setEnabled(false);
    state = doc;
    rules = mol::check(state.design);
    canvas->setDesign(state.design);
    refresh();
    emit molecularDesignChanged();
}

void MolecularEditor::commit(const Document &doc, const QString &action)
{
    history.push(new DocumentEdit(this, doc, action));
}

void MolecularEditor::editTiles(const QVector<mol::Placement> &tiles)
{
    try {
        auto next = state;
        next.design = tiles.isEmpty() ? mol::Design{} : mol::assemble(tiles, state.design);
        sync(next, mol::check(next.design));
        commit(next, tr("Edit cells"));
    } catch (const std::exception &e) {
        showStatus(QString::fromUtf8(e.what()));
    }
}

void MolecularEditor::place(const QString &id, QPoint origin, int replace)
{
    if (progress)
        return;
    auto cells = state.design.tiles;
    if (replace >= cells.size())
        return;
    if (cells.isEmpty() && !state.design.sites.isEmpty()) {
        // In free geometry, stamp a complete template and its external pads.
        // Reassembling the document from templates would erase manual sites.
        if (!mol::findTile(id))
            return;
        try {
            auto stamp = mol::assemble({{origin, id}}).sites;
            for (const auto &site : qAsConst(stamp))
                if (canvas->siteAt(site.pos) >= 0)
                    return showStatus(UiScale::bilingual("The template or its ports overlap existing cells.",
                                                          "模板或端口与已有元胞重叠。"));
            nameNewPorts(stamp, rules);
            editSites(state.design.sites + stamp);
        } catch (const std::exception &e) {
            showStatus(QString::fromUtf8(e.what()));
        }
        return;
    }
    for (int i = 0; i < cells.size(); ++i) {
        if (i != replace && QRect(cells[i].origin, QSize(10, 10)).intersects(QRect(origin, QSize(10, 10)))) {
            showStatus(tr("Cell occupied. Select a free tile or move the existing cell."));
            return;
        }
    }
    if (replace < 0)
        cells.append(mol::Placement{origin, id});
    else {
        if (cells[replace].origin == origin && cells[replace].id == id)
            return;
        cells[replace] = {origin, id};
    }
    editTiles(cells);
}

void MolecularEditor::editSites(QVector<mol::Site> sites)
{
    auto next = state;
    next.design = mol::fromSites(std::move(sites));
    // An inferred delay belongs only to the original set of templates.
    if (!state.design.tiles.isEmpty())
        next.sim.latency.clear();
    sync(next, mol::check(next.design));
    commit(next, tr("Edit cells"));
}

void MolecularEditor::placeCell(QPoint position, int move)
{
    if (progress || !canvas->cellMode() || move >= state.design.sites.size())
        return;
    auto stamp = move < 0 ? cellBrush() : canvas->cellStamp(move);
    if (!canvas->canPlaceCells(position, stamp, move))
        return showStatus(UiScale::bilingual("Cell occupied. Choose an empty site.", "此处已有元胞，请选择空位。"));
    auto sites = state.design.sites;
    if (move >= 0) {
        if (sites.at(move).pos == position)
            return;
        const auto delta = position - sites.at(move).pos;
        for (int i : canvas->cellGroup(move))
            sites[i].pos += delta;
    } else {
        for (auto &s : stamp)
            s.pos += position;
        const int occupied = canvas->siteAt(position);
        if (occupied >= 0) {
            const auto &current = sites.at(occupied);
            const auto &s = stamp.first();
            if (current.phase == s.phase && current.angle == s.angle && current.name == s.name)
                return;
            sites[occupied] = s;
        } else {
            if (stamp.size() > 1)
                nameNewPorts(stamp, rules);
            sites += stamp;
        }
    }
    editSites(std::move(sites));
}

void MolecularEditor::removeSelected()
{
    if (progress)
        return;
    if (canvas->cellMode()) {
        auto group = canvas->cellGroup(canvas->selected());
        if (group.isEmpty())
            return;
        auto sites = state.design.sites;
        std::sort(group.begin(), group.end(), std::greater<int>());
        for (int index : group)
            sites.removeAt(index);
        editSites(std::move(sites));
        return;
    }
    auto cells = state.design.tiles;
    if (canvas->selected() < 0 || canvas->selected() >= cells.size())
        return;
    cells.removeAt(canvas->selected());
    editTiles(cells);
}

void MolecularEditor::renamePin(int row)
{
    const auto names = rules.inputs + rules.outputs;
    if (row < 0 || row >= names.size())
        return;
    const auto old = names[row];
    bool ok = false;
    const auto name =
        QInputDialog::getText(this, tr("Rename Port"), tr("Signal name"), QLineEdit::Normal, old, &ok)
            .trimmed();
    if (!ok || old == name)
        return;
    if (!QRegularExpression("^[A-Za-z_][A-Za-z0-9_]*$").match(name).hasMatch() || names.contains(name) ||
        name == "C0" || name == "C1") {
        reportError(
            tr("Choose a unique signal name using letters, digits and underscores. C0 and C1 are reserved."));
        return;
    }
    auto next = state;
    for (auto &s : next.design.sites)
        if (s.name == old && (s.role == mol::Role::Input || s.role == mol::Role::Output))
            s.name = name;
    next.sim.inputs.replaceInStrings(QRegularExpression("^" + QRegularExpression::escape(old) + "$"), name);
    if (next.sim.latency.contains(old))
        next.sim.latency.insert(name, next.sim.latency.take(old));
    sync(next, mol::check(next.design));
    commit(next, tr("Rename Port"));
}

bool MolecularEditor::load(const QString &path)
{
    try {
        QFile file(path);
        if (!file.open(QIODevice::ReadOnly))
            throw std::runtime_error(file.errorString().toStdString());
        const bool project = path.endsWith(".molfcn", Qt::CaseInsensitive);
        const auto data = file.readAll();
        const auto json = project ? QJsonDocument::fromJson(data).object() : QJsonObject{};
        if (project)
            require(json["version"].toInt() == 1 && json["model"] == "DB17" && json["qll"].isString() &&
                    json["inputs"].isArray() && json["vectors"].isArray() && json["customVectors"].isBool() &&
                    json["latency"].isObject());
        Document doc;
        const auto xml = project ? json["qll"].toString().toUtf8() : data;
        if (!project || !xml.isEmpty())
            doc.design = mol::readQll(xml);
        const auto report = mol::check(doc.design);
        auto &sim = doc.sim;
        if (project) {
            // Automatic delays must never become manual delays because the
            // embedded geometry changed and no longer matches its templates.
            require(json["geometryMode"] == geometryMode(doc.design));
            sim.load = json["load"].toInt(-1);
            sim.holdStep = json["holdStep"].toInt(-1);
            require(sim.load >= 0 && sim.load <= 64 && sim.holdStep > 0 && sim.holdStep <= 28);
            for (const auto &input : json["inputs"].toArray()) {
                require(input.isString());
                sim.inputs.append(input.toString());
            }
            for (const auto &word : json["vectors"].toArray()) {
                const auto value = word.toString();
                require(word.isString() && value.size() == sim.inputs.size() &&
                        !value.contains(QRegularExpression("[^01]")));
                sim.words.append(value);
            }
            const auto latency = json["latency"].toObject();
            for (auto it = latency.begin(); it != latency.end(); ++it) {
                const auto value = it.value().toInt(-1);
                require(report.outputs.contains(it.key()) && value >= 0 && value <= 1000000);
                sim.latency[it.key()] = value;
            }
            // Incomplete placements remain editable drafts with no inferred latency.
            if (!doc.design.tiles.isEmpty())
                require(sim.latency == report.latency);
            auto named = sim.inputs, expected = report.inputs;
            named.sort();
            expected.sort();
            require(named == expected && named.isEmpty() == sim.words.isEmpty());
            doc.customWords = json["customVectors"].toBool();
            if (!doc.customWords)
                require(sim.words == defaultVectors(sim.inputs.size()));
        }
        sync(doc, report);
        history.clear();
        filePath = path;
        projectFileDigest = project ? QCryptographicHash::hash(data, QCryptographicHash::Sha256) : QByteArray{};
        DesignFile::remember(path);
        apply(doc);
        if (doc.design.tiles.isEmpty() && !doc.design.sites.isEmpty()) {
            libraryTabs->setCurrentWidget(cellPage);
            selectTool->trigger();
        }
        canvas->fit();
        emit documentReplaced();
        emit titleChanged();
        return true;
    } catch (const std::exception &e) {
        reportError(QString::fromUtf8(e.what()));
        return false;
    }
}

bool MolecularEditor::saveAs(const QString &path)
{
    if (!path.endsWith(".molfcn", Qt::CaseInsensitive)) {
        reportError(tr("Save molecular projects as .molfcn. Use Export QLL for geometry."));
        return false;
    }
    try {
        const auto &s = state.sim;
        const auto xml = state.design.sites.isEmpty() ? QByteArray() : mol::writeQll(state.design);
        const QJsonObject json{{"version", 1},
                               {"model", "DB17"},
                               {"geometryMode", geometryMode(state.design)},
                               {"qll", QString::fromUtf8(xml)},
                               {"inputs", QJsonArray::fromStringList(s.inputs)},
                               {"vectors", QJsonArray::fromStringList(s.words)},
                               {"customVectors", state.customWords},
                               {"load", s.load},
                               {"holdStep", s.holdStep},
                               {"latency", timings(s.latency)}};
        const auto data = QJsonDocument(json).toJson();
        persist(path, data);
        projectFileDigest = QCryptographicHash::hash(data, QCryptographicHash::Sha256);
        filePath = path;
        DesignFile::remember(path);
        history.setClean();
        emit titleChanged();
        showStatus(tr("Saved %1").arg(path));
        return true;
    } catch (const std::exception &e) {
        reportError(QString::fromUtf8(e.what()));
        return false;
    }
}

bool MolecularEditor::save(bool choose)
{
    const bool example = filePath.startsWith(":/");
    auto path = example ? QFileInfo(filePath).fileName() : filePath;
    if (choose || example || !path.endsWith(".molfcn", Qt::CaseInsensitive)) {
        if (!path.isEmpty())
            path = QFileInfo(path).absolutePath() + "/" + QFileInfo(path).completeBaseName() + ".molfcn";
        path = savePath(this, tr("Save Molecular Design"), path, tr("Molecular design (*.molfcn)"), "molfcn");
        if (path.isEmpty())
            return false;
    } else if (!DesignFile::confirmSave(this, path, projectFileDigest)) {
        return false;
    }
    return saveAs(path);
}

void MolecularEditor::exportQll()
{
    if (state.design.sites.isEmpty())
        return reportError(tr("Place at least one cell first."));
    const auto path = savePath(this, tr("Export QLL Geometry"), {}, tr("Molecular layout (*.qll)"), "qll");
    if (path.isEmpty())
        return;
    try {
        persist(path, mol::writeQll(state.design));
        showStatus(tr("Geometry exported to %1").arg(path));
    } catch (const std::exception &e) {
        reportError(QString::fromUtf8(e.what()));
    }
}

bool MolecularEditor::maybeSave()
{
    if (progress) {
        showStatus(tr("Cancel the running operation before closing the design."));
        return false;
    }
    if (history.isClean())
        return true;
    auto answer = QMessageBox::question(
        this, tr("Save Molecular Design"), tr("Save changes to %1?").arg(QFileInfo(documentName()).fileName()),
        QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel, QMessageBox::Save);
    return answer == QMessageBox::Discard || (answer == QMessageBox::Save && save(false));
}
