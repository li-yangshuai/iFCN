#include "ui/mainwindow/DesignFile.h"
#include "MolecularEditor.h"
#include "MolecularCanvas.h"
#include <QCloseEvent>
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
#include <stdexcept>

namespace
{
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
    state = doc;
    rules = mol::check(state.design);
    canvas->setDesign(state.design);
    refresh();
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
    if (progress || (!state.design.sites.isEmpty() && state.design.tiles.isEmpty()))
        return;
    auto cells = state.design.tiles;
    if (replace >= cells.size())
        return;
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

void MolecularEditor::removeSelected()
{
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
        DesignFile::remember(path);
        apply(doc);
        canvas->fit();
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
        persist(path, QJsonDocument(json).toJson());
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
    auto path = filePath.startsWith(":/") ? QFileInfo(filePath).fileName() : filePath;
    if (choose || !path.endsWith(".molfcn", Qt::CaseInsensitive)) {
        if (!path.isEmpty())
            path = QFileInfo(path).absolutePath() + "/" + QFileInfo(path).completeBaseName() + ".molfcn";
        path = savePath(this, tr("Save Molecular Design"), path, tr("Molecular design (*.molfcn)"), "molfcn");
        if (path.isEmpty())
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
