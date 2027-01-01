#include "ui/mainwindow/MainWindow.h"
#include "ui/mainwindow/TabbedMainWindow.h"
#include "layout/FixedClock.h"
#include "ui/UiScale.h"
#include "ui/widgets/LayoutDialog.h"
#include <QFileInfo>
#include <QHeaderView>
#include <QPlainTextEdit>
#include <QRegularExpression>
#include <QSignalBlocker>
#include <QTableWidgetItem>
#include <algorithm>

namespace {
constexpr auto registerCutFlow = "sequential register-cut p&r v0";
constexpr auto cyclicFlow = "sampled-state physical-feedback p&r experiment v0";

QString mappingMetadataValue(const QMap<QString, QString> &metadata, const QStringList &keys)
{
    for (const QString &key : keys) {
        const auto it = metadata.constFind(key);
        if (it != metadata.constEnd() && !it.value().isEmpty()) {
            return it.value();
        }
    }
    return QString();
}

QString algorithmTitle(const QString &raw)
{
    const QString id = raw.toLower();
    if (id == "irregular" || id == "irregular clock" || id == "irregular-clock graph p&r")
        return LayoutMethods::title(LayoutMethod::Irregular);
    if (id == "multi_agent" || id == "multi-agent p&r")
        return LayoutMethods::title(LayoutMethod::MultiAgent);
    if (id.startsWith("regular_heuristic_") || id == "heuristic p&r algorithm")
        return LayoutMethods::title(LayoutMethod::Heuristic);
    // Preserve the provenance of archived layouts with relaxed input timing.
    if (id == "2ddwave_max_compaction")
        return QStringLiteral("2DDWave-LGD Max");
    if (id == "2ddwave_lgd_large")
        return LayoutMethods::title(LayoutMethod::Large2DDWave);
    if (id == "regular_2ddwave_2ddwave" || id == "normal_2ddwave" ||
        id.startsWith("normal graph draw algorithm based on graphviz"))
        return LayoutMethods::title(LayoutMethod::Fixed2DDWave);
    if (id == registerCutFlow)
        return LayoutMethods::title(LayoutMethod::RegisterCut);
    if (id == cyclicFlow)
        return LayoutMethods::title(LayoutMethod::CyclicFeedback);
    return raw;
}

QString compactArea(const QString &raw)
{
    static const QRegularExpression pattern(
        QStringLiteral(R"(^width:\s*(\d+),\s*height:\s*(\d+),\s*area:\s*(\d+)$)"));
    const auto match = pattern.match(raw);
    return match.hasMatch()
        ? MainWindow::tr("%1 × %2 = %3").arg(match.captured(1), match.captured(2), match.captured(3))
        : raw;
}

QString physicalCheckTitle(const QString &raw)
{
    const QString id = raw.toLower();
    if (id == "not_run") return MainWindow::tr("Not run");
    if (id == "passed_exhaustive") return MainWindow::tr("Passed (exhaustive)");
    if (id == "passed_sampled") return MainWindow::tr("Passed (sampled)");
    if (id == "passed_deterministic_32_vector_sample") return MainWindow::tr("Passed (32 vectors)");
    if (id == "failed_drc_only") return MainWindow::tr("Failed (DRC only)");
    return raw;
}

void appendIfPresent(QVector<QPair<QString, QString>> &rows,
                     const QString &label,
                     const QString &value)
{
    if (!value.isEmpty()) {
        rows.push_back({label, value});
    }
}

void appendNodeCounts(QVector<QPair<QString, QString>> &rows, const GateLevelMapping &mapping)
{
    rows.push_back({MainWindow::tr("Nodes"), QString::number(mapping.nodes.size())});
    rows.push_back({MainWindow::tr("Gates"), QString::number(mapping.logicGateCount())});
}

void appendSequentialInfo(QVector<QPair<QString, QString>> &rows,
                          const QMap<QString, QString> &metadata, int feedbackRoutes)
{
    const auto flow = metadata.value("flow").toLower();
    const auto mode = metadata.value("clocking mode");
    auto scheme = mappingMetadataValue(metadata, {"fixed clock template", "clock scheme"});
    if (scheme.isEmpty()) {
        if (mode == "use_fixed") scheme = "USE";
        else if (mode == "layout_driven_post_route" ||
                 (mode.isEmpty() && (flow == registerCutFlow || flow == cyclicFlow)))
            scheme = MainWindow::tr("Layout-driven");
        else scheme = mode;
    }
    appendIfPresent(rows, MainWindow::tr("II (epochs)"), metadata.value("initiation interval epochs"));
    appendIfPresent(rows, MainWindow::tr("Clock scheme"), scheme);

    // The exporter validates the full phase/epoch assignment. The reader
    // separately checks phase coverage and transitions on each ordered route.
    const auto check = metadata.value("phase validation");
    appendIfPresent(rows, MainWindow::tr("Phase check"), check == "passed" ? MainWindow::tr("Passed") : check);
    if (metadata.value("tile phase drc") == "passed")
        rows.push_back({MainWindow::tr("Tile phase DRC"), MainWindow::tr("Passed")});
    rows.push_back({MainWindow::tr("Feedback routes"), QString::number(feedbackRoutes)});
    appendIfPresent(rows, MainWindow::tr("State boundaries"), metadata.value("state boundaries"));
    appendIfPresent(rows, MainWindow::tr("Phase count"), metadata.value("phase count"));
    if (flow == registerCutFlow)
        rows.push_back({MainWindow::tr("State model"), MainWindow::tr("Abstract D/Q")});
    if (flow == cyclicFlow)
        rows.push_back({MainWindow::tr("State model"), MainWindow::tr("Physical feedback")});
    if (metadata.value("status").contains("state device uncharacterized", Qt::CaseInsensitive))
        rows.push_back({MainWindow::tr("State device"), MainWindow::tr("Uncharacterized")});

    const auto run = metadata.value("observed max same phase tile run");
    const auto limit = metadata.value("max same phase tiles");
    if (!run.isEmpty() && !limit.isEmpty())
        rows.push_back({MainWindow::tr("Same-phase run"), MainWindow::tr("%1 / %2 tiles").arg(run, limit)});
    appendIfPresent(rows, MainWindow::tr("Min. gate advance"), metadata.value("minimum gate advance epochs"));
    const auto align = metadata.value("state outputs aligned");
    if (align == "true" || align == "false")
        rows.push_back({MainWindow::tr("Align outputs"), align == "true" ? MainWindow::tr("Yes") : MainWindow::tr("No")});
}
} // namespace

void MainWindow::printToStatusBar(const QString &message)
{
    customStatusBar->addMessage(message);
}

qulonglong MainWindow::currentSceneCellCount() const
{
    if (scene != nullptr && scene->hasFastRender()) {
        qulonglong count = 0;
        for (const auto &layerCells : scene->fastCellsByLayer()) {
            count += static_cast<qulonglong>(layerCells.size());
        }
        return count;
    }

    qulonglong count = 0;
    // The document layers contain only cells. Labels and clock zones are
    // separate scene items and are never appended to these vectors.
    for (const auto &layerItems : layers) count += layerItems.size();
    return count;
}

bool MainWindow::refreshCellCount()
{
    if (!layoutInfoTable) return false;
    for (int row = 0; row < layoutInfoTable->rowCount(); ++row) {
        auto *metric = layoutInfoTable->item(row, 0);
        auto *value = layoutInfoTable->item(row, 1);
        if (!metric || !value) continue;
        if (metric->text() != tr("Cell count") && metric->text() != tr("Current cells")) continue;
        if (metric->text() == tr("Current cells") && gateLevelMapping && gateLevelMapping->overviewOnly())
            return true;
        const QString count = QString::number(currentSceneCellCount());
        if (count == value->text()) return true;
        // This numeric row never wraps. Ordinary model notifications cause
        // ResizeToContents to remeasure the whole dock twice per placement.
        {
            const QSignalBlocker blocker(layoutInfoTable->model());
            value->setText(count);
            value->setToolTip(QStringLiteral("<qt>%1</qt>").arg(count));
        }
        layoutInfoTable->viewport()->update(layoutInfoTable->visualItemRect(value));
        return true;
    }
    return false;
}

void MainWindow::setLayoutInfoRows(const QVector<QPair<QString, QString>> &rows)
{
    if (layoutInfoTable == nullptr) {
        return;
    }

    const bool firstPopulation = layoutInfoTable->rowCount() == 0;
    layoutInfoTable->setUpdatesEnabled(false);
    layoutInfoTable->clearContents();
    layoutInfoTable->setRowCount(rows.size());

    for (int row = 0; row < rows.size(); ++row) {
        const auto &[metric, raw] = rows[row];
        auto *metricItem = new QTableWidgetItem(metric);
        auto *valueItem = new QTableWidgetItem(raw);
        // Keep the original IFCN fields available even when the dock is narrow.
        QString tooltip = raw;
        if (metric == tr("Algorithm")) {
            valueItem->setText(algorithmTitle(raw));
        } else if (metric == tr("Nodes")) {
            tooltip = tr("All nodes in the mapped circuit, including inputs and fanouts.");
        } else if (metric == tr("Gates")) {
            tooltip = tr("AND, OR, MAJ and NOT gates in the mapped circuit.");
        } else if (metric == tr("Current cells") && raw == tr("Gate preview")) {
            tooltip = tr("Only the gate-level preview is available for this large layout. Individual cells are not loaded.");
        } else if (metric == tr("Clock check") && raw.startsWith(tr("Tile template"))) {
            tooltip = tr("Checks clock regions against the imported template. Individual cell overrides are excluded.");
        } else if (metric == tr("Clock matrix")) {
            tooltip = tr("The file stores one matrix that repeats across the layout.");
        } else if (metric == tr("Repeat crossings")) {
            tooltip = tr("Counts only crossings after the first between routes from the same pair of sources.");
        } else if (metric == tr("Circuit") || metric == tr("File") || metric == tr("Source")) {
            // IFCN files can refer to a source on a different operating system.
            // Keep the original path in the model and tooltip, showing just its filename.
            const QString name = QFileInfo(QString(raw).replace('\\', '/')).fileName();
            valueItem->setData(Qt::UserRole, name);
        } else if (metric == tr("Clock scheme") && raw.compare("irregular", Qt::CaseInsensitive) == 0) {
            valueItem->setText(tr("Random Clocking"));
        } else if (metric == tr("Area")) {
            valueItem->setText(compactArea(raw));
        } else if (metric == tr("Area reduction")) {
            tooltip = tr("Area saved from the initial routed grid during compaction.");
        } else if (metric == tr("Input sync")) {
            tooltip = tr("Checks whether primary inputs start in the same clock cycle.");
            if (raw == "Misaligned") {
                valueItem->setText(tr("Misaligned"));
                tooltip = tr("Inputs start in different cycles. Use this layout as a geometry preview only.");
            } else if (raw == "Aligned") {
                valueItem->setText(tr("Aligned"));
            }
        } else if (metric == tr("Grid mode")) {
            if (raw == "Automatic") valueItem->setText(tr("Automatic"));
            else if (raw == "Manual") valueItem->setText(tr("Manual"));
        } else if (metric == tr("Physical check")) {
            valueItem->setText(physicalCheckTitle(raw));
            tooltip = tr("The source IFCN file records %1.").arg(raw);
        } else if (metric == tr("II (epochs)")) {
            tooltip = tr("Initiation interval in clock epochs between successive iterations.");
        } else if (metric == tr("Phase check")) {
            tooltip = tr("The exporter recorded the phase and epoch constraint check as %1.").arg(raw);
        } else if (metric == tr("Tile phase DRC")) {
            tooltip = tr("The reader checked route tile phases, transitions and consecutive same-phase tiles.");
        } else if (metric == tr("Same-phase run")) {
            tooltip = tr("Longest observed run of consecutive tiles at one phase / configured limit.");
        } else if (metric == tr("Min. gate advance")) {
            tooltip = tr("Minimum advance in clock epochs at a gate.");
        } else if (metric == tr("Align outputs")) {
            tooltip = tr("Whether the solver was required to align state outputs.");
        } else if (metric == tr("State device")) {
            tooltip = tr("Multi-cycle physical state transitions and retention have not been verified.");
        }
        valueItem->setToolTip(QStringLiteral("<qt>%1</qt>").arg(tooltip.toHtmlEscaped()));
        metricItem->setFlags(metricItem->flags() & ~Qt::ItemIsEditable);
        valueItem->setFlags(valueItem->flags() & ~Qt::ItemIsEditable);
        metricItem->setTextAlignment(Qt::AlignLeft | Qt::AlignVCenter);
        valueItem->setTextAlignment(Qt::AlignLeft | Qt::AlignVCenter);
        layoutInfoTable->setItem(row, 0, metricItem);
        layoutInfoTable->setItem(row, 1, valueItem);
    }

    // Restyle the existing rows without discarding the current mapping or I/O preview.
    const auto refresh = [table = layoutInfoTable] {
        for (int row = 0; row < table->rowCount(); ++row) {
            auto *metric = table->item(row, 0);
            metric->setForeground(UiScale::color(QColor("#52647a")));
            auto *value = table->item(row, 1);
            if (metric->text() == tr("Input sync") && value->text() == tr("Misaligned")) {
                value->setForeground(UiScale::color(QColor("#c44929")));
            }
        }
        table->verticalHeader()->setMinimumSectionSize(UiScale::px(22));
        table->resizeRowsToContents();
    };
    if (firstPopulation) UiScale::onChanged(layoutInfoTable, refresh);
    else refresh();
    layoutInfoTable->setUpdatesEnabled(true);
}

void MainWindow::refreshLayoutInfoPanel()
{
    if (isGatePreview()) {
        updateLayoutInfoFromMapping(*gateLevelMapping);
        return;
    }
    if (view != nullptr) {
        view->setEmptyStateVisible(!currentCanvasHasItemsOrData());
    }
    QVector<QPair<QString, QString>> rows;
    rows.push_back({tr("Mode"), tr("Manual design")});
    if (!curFile.isEmpty() && curFile != tr("Unnamed")) {
        rows.push_back({tr("File"), curFile});
    }
    rows.push_back({tr("Cell count"), QString::number(currentSceneCellCount())});
    rows.push_back({tr("Layers"), QString::number(layers.size())});
    if (scene != nullptr) {
        rows.push_back({tr("Clock regions"), QString::number(scene->clockRegions().size())});
    }
    setLayoutInfoRows(rows);
}

void MainWindow::updateLayoutInfoFromMapping(const GateLevelMapping &mapping)
{
    if (view != nullptr) {
        view->setEmptyStateVisible(!currentCanvasHasItemsOrData());
    }
    QVector<QPair<QString, QString>> rows;
    appendIfPresent(rows, tr("Algorithm"), mappingMetadataValue(mapping.metadata, {
        QStringLiteral("algorithm"), QStringLiteral("flow"), QStringLiteral("designed by")
    }));
    const bool sequential = mapping.resolvedMappingMode() == MappingMode::Sequential;
    // Only clock changes invalidate the file's phase check. Compare the
    // actual zones so unrelated edits and undo preserve valid results.
    const bool inspectClocks = !sequential && !mapping.overviewOnly() && scene
                           && mapping.metadata.value("algorithm") == "2ddwave_lgd_large";
    const auto regions = inspectClocks ? scene->clockRegions() : QVector<QCADScene::ClockRegionRecord>{};
    const bool edited = inspectClocks && (regions.size() != mapping.coordPhaseMap.size()
        || std::any_of(regions.cbegin(), regions.cend(), [&](const auto &zone) {
            const auto tile = clockRegionGridCoord(zone) - GateLevelMapping::clockGridOrigin();
            return mapping.coordPhaseMap.value(tile, -1) != zone.phase;
        }));
    const auto currentScheme = [&]() -> QString {
        if (regions.isEmpty()) return tr("None");
        const auto *button = clockSchemeGroup->checkedButton();
        const auto name = button ? button->text() : QString();
        const auto preset = FixedClock::scheme(name);
        if (!preset && name != tr("ONE-D")) return tr("Custom");
        // A manually edited zone can leave the previous preset selected.
        int pattern[4][4];
        if (preset) {
            GridChessboard board(*preset, {0,0}, {4,4});
            for (int y = 0; y < 4; ++y)
                for (int x = 0; x < 4; ++x) pattern[y][x] = board.getCoorPos_Phase(x, y) - 1;
        }
        for (const auto &zone : regions) {
            const auto pos = clockRegionGridCoord(zone);
            const int x = (pos.x() % 4 + 4) % 4, y = (pos.y() % 4 + 4) % 4;
            if (zone.phase != (preset ? pattern[y][x] : x)) return tr("Custom");
        }
        return name;
    };
    int feedbackRoutes = 0;
    for (auto distance : mapping.routeIterationDistances)
        if (distance > 0) ++feedbackRoutes;
    appendIfPresent(rows, tr("Circuit"), mapping.circuitName);
    appendNodeCounts(rows, mapping);
    if (sequential) appendSequentialInfo(rows, mapping.metadata, feedbackRoutes);
    appendIfPresent(rows, tr("Area"), mappingMetadataValue(mapping.metadata, {QStringLiteral("layout area")}));
    appendIfPresent(rows, tr("Area reduction"), mapping.metadata.value("area reduction"));
    if (!edited) appendIfPresent(rows, tr("Input sync"), mapping.metadata.value("input sync"));
    appendIfPresent(rows, tr("Physical check"), mapping.metadata.value("physical output check"));
    rows.push_back({tr("Current cells"), mapping.overviewOnly()
                    ? tr("Gate preview") : QString::number(currentSceneCellCount())});
    if (edited) {
        rows.push_back({tr("Clock scheme"), currentScheme()});
        appendIfPresent(rows, tr("Source clock scheme"), mapping.metadata.value("clock scheme"));
    } else if (!sequential) {
        appendIfPresent(rows, tr("Clock scheme"), mapping.metadata.value("clock scheme"));
    }
    if (const int period = mapping.clockPeriodSize(); !edited && period)
        rows.push_back({tr("Clock matrix"), tr("%1 × %1").arg(period)});
    appendIfPresent(rows, tr("Grid mode"), mappingMetadataValue(mapping.metadata, {"grid mode"}));
    appendIfPresent(rows, tr("Search grid"), mappingMetadataValue(mapping.metadata, {"search grid"}));
    appendIfPresent(rows, tr("Pattern offset"), mappingMetadataValue(mapping.metadata, {"pattern offset", "use pattern offset"}));
    appendIfPresent(rows, tr("Grid trials"), mappingMetadataValue(mapping.metadata, {"grid trials"}));
    if (!sequential && !edited) appendIfPresent(rows, tr("Phase count"), mapping.metadata.value("phase count"));
    const auto mappingTime = mapping.metadata.value("mapping and export time");
    appendIfPresent(rows, mappingTime.isEmpty() ? tr("Run time") : tr("Placement and routing"),
                    mappingMetadataValue(mapping.metadata, {"run time", "runtime"}));
    appendIfPresent(rows, tr("Mapping and export"), mappingTime);
    appendIfPresent(rows, tr("Layout loading"), mapping.metadata.value("load time"));
    rows.push_back({tr("Mode"), tr("Mapped .ifcn")});
    QString mappingMode = sequential ? tr("Sequential") : tr("Combinational");
    if (!mapping.hasExplicitMappingMode()) {
        mappingMode += sequential ? tr(" (legacy inferred)") : tr(" (legacy default)");
    }
    rows.push_back({tr("Mapping mode"), mappingMode});
    if (!sequential) rows.push_back({tr("Feedback routes"), QString::number(feedbackRoutes)});
    appendIfPresent(rows, tr("I/O"), mappingMetadataValue(mapping.metadata, {QStringLiteral("input/output")}));
    appendIfPresent(rows, tr("Edges"), mappingMetadataValue(mapping.metadata, {QStringLiteral("edges number")}));
    appendIfPresent(rows, tr("Layers"), mappingMetadataValue(mapping.metadata, {QStringLiteral("total layers")}));
    appendIfPresent(rows, tr("Mapped sites"), mappingMetadataValue(mapping.metadata, {
        QStringLiteral("mapped unique xy sites"),
        QStringLiteral("mapped qca cells"),
        QStringLiteral("cell count"),
    }));
    appendIfPresent(rows, tr("Cross"), mappingMetadataValue(mapping.metadata, {QStringLiteral("cross count")}));
    appendIfPresent(rows, tr("Repeat crossings"), mapping.metadata.value("repeat crossings"));
    if (!edited) {
        appendIfPresent(rows, tr("Critical path"), mappingMetadataValue(mapping.metadata, {QStringLiteral("critical path")}));
        appendIfPresent(rows, tr("Clocks"), mappingMetadataValue(mapping.metadata, {QStringLiteral("clocks")}));
    }

    const QString consistency = mappingMetadataValue(mapping.metadata, {
        QStringLiteral("clock scheme consistency"),
        QStringLiteral("random phase scheme consistency"),
        QStringLiteral("2ddwave template consistency"),
    });
    const QString conflicts = mappingMetadataValue(mapping.metadata, {
        QStringLiteral("clock scheme conflicts"),
        QStringLiteral("random phase scheme conflicts"),
        QStringLiteral("2ddwave template conflicts"),
    });
    if (edited) {
        rows.push_back({tr("Clock check"), tr("Not run")});
    } else if (!consistency.isEmpty()) {
        QString value = consistency;
        if (consistency == "success") value = tr("success");
        else if (consistency == "failed") value = tr("failed");
        else if (consistency == "disabled") value = tr("disabled");
        if (!conflicts.isEmpty()) {
            value += tr(" (%1 conflicts)").arg(conflicts);
        }
        if (mapping.metadata.contains("2ddwave template consistency"))
            value = tr("Tile template") + QStringLiteral(" · ") + value;
        rows.push_back({tr("Clock check"), value});
    }

    rows.push_back({tr("Routes"), QString::number(mapping.routes.size())});
    if (!mapping.overviewOnly() || !mapping.clockPeriodSize())
        rows.push_back({tr("Clock tiles"), QString::number(inspectClocks ? regions.size() : mapping.coordPhaseMap.size())});

    setLayoutInfoRows(rows);
}

void MainWindow::updateLayoutInfoAfterIoContraction(const CellLevelIoContractionStats &stats)
{
    if (view != nullptr) {
        view->setEmptyStateVisible(!currentCanvasHasItemsOrData());
    }

    QVector<QPair<QString, QString>> rows;
    rows.push_back({tr("Mode"), tr("Cell-level IO contracted")});
    if (!curFile.isEmpty() && curFile != tr("Unnamed")) {
        rows.push_back({tr("Source"), curFile});
    }
    const bool mappedSource = gateLevelMapping != nullptr &&
        QFileInfo(curFile).suffix().compare(QStringLiteral("ifcn"), Qt::CaseInsensitive) == 0 &&
        !gateLevelMapping->metadata.isEmpty();
    if (mappedSource) {
        appendIfPresent(rows, tr("Algorithm"), mappingMetadataValue(gateLevelMapping->metadata, {
            QStringLiteral("algorithm"), QStringLiteral("flow"), QStringLiteral("designed by")
        }));
        appendIfPresent(rows, tr("Circuit"), gateLevelMapping->circuitName);
        appendNodeCounts(rows, *gateLevelMapping);
        QString mappingMode =
            gateLevelMapping->resolvedMappingMode() == MappingMode::Sequential
                ? tr("Sequential") : tr("Combinational");
        if (!gateLevelMapping->hasExplicitMappingMode()) {
            mappingMode += tr(" (legacy)");
        }
        rows.push_back({tr("Mapping mode"), mappingMode});
        appendIfPresent(rows, tr("Edges"), mappingMetadataValue(
                            gateLevelMapping->metadata, {QStringLiteral("edges number")}));
    }
    rows.push_back({tr("Cells"), tr("%1 -> %2").arg(stats.cellsBefore).arg(stats.cellsAfter)});
    rows.push_back({tr("Removed"), QString::number(stats.removedCells)});
    rows.push_back({tr("I/O"), tr("%1 / %2").arg(stats.inputCount).arg(stats.outputCount)});
    rows.push_back({tr("Moved I/O"), tr("%1 / %2").arg(stats.movedInputs).arg(stats.movedOutputs)});
    rows.push_back({tr("Skipped I/O"), QString::number(stats.skippedPorts)});
    rows.push_back({tr("Cross-edge I/O"), QString::number(stats.crossoverEdgePorts)});
    rows.push_back({tr("Removed crossover cells"), QString::number(stats.removedCrossoverCells)});
    rows.push_back({tr("Compacted wire bends"), QString::number(stats.compactedDoglegs)});
    rows.push_back({tr("Centered wire fanouts"), QString::number(stats.centeredFanouts)});
    rows.push_back({tr("Removed grid rows / columns"), tr("%1 / %2")
                        .arg(stats.compactedGridRows)
                        .arg(stats.compactedGridColumns)});
    rows.push_back({tr("Removed route cells"), QString::number(stats.removedRouteCells)});
    rows.push_back({tr("Layers"), QString::number(stats.nonEmptyLayers)});
    rows.push_back({tr("Grid span (W x H)"), tr("%1 x %2 grids")
                        .arg(stats.widthInGrids).arg(stats.heightInGrids)});
    rows.push_back({tr("Occupied area"), tr("%1 x %2 = %3 grids")
                        .arg(stats.widthInGrids)
                        .arg(stats.heightInGrids)
                        .arg(stats.occupiedArea())});
    rows.push_back({tr("Crossover cells"), QString::number(stats.crossoverCells)});
    rows.push_back({tr("Clock regions"), QString::number(
                        scene != nullptr ? scene->clockRegions().size() : 0)});
    if (mappedSource) {
        appendIfPresent(rows, tr("Critical path"), mappingMetadataValue(
                            gateLevelMapping->metadata, {QStringLiteral("critical path")}));
        appendIfPresent(rows, tr("Clock scheme"), mappingMetadataValue(
                            gateLevelMapping->metadata, {QStringLiteral("clock scheme")}));
    }
    rows.push_back({tr("Save policy"), tr("New .qca required")});
    setLayoutInfoRows(rows);
}

void MainWindow::setInputNames(const QVector<QString> &names)
{
    inputname = names;
    emit savedinputname(inputname);
}

QString MainWindow::currentFilePath() const
{
    return curFile;
}

void MainWindow::markDesignModified()
{
    setWindowModified(true);
    updateUi();
    analysisDesignChanged();
    emit designEdited();
}

void MainWindow::setDirty(bool on)
{
    canAppendCellToSnapshot = false;
    if (isBatchUpdating) {
        if (on) {
            batchDirtyPending = true;
        }
        return;
    }
    if (!on) {
        savedSnapshotIndex = undoSnapshotIndex;
        setWindowModified(false);
        updateUi();
        return;
    }
    markDesignModified();
    const bool mappedIfcn = QFileInfo(curFile).suffix().compare(QStringLiteral("ifcn"), Qt::CaseInsensitive) == 0 &&
                            gateLevelMapping != nullptr &&
                            !gateLevelMapping->metadata.isEmpty();
    if (mappedIfcn) updateLayoutInfoFromMapping(*gateLevelMapping);
    else refreshLayoutInfoPanel();
}

void MainWindow::updateUi()
{
    // A saved gate layout can still be exported as a cell-level QCA file.
    const bool canExportMapping = gateLevelMapping && !isGatePreview() && !curFile.isEmpty() &&
                                  gateLevelMapping->currentMappingFilePath == curFile;
    saveAction->setEnabled(canExportMapping || isWindowModified() ||
                           verilogSourceEditor->document()->isModified());
    if (tabHost) tabHost->updateTabTitle(this, curFile.isEmpty() ? verilogSourceFilePath : curFile);
}
void MainWindow::toggleStatusBar(bool checked)
{
    if (checked) {
        customStatusBar->show();
    } else {
        customStatusBar->hide();
    }
}
