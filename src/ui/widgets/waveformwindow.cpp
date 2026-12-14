#include "waveformwindow.h"
#include "plotWidget.h"
#include "ui/UiScale.h"

#include <QAction>
#include <QComboBox>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QPainter>
#include <QPdfWriter>
#include <QResizeEvent>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QToolBar>
#include <QToolButton>
#include <QVBoxLayout>

namespace {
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
        QWidget#waveTitle { background: #e6e6e6; border-bottom: 1px solid #c8c8c8; }
        QWidget#waveTitle QLabel { background: transparent; color: #363636; font-size: 12px; }
        QWidget#waveTitle QLabel#waveFile { background: #ffffff; color: #151515; font-weight: bold;
            padding: 3px 10px 3px 4px; border-right: 1px solid #c8c8c8; }
        QWidget#waveTitle QLabel#waveIcon { background: #ffffff; padding: 3px 0 3px 7px; }
        QToolBar#waveToolbar { border: 0; background: #ffffff; spacing: 1px; padding: 3px 5px; }
        QToolBar#waveToolbar QToolButton, QToolButton#markerB {
            background: transparent; color: #242424; border: 1px solid transparent;
            border-radius: 0; min-height: 20px; padding: 1px 3px; font-size: 12px; }
        QToolBar#waveToolbar QToolButton:hover, QToolButton#markerB:hover {
            background: #e7effb; border-color: #9eb6df; }
        QToolBar#waveToolbar QToolButton:pressed, QToolButton#markerB:checked {
            background: #c5daf8; border-color: #6e93c8; }
        QToolBar#waveToolbar QToolButton:disabled { color: #909090; }
        QLineEdit#waveSearch QToolButton { min-height: 0; padding: 0; border: none; }
        QToolButton::menu-indicator { subcontrol-position: right center; right: 2px; }
        QToolBar#waveToolbar::separator { background: #d3d3d3; width: 1px; margin: 3px 4px; }
        QLineEdit#waveSearch, QComboBox#waveFormat, QSpinBox {
            background: #ffffff; color: #161616; border: 1px solid #a8a8a8;
            border-radius: 0; padding: 1px 4px; min-height: 18px; font-size: 12px; }
        QLineEdit#waveSearch:focus, QComboBox#waveFormat:focus, QSpinBox:focus { border-color: #4b75ae; }
        QComboBox::drop-down, QSpinBox::up-button, QSpinBox::down-button {
            width: 16px; background: #ededed; border-left: 1px solid #c1c1c1; }
        QSpinBox:disabled { color: #888888; background: #f3f3f3; }
        QWidget#waveFooter { background: #efefef; border-top: 1px solid #bcbcbc; }
        QWidget#waveFooter QLabel { background: transparent; color: #202020; font-size: 12px; }
        QToolButton#markerB { border-color: #aaaaaa; padding: 0 5px; background: #fafafa; }
        QScrollBar::handle { background: #b9b9b9; border-radius: 0; }
        QScrollBar::handle:hover { background: #999999; }
        QScrollBar:horizontal { background: #eeeeee; height: 9px; }
        QScrollBar:vertical { background: #eeeeee; width: 9px; }
    )", scale);
}
}

WaveformWindow::WaveformWindow(QWidget *parent, const QString &filePath) : QMainWindow(parent)
{
    setObjectName("waveformWindow");
    setWindowTitle(tr("Waveform · iFCN"));
    UiScale::installZoomShortcuts(this);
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
    top->addWidget(fileLabel);
    top->addStretch();
    count = plainLabel({}, title);
    top->addWidget(count);
    layout->addWidget(title);

    tools = new QToolBar(body);
    tools->setObjectName("waveToolbar");
    tools->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    auto *open = new QToolButton(tools);
    setToolIcon(open, Tool::Open);
    open->setText(tr("Open"));
    open->setShortcut(QKeySequence::Open);
    open->setToolTip(tr("Open simulation results (Ctrl+O)"));
    connect(open, &QToolButton::clicked, this, [this] {
        const auto name = QFileDialog::getOpenFileName(this, tr("Open waveform"),
                              QFileInfo(source).absolutePath(), tr("Simulation results (*.rst)"));
        QString error;
        if (!name.isEmpty() && !loadFile(name, &error)) QMessageBox::warning(this, tr("Open waveform"), error);
    });
    tools->addWidget(open);
    auto *save = new QToolButton(tools);
    setToolIcon(save, Tool::Export);
    save->setText(tr("Export"));
    save->setToolTip(tr("Export waveform or window screenshot"));
    save->setPopupMode(QToolButton::InstantPopup);
    auto *exports = new QMenu(save);
    auto *image = exports->addAction(tr("Waveform image…"), this, [this] { chooseExport(false); });
    image->setShortcut(QKeySequence::Save);
    addAction(image);
    exports->addAction(tr("Window screenshot…"), this, [this] { chooseExport(true); });
    save->setMenu(exports);
    tools->addWidget(save);
    tools->addSeparator();
    search = new QLineEdit(tools);
    search->setObjectName("waveSearch");
    search->setClearButtonEnabled(true);
    auto *searchAction = new QAction(search);
    setToolIcon(searchAction, Tool::Search);
    search->addAction(searchAction, QLineEdit::LeadingPosition);
    connect(search, &QLineEdit::textChanged, plot, &PlotWidget::setFilter);
    tools->addWidget(search);
    picker = new QToolButton(tools);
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
    format->addItems({tr("Analog"),tr("Logic")});
    format->setToolTip(tr("Logic uses 0 at or below −0.5, 1 at or above +0.5 and X between. Clocks stay analog."));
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
    zoomIn = button(Tool::Plus, "waveZoomIn", tr("Zoom in"), tr("Zoom in at A (+)"), [this] { plot->zoom(0.5); });
    zoomOut = button(Tool::Minus, "waveZoomOut", tr("Zoom out"), tr("Zoom out (−)"), [this] { plot->zoom(2); });
    fit = button(Tool::Fit, "waveFit", tr("Fit"), tr("Fit all samples (F)"), &PlotWidget::fit);
    fit->setShortcut(Qt::Key_F);
    fitButton = qobject_cast<QToolButton *>(tools->widgetForAction(fit));
    tools->addSeparator();
    prevEdge = button(Tool::Prev, "wavePrevEdge", tr("Previous edge"), tr("Previous transition on selected signal (Shift+Left)"),
                      [this] { plot->jumpEdge(-1); });
    nextEdge = button(Tool::Next, "waveNextEdge", tr("Next edge"), tr("Next transition on selected signal (Shift+Right)"),
                      [this] { plot->jumpEdge(1); });
    panSeparator = tools->addSeparator();
    back = button(Tool::Back, "wavePanLeft", tr("Pan left"), tr("Pan left (Ctrl+Left)"), [this] { plot->pan(-1); });
    forward = button(Tool::Forward, "wavePanRight", tr("Pan right"), tr("Pan right (Ctrl+Right)"), [this] { plot->pan(1); });
    layout->addWidget(tools);
    layout->addWidget(plot, 1);

    auto *footer = new QWidget(body);
    footer->setObjectName("waveFooter");
    auto *bottom = new QHBoxLayout(footer);
    const auto spin = [footer](const char *id) {
        auto *field = new QSpinBox(footer);
        field->setObjectName(id);
        field->setKeyboardTracking(false);
        field->setAlignment(Qt::AlignRight);
        field->setAccessibleName(id);
        return field;
    };
    cursorLabel = plainLabel(tr("Cursor A"), footer);
    bottom->addWidget(cursorLabel);
    cursorA = spin("cursorA");
    bottom->addWidget(cursorA);
    connect(cursorA, QOverload<int>::of(&QSpinBox::valueChanged), plot, &PlotWidget::setCursorA);
    marker = new QAction(tr("Marker B"), this);
    marker->setObjectName("waveMarker");
    marker->setToolTip(tr("Toggle marker B to measure a sample interval"));
    marker->setCheckable(true);
    marker->setShortcut(Qt::Key_B);
    auto *b = new QToolButton(footer);
    b->setObjectName("markerB");
    b->setDefaultAction(marker);
    connect(marker, &QAction::toggled, plot, &PlotWidget::setMarker);
    bottom->addWidget(b);
    cursorB = spin("cursorB");
    bottom->addWidget(cursorB);
    connect(cursorB, QOverload<int>::of(&QSpinBox::valueChanged), plot, &PlotWidget::setCursorB);
    delta = plainLabel({}, footer);
    bottom->addWidget(delta);
    selection = plainLabel({}, footer);
    selection->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    selection->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    bottom->addWidget(selection, 1);
    layout->addWidget(footer);

    UiScale::onChanged(this, [this] { updateLayout(true); });
}

void WaveformWindow::populateSignalMenu(QMenu *menu)
{
    menu->clear();
    menu->addAction(showAll);
    menu->addAction(hideTrace);
    menu->addAction(tr("Hide all signals"), plot, [this] { plot->setAllVisible(false); });
    const auto &traces = plot->data().traces;
    const QStringList names{tr("Inputs"), tr("Outputs"), tr("Clocks"), tr("Other")};
    for (int kind = 0; kind < names.size(); ++kind) {
        bool first = true;
        for (int i = 0; i < traces.size(); ++i) {
            if (int(traces[i].kind) != kind) continue;
            if (first) menu->addSection(names[kind]);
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
    fileLabel->setText(QFileInfo(source).fileName());
    fileLabel->setToolTip(source);
    plot->setToolTip({});
    setWindowTitle(tr("%1 · Waveform · iFCN").arg(fileLabel->text()));
    search->clear();
    plot->setData(std::move(capture));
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
    const int scale = UiScale::workspacePercent(width());
    if (refreshTheme || uiScale != scale) {
        uiScale = scale;
        setFont(UiScale::uiFont(scale));
        setStyleSheet(waveformStyle(scale));
        mark->parentWidget()->layout()->setContentsMargins(0, 0, px(9), 0);
        mark->setPixmap(icon(Tool::Wave).pixmap(px(16)));
        tools->setIconSize({px(16), px(16)});
        auto *bottom = selection->parentWidget()->layout();
        bottom->setContentsMargins(px(8), px(3), px(8), px(3));
        bottom->setSpacing(px(5));
        plot->setUiScale(scale);
    }
    const bool compact = width() < px(720);
    const bool hidePan = width() < px(645);
    const bool narrow = width() < px(520);
    picker->setToolButtonStyle(narrow ? Qt::ToolButtonIconOnly : Qt::ToolButtonTextBesideIcon);
    fitButton->setToolButtonStyle(narrow ? Qt::ToolButtonIconOnly : Qt::ToolButtonTextBesideIcon);
    format->setFixedWidth(px(narrow ? 72 : 90));
    search->setFixedWidth(px(narrow ? 88 : compact ? 108 : 148));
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
    count->setText(width() < px(850) ? tr("%1 samples").arg(samples) :
                   tr("%1 / %2 signals     |     %3 samples").arg(visibleTraceCount()).arg(traceCount()).arg(samples));
    if (!source.isEmpty()) {
        const int available = qMax(px(54), width() - count->sizeHint().width() - px(55));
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
    const auto offset = distance == 1 ? tr("Δ  1 sample") : tr("Δ  %1 samples").arg(distance);
    delta->setText(plot->hasMarker() ? offset : tr("Δ  —"));
    const QString details = samples ? plot->selectionText() : fileLabel->toolTip();
    const auto brief = width() < px(790) && plot->currentTrace() >= 0
                         ? plot->data().traces.at(plot->currentTrace()).name : details;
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
}

bool WaveformWindow::exportWaveform(const QString &path) const { return plot->exportTo(path); }

void WaveformWindow::chooseExport(bool snapshot)
{
    const auto info = QFileInfo(source);
    const QString base = info.absolutePath()+"/"+info.completeBaseName()+(snapshot ? "_window" : "_waveform");
    QString filter;
    auto path = QFileDialog::getSaveFileName(this, snapshot ? tr("Save window screenshot") : tr("Export waveform"),
                base, snapshot ? tr("PNG image (*.png);;JPEG image (*.jpg);;XPM image (*.xpm);;PDF document (*.pdf)")
                               : tr("PNG image (*.png);;SVG image (*.svg)"), &filter);
    if (path.isEmpty()) return;
    const auto extension = filter.section("*.",1).section(')',0,0);
    if (!path.endsWith("."+extension, Qt::CaseInsensitive)) path += "."+extension;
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
