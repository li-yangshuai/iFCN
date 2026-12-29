#include "waveformwindow.h"
#include "plotWidget.h"
#include "ui/UiScale.h"
#include "ui/mainwindow/DesignFile.h"

#include <QAction>
#include <QComboBox>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QHeaderView>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QPainter>
#include <QPdfWriter>
#include <QResizeEvent>
#include <QSettings>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QSplitter>
#include <QToolBar>
#include <QToolButton>
#include <QTreeWidget>
#include <QVBoxLayout>

namespace {
constexpr auto recentWaveforms = "files/recentWaveforms";
enum class Tool { Wave, Open, Export, Signals, Search, Plus, Minus, Fit, Back, Forward, Prev, Next };

QIcon icon(Tool tool)
{
    QPixmap image(48, 48);
    image.fill(Qt::transparent);
    QPainter p(&image);
    p.scale(2, 2);
    p.setRenderHint(QPainter::Antialiasing);
    const QColor ink = UiScale::color(QColor("#294989"));
    p.setPen(QPen(ink, 1.8, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    switch (tool) {
    case Tool::Wave:
        p.drawPolyline(QPolygon({{1,16},{5,16},{5,5},{12,5},{12,18},{18,18},{18,9},{23,9}}));
        break;
    case Tool::Open:
        p.drawPolyline(QPolygon({{3,18},{3,5},{9,5},{11,8},{20,8},{20,11}}));
        p.drawPolygon(QPolygon({{3,19},{6,11},{22,11},{19,19}}));
        break;
    case Tool::Export:
        p.setBrush(ink);
        p.drawPolygon(QPolygon({{3,3},{17,3},{21,7},{21,21},{3,21}}));
        p.fillRect(7,3,9,6,Qt::white);
        p.fillRect(7,13,10,8,Qt::white);
        p.drawLine(13,4,13,7);
        break;
    case Tool::Signals:
        for (int y : {6,12,18}) {
            const int x = y == 12 ? 15 : 9;
            p.drawLine(3,y,x-3,y);
            p.drawEllipse(QPoint(x,y),2,2);
            p.drawLine(x+3,y,21,y);
        }
        break;
    case Tool::Search:
    case Tool::Plus:
    case Tool::Minus:
        p.drawEllipse(QPoint(10,10),7,7);
        p.drawLine(15,15,21,21);
        if (tool != Tool::Search) p.drawLine(7,10,13,10);
        if (tool == Tool::Plus) p.drawLine(10,7,10,13);
        break;
    case Tool::Fit:
        p.drawLine(12,12,19,12);
        p.drawLine(12,12,5,12);
        for (int side : {0,1}) {
            p.drawLine(2,5,2,19);
            p.drawPolyline(QPolygon({{9,8},{5,12},{9,16}}));
            if (!side) { p.translate(24,0); p.scale(-1,1); }
        }
        break;
    case Tool::Back:
    case Tool::Forward:
    case Tool::Prev:
    case Tool::Next:
        if (tool == Tool::Back || tool == Tool::Prev) { p.translate(24,0); p.scale(-1,1); }
        if (tool == Tool::Next || tool == Tool::Prev) {
            p.setBrush(ink);
            p.drawPolygon(QPolygon({{5,4},{14,12},{5,20}}));
            p.drawLine(19,4,19,20);
        } else {
            p.drawLine(3,12,19,12);
            p.drawPolyline(QPolygon({{14,7},{19,12},{14,17}}));
        }
        break;
    }
    image.setDevicePixelRatio(2);
    return QIcon(image);
}

template <typename T>
void setToolIcon(T *target, Tool tool)
{
    UiScale::onChanged(target, [target, tool] { target->setIcon(icon(tool)); });
}

QLabel *plainLabel(const QString &text, QWidget *parent)
{
    auto *label = new QLabel(text, parent);
    label->setTextFormat(Qt::PlainText);
    return label;
}

QString waveformStyle(int scale)
{
    return UiScale::style(R"(
        QLabel, QToolButton, QTreeWidget, QLineEdit, QComboBox, QSpinBox { font-size: @uiFont; }
        QWidget#waveTitle { background: @tabActive; border-bottom: 1px solid #d9dfe6; }
        QWidget#waveTitle QLabel { background: transparent; color: #344355; }
        QWidget#waveTitle QLabel#waveFile, QWidget#waveTitle QLabel#analysisCaption {
            font-weight: 500; padding: 4px 6px; }
        QWidget#waveTitle QLabel#waveIcon { padding: 5px 3px 5px 9px; }
        QWidget#waveTitle QToolButton { min-height: 18px; margin-left: 8px; }
        QWidget#waveTitle QToolButton:checked { color: #144d81; background: #dbeaff; }
        QWidget#waveTitle QWidget#analysisRun { background: transparent; }
        QWidget#waveTitle QWidget#analysisRun QToolButton {
            font-weight: 500; color: #144d81; margin-right: 8px; }
        QWidget#waveTitle QLabel#analysisWarning, QLabel#analysisWarning {
            color: #a64b0c; padding: 4px; font-weight: 500; }
        QTreeWidget#waveParameters { border: 0; background: #f5f6f8; }
        QTreeWidget#waveParameters::item { padding: 6px 5px; }
        QTreeWidget#waveParameters::item:has-children { background: #e2e7ed; }
        QToolBar#waveToolbar { border: 0; spacing: 2px; padding: 3px 6px; }
        QToolBar#waveToolbar QToolButton, QToolButton#markerB {
            border: 1px solid transparent; border-radius: 3px;
            min-height: 22px; padding: 1px 4px; }
        QToolBar#waveToolbar QToolButton:hover, QToolButton#markerB:hover { background: #e2e7ed; }
        QToolBar#waveToolbar QToolButton:pressed, QToolButton#markerB:checked {
            background: #dbeaff; border-color: @accent; }
        QToolBar#waveToolbar QToolButton:disabled { color: #8995a3; }
        QToolBar#waveToolbar QToolButton#qt_toolbar_ext_button { padding: 0; border: none; }
        QToolBar#waveToolbar QToolButton#signalPicker { padding-right: 13px; }
        QToolButton::menu-indicator { subcontrol-position: right center; right: 2px; }
        QToolBar#waveToolbar::separator { background: #b9c3cf; width: 1px; margin: 3px 4px; }
        QLineEdit#waveSearch, QComboBox#waveFormat, QSpinBox {
            background: @input; border: 1px solid #b9c3cf;
            border-radius: 3px; padding: 1px 4px; min-height: 21px; }
        QLineEdit#waveSearch:focus, QComboBox#waveFormat:focus, QSpinBox:focus { border-color: @accent; }
        QComboBox::drop-down, QSpinBox::up-button, QSpinBox::down-button { width: 16px; }
        QSpinBox:disabled { color: #8995a3; background: #f5f6f8; }
        QWidget#waveFooter { background: #f5f6f8; border-top: 1px solid #b9c3cf; }
        QWidget#waveFooter QLabel { background: transparent; }
        QToolButton#markerB { border-color: #b9c3cf; padding: 0 6px; }
        QSpinBox#cursorA { border-left: 3px solid #e2b726; }
        QSpinBox#cursorB:enabled { border-left: 3px solid #37ccdf; }
    )", scale);
}
}

void WaveformWindow::openStandalone(const QString &filePath)
{
    auto *viewer = new WaveformWindow(nullptr, filePath);
    viewer->setAttribute(Qt::WA_DeleteOnClose);
    viewer->show();
}

void WaveformWindow::populateRecentFiles(QMenu *menu)
{
    menu->clear();
    for (const auto &path : UiScale::settings().value(recentWaveforms).toStringList()) {
        const QFileInfo info(path);
        if (!info.isFile()) continue;
        const auto name = info.fileName() + "  ·  " + info.dir().dirName();
        auto *open = menu->addAction(QString(name).replace('&', "&&"));
        open->setStatusTip(path);
        connect(open, &QAction::triggered, menu, [path] { openStandalone(path); });
    }
    if (menu->isEmpty()) menu->addAction(tr("No recent waveforms"))->setEnabled(false);
}

WaveformWindow::WaveformWindow(QWidget *parent, const QString &filePath, Qt::WindowFlags flags)
    : QMainWindow(parent, flags)
{
    setObjectName("waveformWindow");
    // QMainWindow adds Qt::Window even for a child. An energy run embeds
    // its waveform as a page inside the results dialog.
    if (!(flags & Qt::Window)) setWindowFlags(Qt::Widget);
    setWindowTitle(tr("Waveform · iFCN"));
    if (isWindow()) UiScale::installZoomShortcuts(this);
    plot = new PlotWidget(this);
    createTools();
    resize(UiScale::windowSize(this, {1440, 900}));
    connect(plot, &PlotWidget::changed, this, &WaveformWindow::updateReadouts);
    QString error;
    if (!loadFile(filePath, &error)) {
        fileLabel->setText(QFileInfo(filePath).fileName());
        fileLabel->setToolTip(error);
        plot->setToolTip(error);
        updateReadouts();
        qWarning("Cannot load waveform: %s", qPrintable(error));
    }
}

void WaveformWindow::createTools()
{
    auto *body = new QWidget(this);
    // The wide header's minimum width must not block the resize event that
    // folds it and the parameter pane on a smaller screen.
    body->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    body->setMinimumWidth(360);
    setCentralWidget(body);
    auto *layout = new QVBoxLayout(body);
    layout->setContentsMargins(0,0,0,0);
    layout->setSpacing(0);
    auto *title = new QWidget(body);
    title->setObjectName("waveTitle");
    auto *top = new QHBoxLayout(title);
    top->setSpacing(0);
    mark = new QLabel(title);
    mark->setObjectName("waveIcon");
    top->addWidget(mark);
    fileLabel = plainLabel({}, title);
    fileLabel->setObjectName("waveFile");
    fileLabel->setMinimumWidth(1); // A long path must not prevent the window from shrinking.
    top->addWidget(fileLabel, 1);
    count = plainLabel({}, title);
    top->addWidget(count);
    parametersButton = new QToolButton(title);
    parametersButton->setObjectName("waveParametersButton");
    parametersButton->setText(tr("Signal Details"));
    parametersButton->setToolTip(tr("Show or hide the sample range, signal limits and cursor values."));
    parametersButton->setCheckable(true);
    parametersButton->setChecked(UiScale::settings().value("waveform/parameters", true).toBool());
    top->addWidget(parametersButton);
    layout->addWidget(title);

    tools = new QToolBar(body);
    tools->setObjectName("waveToolbar");
    tools->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    auto *open = new QToolButton(tools);
    setToolIcon(open, Tool::Open);
    open->setText(tr("Open waveform"));
    open->setShortcut(QKeySequence::Open);
    open->setToolTip(tr("Open a .rst simulation waveform (%1)").arg(open->shortcut().toString(QKeySequence::NativeText)));
    connect(open, &QToolButton::clicked, this, [this] {
        const auto name = QFileDialog::getOpenFileName(this, tr("Open waveform"),
                              QFileInfo(source).absolutePath(), tr("Simulation results (*.rst)"));
        if (name.isEmpty()) return;
        // A design tab owns its simulation viewer. Keep imported traces separate.
        if (parentWidget()) {
            openStandalone(name);
            return;
        }
        QString error;
        if (!loadFile(name, &error)) QMessageBox::warning(this, tr("Open waveform"), error);
    });
    tools->addWidget(open);
    auto *save = new QToolButton(tools);
    setToolIcon(save, Tool::Export);
    save->setText(tr("Export waveform"));
    save->setToolTip(tr("Save the waveform as PNG or SVG, or capture the entire window."));
    save->setPopupMode(QToolButton::InstantPopup);
    auto *exports = new QMenu(save);
    auto *image = exports->addAction(tr("Save waveform image…"), this, [this] { chooseExport(false); });
    image->setShortcut(QKeySequence::Save);
    addAction(image);
    exports->addAction(tr("Save window screenshot…"), this, [this] { chooseExport(true); });
    save->setMenu(exports);
    tools->addWidget(save);
    tools->addSeparator();
    search = new QLineEdit(tools);
    search->setObjectName("waveSearch");
    // Both embedded icons must fit the edit field, even in a child result window.
    search->setStyleSheet("QAbstractButton { min-height: 0; padding: 0; border: none; }");
    search->setAccessibleName(tr("Filter signals"));
    search->setToolTip(tr("Filter visible signals by name. Clear the filter to restore the list."));
    search->setClearButtonEnabled(true);
    auto *searchAction = new QAction(search);
    searchAction->setToolTip(search->toolTip());
    setToolIcon(searchAction, Tool::Search);
    search->addAction(searchAction, QLineEdit::LeadingPosition);
    connect(search, &QLineEdit::textChanged, plot, &PlotWidget::setFilter);
    tools->addWidget(search);
    picker = new QToolButton(tools);
    picker->setObjectName("signalPicker");
    picker->setText(tr("Signals"));
    setToolIcon(picker, Tool::Signals);
    picker->setToolTip(tr("Choose visible signals"));
    picker->setPopupMode(QToolButton::InstantPopup);
    auto *menu = new QMenu(picker);
    picker->setMenu(menu);
    tools->addWidget(picker);
    connect(menu, &QMenu::aboutToShow, this, [this, menu] { populateSignalMenu(menu); });
    hideTrace = new QAction(tr("Hide selected signal"), this);
    hideTrace->setObjectName("waveHide");
    hideTrace->setShortcut(QKeySequence::Delete);
    connect(hideTrace, &QAction::triggered, plot, [this] { plot->setTraceVisible(plot->currentTrace(), false); });
    plot->addAction(hideTrace);
    hideTrace->setShortcutContext(Qt::WidgetWithChildrenShortcut);
    showAll = new QAction(tr("Show all signals"), this);
    showAll->setObjectName("waveShowAll");
    connect(showAll, &QAction::triggered, this, [this] {
        search->clear();
        plot->setAllVisible(true);
    });

    // Keep custom widgets ahead of actions that can move to the overflow menu.
    format = new QComboBox(tools);
    format->setObjectName("waveFormat");
    format->setAccessibleName(tr("Waveform display mode"));
    format->addItems({tr("Analog"),tr("Logic")});
    connect(format, QOverload<int>::of(&QComboBox::currentIndexChanged), plot, [this](int index) {
        plot->setLogic(index == 1);
    });
    tools->addWidget(format);

    const auto button = [&](Tool tool, const char *id, const QString &name, const QString &tip, auto fn) {
        auto *action = tools->addAction(name, plot, fn);
        setToolIcon(action, tool);
        action->setObjectName(id);
        action->setToolTip(tip);
        return action;
    };
    tools->addSeparator();
    zoomIn = button(Tool::Plus, "waveZoomIn", tr("Zoom in"), tr("Zoom in around cursor A (+)"),
                    [this] { plot->zoom(0.5); });
    zoomOut = button(Tool::Minus, "waveZoomOut", tr("Zoom out"), tr("Zoom out to see more samples (−)"),
                     [this] { plot->zoom(2); });
    fit = button(Tool::Fit, "waveFit", tr("Fit"), tr("Fit all samples in the waveform view (F)"), &PlotWidget::fit);
    fit->setShortcut(Qt::Key_F);
    fitButton = qobject_cast<QToolButton *>(tools->widgetForAction(fit));
    tools->addSeparator();
    prevEdge = button(Tool::Prev, "wavePrevEdge", tr("Previous edge"),
                      tr("Move cursor A to the previous transition on the selected signal (Shift+Left)"),
                      [this] { plot->jumpEdge(-1); });
    nextEdge = button(Tool::Next, "waveNextEdge", tr("Next edge"),
                      tr("Move cursor A to the next transition on the selected signal (Shift+Right)"),
                      [this] { plot->jumpEdge(1); });
    panSeparator = tools->addSeparator();
    back = button(Tool::Back, "wavePanLeft", tr("Pan left"), tr("Show earlier samples (Ctrl+Left)"), [this] { plot->pan(-1); });
    forward = button(Tool::Forward, "wavePanRight", tr("Pan right"), tr("Show later samples (Ctrl+Right)"), [this] { plot->pan(1); });
    layout->addWidget(tools);
    auto *splitter = new QSplitter(Qt::Horizontal, body);
    splitter->setChildrenCollapsible(false);
    splitter->addWidget(plot);
    splitter->setStretchFactor(0, 1);
    parameters = new QTreeWidget(splitter);
    parameters->setObjectName("waveParameters");
    parameters->setColumnCount(2);
    parameters->setSelectionMode(QAbstractItemView::NoSelection);
    parameters->setHeaderHidden(true);
    parameters->header()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    parameters->setRootIsDecorated(false);
    parameters->setItemsExpandable(false);
    parameters->setIndentation(0);
    parameters->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    parameters->setTextElideMode(Qt::ElideMiddle);
    const auto group = [this](const QString &title, const QStringList &labels) {
        auto *section = new QTreeWidgetItem(parameters, {title});
        section->setFirstColumnSpanned(true);
        for (const auto &label : labels) {
            auto *row = new QTreeWidgetItem(section, {label});
            row->setTextAlignment(1, Qt::AlignRight | Qt::AlignVCenter);
        }
        section->setExpanded(true);
        return section;
    };
    captureGroup = group(tr("Waveform"), {tr("Samples"), tr("Visible range"), tr("Signals"), tr("Hold step")});
    captureGroup->child(3)->setHidden(true);
    signalGroup = group(tr("Selected signal"), {tr("Name"), tr("Minimum"), tr("Maximum"),
                                                tr("Cursor A"), tr("Marker B"), tr("Sample interval")});
    connect(parametersButton, &QToolButton::toggled, parameters, &QWidget::setVisible);
    connect(parametersButton, &QToolButton::clicked, this, [](bool checked) {
        UiScale::settings().setValue("waveform/parameters", checked);
    });
    layout->addWidget(splitter, 1);

    auto *footer = new QWidget(body);
    footer->setObjectName("waveFooter");
    auto *bottom = new QHBoxLayout(footer);
    const auto spin = [footer](const char *id) {
        auto *field = new QSpinBox(footer);
        field->setObjectName(id);
        field->setKeyboardTracking(false);
        field->setAlignment(Qt::AlignRight);
        return field;
    };
    cursorLabel = plainLabel(tr("Cursor A"), footer);
    bottom->addWidget(cursorLabel);
    cursorA = spin("cursorA");
    cursorA->setAccessibleName(tr("Cursor A sample index"));
    cursorA->setToolTip(tr("Enter a sample index or click the waveform to move cursor A."));
    bottom->addWidget(cursorA);
    connect(cursorA, QOverload<int>::of(&QSpinBox::valueChanged), plot, &PlotWidget::setCursorA);
    marker = new QAction(tr("Marker B"), this);
    marker->setObjectName("waveMarker");
    marker->setToolTip(tr("Measure the interval from cursor A to marker B. Shift-click the waveform to place B."));
    marker->setCheckable(true);
    marker->setShortcut(Qt::Key_B);
    auto *b = new QToolButton(footer);
    b->setObjectName("markerB");
    b->setAccessibleName(tr("Marker B"));
    b->setDefaultAction(marker);
    connect(marker, &QAction::toggled, plot, &PlotWidget::setMarker);
    bottom->addWidget(b);
    cursorB = spin("cursorB");
    cursorB->setAccessibleName(tr("Marker B sample index"));
    cursorB->setToolTip(tr("Enter a sample index to move marker B."));
    bottom->addWidget(cursorB);
    connect(cursorB, QOverload<int>::of(&QSpinBox::valueChanged), plot, &PlotWidget::setCursorB);
    delta = plainLabel({}, footer);
    delta->setToolTip(tr("Number of samples between cursor A and marker B."));
    bottom->addWidget(delta);
    selection = plainLabel({}, footer);
    selection->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    selection->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    bottom->addWidget(selection, 1);
    layout->addWidget(footer);

    UiScale::onChanged(this, [this] { updateLayout(true); });
}

void WaveformWindow::setRunBar(QWidget *bar)
{
    // An embedded result is identified by its run, not its temporary file.
    auto *top = qobject_cast<QHBoxLayout *>(fileLabel->parentWidget()->layout());
    top->removeWidget(fileLabel);
    fileLabel->hide();
    top->insertWidget(1, bar, 1);
    if (bar->layout()) bar->layout()->setContentsMargins(0, 0, 0, 0);
    updateLayout();
}

void WaveformWindow::populateSignalMenu(QMenu *menu)
{
    menu->clear();
    menu->addAction(showAll);
    menu->addAction(hideTrace);
    menu->addAction(tr("Hide all signals"), plot, [this] { plot->setAllVisible(false); });
    const auto &capture = plot->data();
    const auto &traces = capture.traces;
    using Kind = WaveformTrace::Kind;
    for (Kind kind : {Kind::Input, Kind::Output, Kind::Clock, Kind::Voltage, Kind::Other}) {
        bool first = true;
        for (int i = 0; i < traces.size(); ++i) {
            if (traces[i].kind != kind) continue;
            if (first) menu->addSection(capture.groupName(kind));
            first = false;
            auto *item = menu->addAction(QString(traces[i].name).replace("&", "&&"));
            item->setCheckable(true);
            item->setChecked(traces[i].visible);
            connect(item, &QAction::toggled, plot, [this, i](bool shown) { plot->setTraceVisible(i, shown); });
        }
    }
}

bool WaveformWindow::loadFile(const QString &path, QString *error)
{
    WaveformData capture;
    if (!capture.load(path, error)) return false;
    source = QFileInfo(path).absoluteFilePath();
    setWindowFilePath(source);
    if (!parentWidget()) {
        // Imported files are separate from a tab's in-memory simulation snapshots.
        auto recent = UiScale::settings().value(recentWaveforms).toStringList();
        recent.removeAll(source);
        recent.prepend(source);
        UiScale::settings().setValue(recentWaveforms, QStringList(recent.mid(0, 8)));
    }
    fileLabel->setText(QFileInfo(source).fileName());
    fileLabel->setToolTip(source);
    mark->setToolTip(QDir::toNativeSeparators(source));
    plot->setToolTip({});
    const bool unsaved = parentWidget() && fileLabel->text().startsWith("untitled_ifcn_simulation_");
    setWindowTitle(tr("%1 · Waveform · iFCN").arg(unsaved ? tr("Untitled") : fileLabel->text()));
    search->clear();
    const bool molecular = capture.molecular;
    const bool changedModel = molecular != plot->data().molecular;
    format->setToolTip(molecular
        ? tr("DB17 Logic shows inputs and sampled outputs. Two positive lanes give 1 and two negative lanes give 0. "
             "X means no valid sample. Probe voltages always stay analog.")
        : tr("Logic uses 0 at or below −0.5, 1 at or above +0.5 and X between. Clocks stay analog."));
    auto stepTip = tr("DB17 steps start at 0. Each cycle has 28 quasi-static steps with no physical time scale.");
    auto *hold = captureGroup->child(3);
    hold->setHidden(!capture.holdStep);
    if (capture.holdStep) {
        stepTip += "\n" + tr("Hold step %1 is offset %2 from each cycle start. [+n] is the output delay in cycles.")
                              .arg(capture.holdStep).arg(capture.holdStep-1);
        hold->setText(1, QString("%1 / 28").arg(capture.holdStep));
        hold->setToolTip(0, stepTip);
        hold->setToolTip(1, stepTip);
    }
    count->setToolTip(molecular ? stepTip : QString());
    cursorA->setToolTip(molecular ? stepTip : tr("Enter a sample index or click the waveform to move cursor A."));
    cursorB->setToolTip(molecular ? stepTip : tr("Enter a sample index to move marker B."));
    delta->setToolTip(molecular ? tr("Number of steps between cursor A and marker B.")
                                : tr("Number of samples between cursor A and marker B."));
    captureGroup->setText(0, molecular ? tr("DB17 waveform") : tr("Waveform"));
    captureGroup->child(0)->setText(0, molecular ? tr("Steps") : tr("Samples"));
    signalGroup->child(5)->setText(0, molecular ? tr("Step interval") : tr("Sample interval"));
    plot->setData(std::move(capture));
    if (changedModel) format->setCurrentIndex(molecular ? 1 : 0);
    plot->setFocus();
    return true;
}

int WaveformWindow::traceCount() const { return plot->data().traces.size(); }
int WaveformWindow::visibleTraceCount() const { return plot->visibleTraceCount(); }

void WaveformWindow::resizeEvent(QResizeEvent *event)
{
    QMainWindow::resizeEvent(event);
    updateLayout();
}

int WaveformWindow::px(int value) const { return UiScale::px(value, uiScale); }

void WaveformWindow::updateLayout(bool refreshTheme)
{
    const int scale = UiScale::workspacePercent(size());
    if (refreshTheme || uiScale != scale) {
        uiScale = scale;
        setFont(UiScale::uiFont(scale));
        setStyleSheet(waveformStyle(scale));
        mark->parentWidget()->layout()->setContentsMargins(0, 0, px(9), 0);
        mark->setPixmap(icon(Tool::Wave).pixmap(px(19)));
        for (auto *section : {captureGroup, signalGroup}) {
            auto heading = UiScale::uiFont(scale);
            heading.setWeight(QFont::DemiBold);
            section->setFont(0, heading);
            for (int i = 0; i < section->childCount(); ++i) {
                auto *row = section->child(i);
                row->setForeground(0, UiScale::color(QColor("#556475")));
            }
        }
        auto *bottom = selection->parentWidget()->layout();
        bottom->setContentsMargins(px(8), px(3), px(8), px(3));
        bottom->setSpacing(px(5));
        plot->setUiScale(scale);
    }
    // The toolbar's icons and text have minimum sizes even at low UI zoom.
    // Fold the labels before Qt pushes the edge and pan buttons into overflow.
    const int toolbarScale = qMax(85, scale);
    const bool compact = width() < UiScale::px(790, toolbarScale);
    const int iconSize = qMax(16, px(compact ? 17 : 19));
    tools->setIconSize({iconSize, iconSize});
    count->setVisible(!fileLabel->isHidden() || !compact);
    const bool hidePan = width() < UiScale::px(720, toolbarScale);
    const bool narrow = width() < UiScale::px(650, toolbarScale);
    const bool compactPanel = width() < px(900);
    if (refreshTheme || compactParameters != compactPanel) {
        compactParameters = compactPanel;
        const auto visible = !compactPanel && UiScale::settings().value("waveform/parameters", true).toBool();
        parametersButton->setChecked(visible);
        parameters->setVisible(visible);
    }
    const int panelWidth = qMin(width() * 2 / 5, px(compactPanel ? 208 : 250));
    parameters->setMinimumWidth(panelWidth);
    parameters->setMaximumWidth(qMax(panelWidth, width() / 3));
    picker->setToolButtonStyle(narrow ? Qt::ToolButtonIconOnly : Qt::ToolButtonTextBesideIcon);
    fitButton->setToolButtonStyle(narrow ? Qt::ToolButtonIconOnly : Qt::ToolButtonTextBesideIcon);
    format->setFixedWidth(qMax(75, px(narrow ? 80 : 94)));
    search->setFixedWidth(qMax(80, px(narrow ? 84 : compact ? 104 : 162)));
    search->setPlaceholderText(compact ? tr("Filter") : tr("Filter signals"));
    back->setVisible(!hidePan);
    forward->setVisible(!hidePan);
    panSeparator->setVisible(!hidePan);
    cursorLabel->setText(narrow ? QStringLiteral("A") : tr("Cursor A"));
    marker->setText(narrow ? QStringLiteral("B") : tr("Marker B"));
    for (auto *field : {cursorA, cursorB}) field->setFixedWidth(px(narrow ? 85 : 95));
    updateReadouts();
}

void WaveformWindow::updateReadouts()
{
    const QSignalBlocker blockA(cursorA), blockB(cursorB), blockMarker(marker);
    const int samples = plot->data().samples;
    const bool molecular = plot->data().molecular;
    const auto shortCount = molecular ? tr("%1 steps") : tr("%1 samples");
    const auto fullCount = molecular ? tr("%1 / %2 signals     |     %3 steps") : tr("%1 / %2 signals     |     %3 samples");
    count->setText(width() < px(850) ? shortCount.arg(samples) :
                   fullCount.arg(visibleTraceCount()).arg(traceCount()).arg(samples));
    if (!fileLabel->isHidden() && !source.isEmpty()) {
        const int available = qMax(px(54), width() - count->sizeHint().width()
                                           - parametersButton->sizeHint().width() - px(55));
        fileLabel->setText(fileLabel->fontMetrics().elidedText(QFileInfo(source).fileName(), Qt::ElideMiddle, available));
    }
    for (auto *field : {cursorA, cursorB}) field->setRange(0, qMax(0, samples-1));
    cursorA->setValue(plot->cursorA());
    cursorB->setValue(plot->cursorB());
    cursorA->setEnabled(samples > 0);
    cursorB->setEnabled(plot->hasMarker());
    marker->setEnabled(samples > 0);
    marker->setChecked(plot->hasMarker());
    const int distance = qAbs(plot->cursorB() - plot->cursorA());
    const auto offset = molecular
        ? (distance == 1 ? tr("Δ  1 step") : tr("Δ  %1 steps").arg(distance))
        : (distance == 1 ? tr("Δ  1 sample") : tr("Δ  %1 samples").arg(distance));
    delta->setText(plot->hasMarker() ? offset : tr("Δ  —"));
    const QString details = samples ? plot->selectionText() : fileLabel->toolTip();
    auto brief = details;
    if (width() < px(790) && plot->currentTrace() >= 0) {
        const auto &trace = plot->data().traces.at(plot->currentTrace());
        brief = trace.name + "  " + trace.measurement(trace.values.at(plot->cursorA()), 5,
                                                     molecular && format->currentIndex() == 1);
    }
    const int freeWidth = width() - selection->parentWidget()->layout()->minimumSize().width();
    selection->setText(selection->fontMetrics().elidedText(brief, Qt::ElideRight, qMax(0, freeWidth)));
    selection->setToolTip(details);
    const int span = plot->lastSample() - plot->firstSample();
    zoomIn->setEnabled(span > 1);
    zoomOut->setEnabled(span < samples-1);
    fit->setEnabled(zoomOut->isEnabled());
    back->setEnabled(plot->firstSample() > 0);
    forward->setEnabled(plot->lastSample() < samples-1);
    hideTrace->setEnabled(plot->currentTrace() >= 0);
    prevEdge->setEnabled(plot->currentTrace() >= 0 && plot->cursorA() > 0);
    nextEdge->setEnabled(plot->currentTrace() >= 0 && plot->cursorA() < samples-1);
    updateParameters();
}

void WaveformWindow::updateParameters()
{
    const auto value = [](QTreeWidgetItem *row, const QString &text) {
        if (row->text(1) == text) return;
        row->setText(1, text);
        row->setToolTip(1, text);
    };
    const auto &capture = plot->data();
    value(captureGroup->child(0), QString::number(capture.samples));
    value(captureGroup->child(1), QString("%1 – %2").arg(plot->firstSample()).arg(plot->lastSample()));
    value(captureGroup->child(2), QString("%1 / %2").arg(visibleTraceCount()).arg(traceCount()));
    signalGroup->setHidden(plot->currentTrace() < 0);
    if (signalGroup->isHidden()) return;
    const auto &trace = capture.traces.at(plot->currentTrace());
    const bool decoded = capture.molecular && format->currentIndex() == 1;
    const auto formatValue = [&trace, decoded](double sample) {
        return trace.measurement(sample, 6, decoded);
    };
    value(signalGroup->child(0), trace.name);
    value(signalGroup->child(1), formatValue(trace.minimum));
    value(signalGroup->child(2), formatValue(trace.maximum));
    value(signalGroup->child(3), formatValue(trace.values.at(plot->cursorA())));
    value(signalGroup->child(4), plot->hasMarker() ? formatValue(trace.values.at(plot->cursorB())) : "—");
    signalGroup->child(5)->setHidden(!plot->hasMarker());
    if (plot->hasMarker())
        value(signalGroup->child(5), QString::number(qAbs(plot->cursorB() - plot->cursorA())));
}

bool WaveformWindow::exportWaveform(const QString &path) const { return plot->exportTo(path); }

void WaveformWindow::chooseExport(bool snapshot)
{
    const auto info = QFileInfo(windowFilePath());
    const QString base = info.absolutePath()+"/"+info.completeBaseName()+(snapshot ? "_window" : "_waveform");
    QString filter;
    auto path = QFileDialog::getSaveFileName(this, snapshot ? tr("Save window screenshot") : tr("Export waveform"),
                base, snapshot ? tr("PNG image (*.png);;JPEG image (*.jpg);;XPM image (*.xpm);;PDF document (*.pdf)")
                               : tr("PNG image (*.png);;SVG image (*.svg)"), &filter);
    if (path.isEmpty()) return;
    const auto extension = filter.section("*.",1).section(')',0,0);
    if (!path.endsWith("."+extension, Qt::CaseInsensitive)) {
        path += "." + extension;
        if (!DesignFile::confirmReplacement(this, path)) return;
    }
    bool ok = false;
    if (snapshot && extension == "pdf") {
        QPdfWriter pdf(path);
        pdf.setPageOrientation(QPageLayout::Landscape);
        QPainter painter(&pdf);
        if (painter.isActive()) {
            const auto scale = qMin(double(pdf.width()) / width(), double(pdf.height()) / height());
            painter.scale(scale, scale);
            render(&painter);
            ok = painter.end();
        }
    } else {
        ok = snapshot ? grab().save(path) : exportWaveform(path);
    }
    if (!ok)
        QMessageBox::warning(this, tr("Export"), tr("Could not export to %1. Check the visible signals and output location.").arg(path));
}
