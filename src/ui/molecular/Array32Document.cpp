#include "ui/mainwindow/DesignFile.h"
#include "Array32Editor.h"
#include "molecular/Array32Logic.h"
#include <QApplication>
#include <QCryptographicHash>
#include <QDebug>
#include <QFileDialog>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMessageBox>
#include <QProgressDialog>
#include <QRegularExpression>
#include <QStatusBar>

using namespace mol::fpga;

namespace
{
// File names and up to 64 source identifiers are stored without the source text.
constexpr int projectLimit = 2 * 1024 * 1024;

bool readNames(const QJsonValue &json, QStringList &names, const QStringList &otherPorts = {})
{
    const auto array = json.toArray();
    if (!json.isArray() || array.size() > 32)
        return false;
    static const QRegularExpression invalid("[\\s\\x00-\\x1f]");
    for (const auto &value : array) {
        const auto name = value.toString();
        if (name.isEmpty() || invalid.match(name).hasMatch() || names.contains(name) || otherPorts.contains(name))
            return false;
        names.append(name);
    }
    return true;
}

bool validBits(const QString &bits)
{
    static const QRegularExpression hex("^[0-9a-fA-F]{304}$");
    return bits.size() == 304 && hex.match(bits).hasMatch();
}
} // namespace

class ArrayEdit final : public QUndoCommand
{
public:
    ArrayEdit(Array32Editor *page, const Array32Editor::Document &doc, const QString &label)
        : QUndoCommand(label), editor(page), before(page->state), after(doc)
    {
    }
    void undo() override { editor->apply(before); }
    void redo() override { editor->apply(after); }

private:
    Array32Editor *editor;
    Array32Editor::Document before, after;
};

void Array32Editor::commit(const Document &doc, const QString &label)
{
    if (doc.bits != state.bits || doc.inputs != state.inputs || doc.program != state.program ||
        doc.sourceFile != state.sourceFile || doc.verified != state.verified)
        history.push(new ArrayEdit(this, doc, label));
}

void Array32Editor::change(QByteArray bits, const QString &label)
{
    if (bits == state.bits)
        return;
    auto next = state;
    next.bits = std::move(bits);
    next.verified.reset();
    commit(next, label);
}

QString Array32Editor::documentName() const
{
    return filePath.isEmpty() ? tr("Untitled · MolFCN FPGA") : filePath;
}

void Array32Editor::error(const QString &message)
{
    if (qEnvironmentVariableIntValue("IFCN_NONINTERACTIVE"))
        qWarning().noquote() << message;
    else
        QMessageBox::warning(this, tr("FPGA Array"), message);
}

bool Array32Editor::recognizes(const QString &path)
{
    if (path.endsWith(".qll.gz", Qt::CaseInsensitive))
        return true;
    // Keep the 6.35 million sites out of the single-cell XML editor.
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly))
        return false;
    if (path.endsWith(".qll", Qt::CaseInsensitive)) {
        const auto header = f.peek(1024);
        return f.size() == 724508665 || (header.contains("Layoutwidth\" value=\"26731") &&
                                         header.contains("Layoutheight\" value=\"3890"));
    }
    return f.size() <= projectLimit && QJsonDocument::fromJson(f.readAll()).object()["model"] == "SIM7-Array32";
}

bool Array32Editor::load(const QString &path)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) {
        error(f.errorString());
        return false;
    }
    Document next;
    QByteArray digest;
    if (path.endsWith(".molfcn", Qt::CaseInsensitive)) {
        const auto data = f.read(projectLimit + 1);
        digest = QCryptographicHash::hash(data, QCryptographicHash::Sha256);
        const auto json = QJsonDocument::fromJson(data).object();
        const auto hex = json["configuration"].toString();
        const auto word = json["inputs"].toString();
        next.program = json["program"].toString();
        bool found = next.program.isEmpty();
        for (const auto &entry : array32().programs)
            found |= entry.name == next.program;
        if (f.size() > projectLimit || !f.atEnd() || json["version"].toDouble() != 1 || json["model"] != "SIM7-Array32" ||
            json["arraySha256"] != array32().sha256 || (json.contains("program") && !json["program"].isString()) ||
            !found || !validBits(hex) ||
            !QRegularExpression("^[0-9a-fA-F]{8}$").match(word).hasMatch() || word.size() != 8) {
            error(tr("Invalid configuration or incompatible FPGA layout."));
            return false;
        }
        next.bits = hex.toLatin1().toLower();
        next.inputs = word.toUInt(nullptr, 16);
        if (json.contains("ports")) {
            const auto ports = json["ports"].toObject();
            next.sourceFile = ports["source"].toString();
            if (!next.program.isEmpty() || next.sourceFile.isEmpty() ||
                QFileInfo(next.sourceFile).fileName() != next.sourceFile ||
                !readNames(ports["inputs"], next.inputNames) ||
                !readNames(ports["outputs"], next.outputNames, next.inputNames) ||
                next.outputNames.isEmpty()) {
                error(tr("Invalid FPGA port map."));
                return false;
            }
        }
    } else {
        const bool gzip = path.endsWith(".gz", Qt::CaseInsensitive);
        const auto digest = gzip ? array32().sha256 : array32().rawSha256;
        QCryptographicHash hash(QCryptographicHash::Sha256);
        QApplication::setOverrideCursor(Qt::WaitCursor);
        const bool valid = hash.addData(&f) && hash.result().toHex() == digest.toLatin1();
        QApplication::restoreOverrideCursor();
        if (!valid) {
            error(tr("This file does not match the original Array32 QLL layout."));
            return false;
        }
        // Geometry does not encode a program. Do not silently load a demo.
        next.bits = blankArray32();
    }
    projectFileDigest = digest;
    filePath = path;
    DesignFile::remember(path);
    history.clear();
    apply(next);
    emit documentReplaced();
    emit titleChanged();
    return true;
}

bool Array32Editor::saveAs(const QString &path)
{
    if (!path.endsWith(".molfcn", Qt::CaseInsensitive)) {
        error(tr("Save the FPGA design as a .molfcn project."));
        return false;
    }
    commitInputs();
    QJsonObject json{{"version", 1},
                     {"model", "SIM7-Array32"},
                     {"arraySha256", array32().sha256},
                     {"configuration", QString::fromLatin1(state.bits)},
                     {"program", state.program},
                     {"inputs", QString::number(state.inputs, 16).rightJustified(8, '0')}};
    if (!state.sourceFile.isEmpty())
        json["ports"] = QJsonObject{{"source", state.sourceFile},
                                    {"inputs", QJsonArray::fromStringList(state.inputNames)},
                                    {"outputs", QJsonArray::fromStringList(state.outputNames)}};
    try {
        const auto data = QJsonDocument(json).toJson();
        persist(path, data);
        projectFileDigest = QCryptographicHash::hash(data, QCryptographicHash::Sha256);
    } catch (const std::exception &e) {
        error(QString::fromUtf8(e.what()));
        return false;
    }
    filePath = path;
    DesignFile::remember(path);
    history.setClean();
    emit titleChanged();
    return true;
}

bool Array32Editor::save(bool choose)
{
    auto path = filePath;
    if (choose || !path.endsWith(".molfcn", Qt::CaseInsensitive)) {
        path = savePath(this, tr("Save FPGA Design"),
                        path.endsWith(".molfcn", Qt::CaseInsensitive) ? path : "Array32.molfcn",
                        tr("Molecular design (*.molfcn)"), "molfcn");
    } else if (!DesignFile::confirmSave(this, path, projectFileDigest)) {
        return false;
    }
    return !path.isEmpty() && saveAs(path);
}

bool Array32Editor::maybeSave()
{
    if (canceled) {
        // Keep the worker running until the user explicitly cancels it.
        const auto message = tr("Cancel the running operation before closing the design.");
        if (isVisible())
            statusBar()->showMessage(message, 5000);
        else
            error(QFileInfo(documentName()).fileName() + "\n" + message);
        return false;
    }
    if (exporting)
        return false;
    commitInputs();
    if (history.isClean())
        return true;
    auto answer = QMessageBox::question(
        this, tr("Save FPGA Design"), tr("Save changes to %1?").arg(QFileInfo(documentName()).fileName()),
        QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel, QMessageBox::Save);
    return answer == QMessageBox::Discard || (answer == QMessageBox::Save && save(false));
}

void Array32Editor::exportGeometry()
{
    const auto path = savePath(this, tr("Export fixed geometry only (725 MB)"), "array32.qll",
                               tr("Molecular layout (*.qll)"), "qll");
    if (path.isEmpty())
        return;
    QProgressDialog dialog(tr("Writing the fixed array without configuration bits…"), tr("Cancel"), 0,
                           array32().tileCount, this);
    dialog.setWindowModality(Qt::WindowModal);
    dialog.setAutoReset(false);
    dialog.setMinimumDuration(0);
    exporting = true;
    try {
        exportQll(path, [&](int n, int) {
            dialog.setValue(n);
            return !dialog.wasCanceled();
        });
    } catch (const std::exception &e) {
        if (!dialog.wasCanceled())
            error(QString::fromUtf8(e.what()));
    }
    exporting = false;
}

void Array32Editor::transferBits(bool write)
{
    const auto filter = tr("Hex configuration (*.hex)");
    if (write) {
        const auto path = savePath(this, tr("Export Configuration"), "array32.hex", filter, "hex");
        if (!path.isEmpty()) {
            try {
                persist(path, state.bits + '\n');
            } catch (const std::exception &e) {
                error(QString::fromUtf8(e.what()));
            }
        }
        return;
    }
    const auto path = QFileDialog::getOpenFileName(this, tr("Import Configuration"), {}, filter);
    if (path.isEmpty())
        return;
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly))
        return error(f.errorString());
    const auto bits = f.read(4096).trimmed();
    if (!f.atEnd() || !validBits(QString::fromLatin1(bits)))
        return error(tr("Expected 304 hexadecimal digits with bit 0 on the right."));
    commit({bits.toLower(), state.inputs, {}}, tr("Import Configuration"));
}
