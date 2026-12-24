#include "LayoutDialog.h"
#include "config.h"
#include "layout/FixedClock.h"
#include "layout/grid/grid.h"
#include "layout/SequentialLayout.h"
#include "layout/VerilogHandler.h"
#include "ui/UiScale.h"

#include <QButtonGroup>
#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QGridLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPainter>
#include <QProcess>
#include <QPushButton>
#include <QRadioButton>
#include <QScrollArea>
#include <QSignalBlocker>
#include <QStyle>
#include <QStylePainter>
#include <QSpinBox>
#include <QStackedWidget>
#include <QTabBar>
#include <QTimer>
#include <QToolButton>
#include <iterator>

namespace LayoutMethods {
static bool usesFixedBackend(LayoutMethod method)
{
    return method == LayoutMethod::Fixed2DDWave || method == LayoutMethod::Large2DDWave;
}

QString title(LayoutMethod method)
{
    switch (method) {
    case LayoutMethod::Irregular: return QObject::tr("Circuit Placement and Routing Algorithm Design for Random Clocking");
    case LayoutMethod::Fixed2DDWave: return QObject::tr("2DDWave-LGD");
    case LayoutMethod::Large2DDWave: return QObject::tr("2DDWave-LGD Large");
    case LayoutMethod::Heuristic: return QObject::tr("Heuristic (GA+A*)");
    case LayoutMethod::MultiAgent: return QObject::tr("Multi-agent");
    case LayoutMethod::RegisterCut: return QObject::tr("Register cut");
    case LayoutMethod::CyclicFeedback: return QObject::tr("Cyclic feedback");
    }
    return {};
}

static QString subtitle(LayoutMethod method)
{
    switch (method) {
    case LayoutMethod::Irregular: return QObject::tr("Flexible clock phases");
    case LayoutMethod::Fixed2DDWave: return QObject::tr("Aligned inputs");
    case LayoutMethod::Large2DDWave: return QObject::tr("Track planning");
    case LayoutMethod::Heuristic: return QObject::tr("USE · RES · 2DDWave");
    case LayoutMethod::MultiAgent: return QObject::tr("Cooperative search");
    case LayoutMethod::RegisterCut: return QObject::tr("Separate D and Q ports");
    case LayoutMethod::CyclicFeedback: return QObject::tr("Route physical feedback");
    }
    return {};
}

QString description(LayoutMethod method)
{
    switch (method) {
    case LayoutMethod::Irregular:
        return QObject::tr("Search placements and routes, assign clock phases and compact the smallest legal layout.");
    case LayoutMethod::Fixed2DDWave:
        return QObject::tr("Choose Layered Graph Drawing for 2DDWave circuits that require aligned inputs. "
                           "It places gates in layers, routes right and down, then removes spare rows and columns.");
    case LayoutMethod::Large2DDWave:
        return QObject::tr("Plan the row and column order and assign ports before routing. "
                           "All inputs start together. Routes from each pair of sources may cross at most once.");
    case LayoutMethod::Heuristic:
        return QObject::tr("A genetic algorithm places gates on the selected clock grid. A* routes the connections.");
    case LayoutMethod::MultiAgent:
        return QObject::tr("Local agents share placements, routes and clock checks to refine layouts with random clocking. No online service is required.");
    case LayoutMethod::RegisterCut:
        return QObject::tr("Keep D and Q separate and solve the clock constraints across register boundaries.");
    case LayoutMethod::CyclicFeedback:
        return QObject::tr("Reconnect feedback paths and solve the clock phases and initiation interval (II) together.");
    }
    return {};
}

QIcon icon(LayoutMethod method)
{
    QPixmap pixmap(96, 96);
    pixmap.fill(Qt::transparent);
    QPainter p(&pixmap);
    p.setRenderHint(QPainter::Antialiasing);
    p.scale(2, 2);
    const QColor blue("#2563eb"), teal("#08847e"), violet("#7953bd"), amber("#ce7215");
    const QColor colors[] = { blue, teal, violet, amber, QColor("#326ca8"), QColor("#087762"), teal };
    static_assert(std::size(colors) == all.size());
    const QColor color = colors[static_cast<int>(method)];
    p.setPen(Qt::NoPen);
    p.setBrush(QColor(color.red(), color.green(), color.blue(), 23));
    p.drawRoundedRect(QRectF(0, 0, 48, 48), 10, 10);
    p.setPen(QPen(color, 2, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    p.setBrush(Qt::white);
    if (usesFixedBackend(method)) {
        if (method == LayoutMethod::Large2DDWave) {
            for (int i = 0; i < 4; ++i) {
                p.drawPolyline(QPolygon({{6, 14}, {6, 6}, {14, 6}}));
                p.translate(48, 0);
                p.rotate(90);
            }
        }
        p.translate(10.5, 10.5);
        p.setPen(Qt::NoPen);
        for (int y = 0; y < 4; ++y)
            for (int x = 0; x < 4; ++x) {
                p.setBrush(colors[(x + y) % 4]);
                p.drawRoundedRect(QRectF(7*x, 7*y, 5.8, 5.8), 1, 1);
            }
    } else if (method == LayoutMethod::MultiAgent) {
        for (auto point : {QPoint(24, 11), QPoint(12, 33), QPoint(36, 33)}) {
            p.drawLine(QPoint(24, 25), point);
            p.drawEllipse(point, 4, 4);
        }
        p.setBrush(color);
        p.drawEllipse(QPoint(24, 25), 4, 4);
    } else if (method == LayoutMethod::Heuristic) {
        for (int y : {12, 24, 36})
            for (int x : {12, 24, 36}) p.drawPoint(x, y);
        p.drawPolyline(QPolygon({{12, 36}, {12, 24}, {24, 24}, {24, 12}, {36, 12}}));
        p.drawRect(9, 33, 6, 6);
        p.drawRect(33, 9, 6, 6);
    } else if (method == LayoutMethod::RegisterCut) {
        for (int y : {15, 33}) {
            p.drawLine(9, y, 17, y);
            p.drawLine(31, y, 39, y);
            p.drawEllipse(QPoint(17, y), 3, 3);
            p.drawEllipse(QPoint(31, y), 3, 3);
        }
        p.setPen(QPen(color, 2, Qt::DashLine));
        p.drawLine(24, 8, 24, 40);
    } else if (method == LayoutMethod::CyclicFeedback) {
        p.drawRoundedRect(QRectF(10, 14, 28, 20), 5, 5);
        p.drawRect(7, 21, 6, 6);
        p.drawRect(35, 21, 6, 6);
        p.drawPolyline(QPolygon({{22, 9}, {27, 14}, {22, 19}}));
        p.drawPolyline(QPolygon({{26, 29}, {21, 34}, {26, 39}}));
    } else {
        p.drawPolyline(QPolygon({{12, 14}, {24, 14}, {24, 34}, {36, 34}}));
        p.drawLine(12, 34, 24, 34);
        p.drawLine(24, 14, 36, 14);
        for (int y : {14, 34})
            for (int x : {12, 36}) p.drawEllipse(QPoint(x, y), 3, 3);
        p.setBrush(color);
        p.drawEllipse(QPoint(24, 24), 3, 3);
    }
    return QIcon(pixmap);
}

QPushButton *button(LayoutMethod method, QWidget *parent)
{
    auto *button = new QPushButton(parent);
    button->setAccessibleName(title(method));
    button->setAccessibleDescription(description(method));
    button->setToolTip(method == LayoutMethod::Irregular
                       ? title(method) + '\n' + description(method) : description(method));
    button->setAutoDefault(false);
    button->setCursor(Qt::PointingHandCursor);
    button->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    auto *grid = new QGridLayout(button);
    // QPushButton normally computes its size from its own text and icon.
    // Keep the full title and subtitle in the card's minimum size instead.
    grid->setSizeConstraint(QLayout::SetMinimumSize);
    auto *image = new QLabel(button);
    image->setObjectName("methodIcon");
    auto *name = new QLabel(method == LayoutMethod::Irregular ? QObject::tr("Random Clocking") : title(method), button);
    auto *hint = new QLabel(subtitle(method), button);
    name->setObjectName("methodTitle");
    hint->setObjectName("methodHint");
    for (auto *label : {image, name, hint}) label->setAttribute(Qt::WA_TransparentForMouseEvents);
    grid->addWidget(image, 0, 0, 2, 1, Qt::AlignVCenter);
    grid->addWidget(name, 0, 1, Qt::AlignBottom);
    grid->addWidget(hint, 1, 1, Qt::AlignTop);
    grid->setColumnStretch(1, 1);
    return button;
}

void scaleCard(QWidget *button, LayoutMethod method, int scale)
{
    auto *grid = static_cast<QGridLayout *>(button->layout());
    auto *image = button->findChild<QLabel *>("methodIcon");
    const auto px = [scale](int n) { return UiScale::px(n, scale); };
    grid->setContentsMargins(px(12), px(6), px(12), px(6));
    grid->setHorizontalSpacing(px(9));
    grid->setVerticalSpacing(px(2));
    image->setPixmap(icon(method).pixmap(px(40), px(40)));
    button->setStyleSheet(UiScale::style(QStringLiteral(
        "QPushButton { padding: 0; background: #ffffff; border: 1px solid #c1cad6; border-radius: 4px; }"
        "QPushButton:hover, QPushButton:focus { background: #f6faff; border-color: #6695e5; }"
        "QPushButton:checked { background: #eef5ff; border: 2px solid #2563eb; }"
        "QLabel { background: transparent; color: #52647a; font-size: @uiFont; }"
        "QLabel#methodTitle { color: #142b49; font-weight: 600; }"), scale));
}

int arrangeCard(QWidget *button, bool compact)
{
    auto *image = button->findChild<QLabel *>("methodIcon");
    if (image->isHidden() != compact) image->setHidden(compact);
    button->layout()->activate();
    return button->layout()->minimumSize().width();
}
} // namespace LayoutMethods

namespace {
// The main window also houses the editor and inspectors. A dialog needs
// less room for the same type size, so use the actual two-column footprint.
int dialogScale(QSize size)
{
    // Scale in 5% steps against the 740 x 500 logical minimum at 100%.
    const int fit = 5 * qMin(size.width() * 20 / 740, size.height() * 20 / 500);
    return qMin(UiScale::px(115), qBound(80, fit, 155));
}

// Draw the router's actual phase matrix at high resolution. The numbers
// follow the same zero-based convention and shading as the design canvas.
QIcon clockPreview(fcngraph::CLOCK_SCHEME scheme)
{
    const fcngraph::GridChessboard grid(scheme, {0, 0}, {4, 4});
    const QColor zones[] = {CLOCK_ZONE_0, CLOCK_ZONE_1, CLOCK_ZONE_2, CLOCK_ZONE_3};
    constexpr int tile = 96;
    QPixmap image(4 * tile, 4 * tile);
    QPainter painter(&image);
    auto font = UiScale::uiFont(100);
    font.setPixelSize(58);
    font.setWeight(QFont::DemiBold);
    painter.setFont(font);
    painter.setPen(QColor("#192635"));
    for (int y = 0; y < 4; ++y) {
        for (int x = 0; x < 4; ++x) {
            const int phase = grid.getCoorPos_Phase(x, y) - 1;
            const QRect cell(x * tile, y * tile, tile, tile);
            painter.fillRect(cell, zones[phase]);
            painter.drawText(cell, Qt::AlignCenter, QString::number(phase));
        }
    }
    painter.setPen(QPen(QColor(68, 78, 89, 175), 4));
    painter.drawRect(image.rect().adjusted(2, 2, -2, -2));
    painter.end();
    return QIcon(image);
}

// Keep the source extension visible even when the dialog is narrower than
// the file name. The popup and the selected path retain the original text.
class SourceComboBox final : public QComboBox
{
public:
    using QComboBox::QComboBox;

protected:
    void paintEvent(QPaintEvent *) override
    {
        QStyleOptionComboBox option;
        initStyleOption(&option);
        const QRect field = style()->subControlRect(QStyle::CC_ComboBox, &option,
                                                     QStyle::SC_ComboBoxEditField, this);
        option.currentText = fontMetrics().elidedText(option.currentText, Qt::ElideMiddle,
                                                       qMax(0, field.width() - 6));
        QStylePainter painter(this);
        painter.drawComplexControl(QStyle::CC_ComboBox, option);
        painter.drawControl(QStyle::CE_ComboBoxLabel, option);
    }
};
}

LayoutDialog::LayoutDialog(const LayoutOptions &initial, bool hasEditorSource,
                           const QString &editorPath, QWidget *parent)
    : QDialog(parent), settings(initial), hasEditor(hasEditorSource)
{
    setWindowTitle(tr("Place & Route"));
    setObjectName("layoutDialog");
    const auto target = UiScale::windowSize(this, QSize(924, 616));
    controlScale = dialogScale(target);
    auto *outer = new QVBoxLayout(this);
    auto *input = new QHBoxLayout;
    input->addWidget(new QLabel(tr("Verilog source"), this));
    source = new SourceComboBox(this);
    source->setObjectName("layoutSource");
    source->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    if (hasEditorSource) {
        const QString name = QFileInfo(editorPath).fileName();
        source->addItem(name.isEmpty() ? tr("Current editor") : tr("Current editor · %1").arg(name));
        source->setItemData(0, tr("Use current text, including unsaved changes"), Qt::ToolTipRole);
    } else {
        source->addItem(tr("Choose a .v file…"));
    }
    source->setEnabled(hasEditor);
    input->addWidget(source, 1);
    auto *browse = new QPushButton(tr("Choose File…"), this);
    browse->setToolTip(tr("Select a Verilog file (.v) for placement and routing."));
    browse->setAutoDefault(false);
    input->addWidget(browse);
    outer->addLayout(input);
    connect(browse, &QPushButton::clicked, this, [this, editorPath, hasEditorSource] {
        const auto path = QFileDialog::getOpenFileName(this, tr("Open Verilog"),
            QFileInfo(selectedFile().isEmpty() ? editorPath : selectedFile()).absolutePath(),
            tr("Verilog source (*.v)"));
        if (path.isEmpty()) return;
        const int index = hasEditorSource ? 1 : 0;
        if (source->count() == index) source->addItem(QString());
        source->setEnabled(true);
        source->setItemText(index, QFileInfo(path).fileName());
        source->setItemData(index, path);
        source->setItemData(index, path, Qt::ToolTipRole);
        source->setCurrentIndex(index);
        updateRunButton();
    });
    connect(source, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, &LayoutDialog::updateRunButton);

    // Keep the source selector and Run/Cancel actions reachable on short screens.
    auto *scroll = new QScrollArea(this);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setWidgetResizable(true);
    auto *contents = new QWidget;
    contents->setObjectName("layoutContents");
    body = new QBoxLayout(QBoxLayout::LeftToRight, contents);
    body->setContentsMargins(0, 0, 0, 0);
    auto *sidebar = new QVBoxLayout;
    auto *family = new QTabBar(contents);
    family->setObjectName("circuitFamily");
    family->setExpanding(true);
    family->setUsesScrollButtons(false);
    family->setDrawBase(false);
    family->addTab(tr("Combinational"));
    family->addTab(tr("Sequential"));
    sidebar->addWidget(family);
    body->addLayout(sidebar, 2);
    // Keep each family's selection when switching tabs.
    QPushButton *fixedChoice = nullptr;
    const auto addMethods = [&](const auto &methods, int index) {
        auto *page = new QWidget(contents);
        sidebar->addWidget(page, 1);
        page->setVisible(index == family->currentIndex());
        auto *layout = new QVBoxLayout(page);
        layout->setContentsMargins(0, 0, 0, 0);
        auto *group = new QButtonGroup(page);
        for (auto method : methods) {
            auto *choice = LayoutMethods::button(method, page);
            methodButtons.append(choice);
            if (method == LayoutMethod::Fixed2DDWave) fixedChoice = choice;
            choice->setCheckable(true);
            group->addButton(choice, static_cast<int>(method));
            if (method == methods.front() || method == settings.method) choice->setChecked(true);
            layout->addWidget(choice, 1);
            connect(choice, &QPushButton::clicked, this, [this, family, index, method] {
                if (family->currentIndex() == index) selectMethod(method);
                else family->setCurrentIndex(index);
            });
        }
        connect(family, &QTabBar::currentChanged, this, [this, index, group, page](int current) {
            page->setVisible(current == index);
            if (current == index) selectMethod(static_cast<LayoutMethod>(group->checkedId()));
        });
        return layout;
    };
    addMethods(LayoutMethods::combinational, 0);
    auto *sequential = addMethods(LayoutMethods::sequential, 1);
    auto *guide = new QLabel(tr("For single-clock RTL, leave pairs blank. Yosys extracts only the logic driving register D inputs.\n\n"
                                "For cut netlists, auto-detect finds d:q and d0:q0. "
                                "Separate custom pairs with commas."), sequential->parentWidget());
    guide->setWordWrap(true);
    guide->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    guide->setObjectName("sequentialGuide");
    sequential->addWidget(guide);

    auto *panel = new QWidget(contents);
    panel->setObjectName("methodPanel");
    auto *right = new QVBoxLayout(panel);
    heading = new QLabel(panel);
    heading->setObjectName("heading");
    heading->setWordWrap(true);
    description = new QLabel(panel);
    description->setObjectName("description");
    description->setWordWrap(true);
    right->addWidget(heading);
    right->addWidget(description);
    pages = new QStackedWidget(panel);
    pages->addWidget(searchPage = searchOptions());
    pages->addWidget(heuristicPage = heuristicOptions(fixedChoice));
    pages->addWidget(fixedPage = fixedClockOptions());
    pages->addWidget(sequentialPage = sequentialOptions());
    right->addWidget(pages, 1);
    body->addWidget(panel, 3);
    scroll->setWidget(contents);
    outer->addWidget(scroll, 1);

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Cancel, this);
    runButton = buttons->addButton(tr("Place && Route"), QDialogButtonBox::AcceptRole);
    runButton->setObjectName("runLayout");
    runButton->setDefault(true);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    validationError = new QLabel(this);
    validationError->setObjectName("layoutValidationError");
    validationError->setStyleSheet(UiScale::style("color: #ae351c;"));
    validationError->setWordWrap(true);
    validationError->setTextFormat(Qt::PlainText);
    outer->addWidget(validationError);
    outer->addWidget(buttons);
    if (initial.method == LayoutMethod::RegisterCut || initial.method == LayoutMethod::CyclicFeedback)
        family->setCurrentIndex(1);
    else
        selectMethod(initial.method);
    applyScale(controlScale);
    resize(target);
}

int LayoutDialog::px(int value) const
{
    return UiScale::px(value, controlScale);
}

void LayoutDialog::applyScale(int scale)
{
    controlScale = scale;
    setFont(UiScale::uiFont(scale));
    setStyleSheet(UiScale::style(QStringLiteral(
        "QLabel, QPushButton, QToolButton, QComboBox, QLineEdit, QSpinBox, QCheckBox, QRadioButton, QTabBar { font-size: @uiFont; }"
        "QPushButton { padding: 3px 9px; min-height: 18px; }"
        "QToolButton { padding: 2px 5px; min-height: 18px; }"
        "QComboBox, QLineEdit, QSpinBox { padding: 2px 6px; min-height: 18px; }"
        "QComboBox::drop-down { width: 18px; }"
        "QSpinBox::up-button, QSpinBox::down-button { width: 16px; }"
        "QDialog#layoutDialog, QScrollArea, QWidget#layoutContents { background: #f5f8fc; }"
        "QWidget#methodPanel { background: #ffffff; border: 1px solid #dbe3ed; border-radius: 4px; }"
        "QStackedWidget, QStackedWidget > QWidget, QLabel, QCheckBox, QRadioButton { background: transparent; }"
        "QLabel#heading { color: #142b49; font-size: 16px; font-weight: 600; }"
        "QToolButton#clockPreview { border: 1px solid #dbe3ed; border-radius: 4px; }"
        "QToolButton#clockPreview:checked { border: 2px solid @primary; font-weight: 600; }"
        "QLabel#description { color: #52647a; }"
        "QLabel#sequentialGuide, QLabel#largeResultHint { color: #52647a; background: #eaf1fb; border-radius: 4px; padding: 8px; }"
        "QLabel#exportHeading { font-weight: 500; color: #142b49; padding-top: 6px; }"
        "QTabBar#circuitFamily::tab { min-width: 0; padding: 6px 5px; background: #e7edf5; color: #52647a; border: none; border-radius: 3px; }"
        "QTabBar#circuitFamily::tab:selected { background: @primary; color: white; }"
        "QRadioButton::indicator { width: 12px; height: 12px; border: 1px solid #94a3b8; border-radius: 7px; background: #ffffff; }"
        "QRadioButton::indicator:checked { width: 6px; height: 6px; border: 4px solid #2563eb; }"
        "QCheckBox::indicator { width: 15px; height: 15px; background: #ffffff; border: 1px solid #a7b7c9; border-radius: 4px; }"
        "QCheckBox::indicator:checked { background: #2563eb; border-color: #2563eb; image: url(:/checked.svg); }"), scale));
    layout()->setContentsMargins(px(10), px(9), px(10), px(9));
    layout()->setSpacing(px(9));
    body->setSpacing(px(9));
    body->itemAt(0)->layout()->setSpacing(px(6));
    auto *right = heading->parentWidget()->layout();
    right->setContentsMargins(px(11), px(9), px(11), px(9));
    right->setSpacing(px(6));
    for (auto *form : pages->findChildren<QFormLayout *>()) {
        form->setVerticalSpacing(px(7));
        form->setContentsMargins(0, px(4), 0, 0);
    }
    for (auto *grid : heuristicPage->findChildren<QGridLayout *>())
        grid->setVerticalSpacing(px(5));
    fixedPage->layout()->setSpacing(px(6));
    runButton->setMinimumWidth(px(110));
    for (int i = 0; i < methodButtons.size(); ++i) {
        methodButtons.at(i)->parentWidget()->layout()->setSpacing(px(5));
        LayoutMethods::scaleCard(methodButtons.at(i), LayoutMethods::all.at(i), scale);
    }
    for (auto *scheme : heuristicPage->findChildren<QToolButton *>()) {
        const int side = px(scale < 90 ? 80 : 96);
        scheme->setIconSize(QSize(side, side));
        scheme->setMinimumHeight(side + px(14) + scheme->fontMetrics().height());
    }
    for (auto *status : {lgdBackend.status, largeBackend.status}) {
        status->setMargin(px(8));
        status->setMinimumHeight(status->fontMetrics().height() + px(16));
    }
}

void LayoutDialog::resizeEvent(QResizeEvent *event)
{
    QDialog::resizeEvent(event);
    if (!body) return;
    const int scale = dialogScale(size());
    if (scale != controlScale) applyScale(scale);
    // The layout can still have its previous geometry during a scale change.
    const int available = contentsRect().width() - 2 * layout()->contentsMargins().left() - body->spacing()
                        - style()->pixelMetric(QStyle::PM_ScrollBarExtent);
    // Reserve room for the widest options page, so switching algorithms
    // never makes the dialog jump between a row and a column.
    int panelWidth = px(285);
    for (int i = 0; i < pages->count(); ++i)
        panelWidth = qMax(panelWidth, pages->widget(i)->minimumSizeHint().width() + px(22));
    const int sidebar = available - panelWidth;
    // Drop decorative icons before moving options beneath the method list.
    const bool compact = sidebar < px(226);
    int minimum = px(174);
    for (auto *button : methodButtons)
        minimum = qMax(minimum, LayoutMethods::arrangeCard(button, compact));
    const bool narrow = sidebar < minimum;
    for (auto *button : methodButtons) {
        button->findChild<QLabel *>("methodHint")->setVisible(!narrow);
        button->layout()->activate();
    }
    body->setDirection(narrow ? QBoxLayout::TopToBottom : QBoxLayout::LeftToRight);
    body->setStretch(0, narrow ? 0 : 2);
}

LayoutDialog::~LayoutDialog()
{
    // QProcess can emit a final error during destruction, after the labels
    // it updates have been deleted by the dialog.
    for (auto *probe : {lgdBackend.probe, largeBackend.probe}) {
        if (!probe || probe->state() == QProcess::NotRunning) continue;
        probe->disconnect(this);
        probe->kill();
        probe->waitForFinished(1000);
    }
}

QString LayoutDialog::selectedFile() const
{
    return source->currentData().toString();
}

LayoutOptions LayoutDialog::options() const
{
    // Keep LGD export preferences when browsing methods in the dialog.
    auto selected = settings;
    if (selected.method == LayoutMethod::Large2DDWave) {
        selected.generateVisualizations = false;
        selected.generateLatex = false;
        selected.generateStageSnapshots = false;
    }
    return selected;
}

void LayoutDialog::updateRunButton()
{
    const bool hasInput = hasEditor || !selectedFile().isEmpty();
    source->setToolTip(source->currentData(Qt::ToolTipRole).toString());
    const QString issue = pages->currentWidget() == sequentialPage
        ? SequentialLayout::validate(settings) : QString();
    validationError->setText(issue);
    validationError->setVisible(!issue.isEmpty());
    const bool needsBackend = pages->currentWidget() == fixedPage && !selectedBackend().ready;
    runButton->setEnabled(hasInput && issue.isEmpty() && !needsBackend);
    QString hint;
    if (!hasInput) hint = tr("Choose a Verilog file before starting placement and routing.");
    else if (!issue.isEmpty()) hint = issue;
    else if (needsBackend) hint = selectedBackend().status->text();
    else hint = tr("Place gates and route connections for the selected Verilog source.");
    runButton->setToolTip(hint);
    runButton->setAccessibleDescription(hint);
}

void LayoutDialog::selectMethod(LayoutMethod method)
{
    settings.method = method;
    heading->setText(LayoutMethods::title(method));
    description->setText(LayoutMethods::description(method));
    const bool feedback = method == LayoutMethod::CyclicFeedback;
    if (feedback || method == LayoutMethod::RegisterCut) {
        const QSignalBlocker block(sequentialSpacing);
        sequentialSpacing->setValue(feedback ? settings.feedbackSpacing : settings.cutSpacing);
        sequentialClock->setCurrentIndex(feedback ? 1 : 0);
        feedbackOptions->setVisible(feedback);
        pages->setCurrentWidget(sequentialPage);
    } else if (LayoutMethods::usesFixedBackend(method)) {
        pages->setCurrentWidget(fixedPage);
        const bool large = method == LayoutMethod::Large2DDWave;
        lgdBackend.status->setVisible(!large);
        largeBackend.status->setVisible(large);
        largeResultHint->setVisible(large);
        for (auto *option : fixedExports) option->setVisible(!large);
        auto &backend = selectedBackend();
        if (!backend.probe) checkBackend(backend);
    } else {
        pages->setCurrentWidget(method == LayoutMethod::Heuristic ? heuristicPage : searchPage);
    }
    // A hidden settings page (especially the expanded GA options) should
    // not reserve space or force scrolling in the active algorithm.
    for (int i = 0; i < pages->count(); ++i) {
        auto *page = pages->widget(i);
        const auto policy = page == pages->currentWidget() ? QSizePolicy::Expanding : QSizePolicy::Ignored;
        page->setSizePolicy(policy, policy);
    }
    updateRunButton();
}

namespace {
QSpinBox *integerInput(QWidget *parent, int minimum, int maximum, int value)
{
    auto *input = new QSpinBox(parent);
    input->setRange(minimum, maximum);
    input->setValue(value);
    return input;
}
}

QWidget *LayoutDialog::searchOptions()
{
    auto *page = new QWidget;
    auto *form = new QFormLayout(page);
    form->setRowWrapPolicy(QFormLayout::WrapLongRows);
    form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    auto *phases = new QComboBox(page);
    phases->addItem(tr("4 phases"), 4);
    phases->addItem(tr("3 phases"), 3);
    phases->setCurrentIndex(phases->findData(settings.phaseCount));
    phases->setToolTip(tr("Choose how many clock phases repeat in one cycle."));
    auto *attempts = integerInput(page, 8, 600, settings.maxAttempts);
    attempts->setSingleStep(8);
    attempts->setToolTip(tr("Limit the number of candidate layouts to try. The time budget may stop the search earlier."));
    auto *budget = integerInput(page, 1, 3600, static_cast<int>(settings.timeBudgetSeconds));
    budget->setSuffix(tr(" s"));
    budget->setToolTip(tr("Set the time available for the layout search, in seconds."));
    form->addRow(tr("Clock cycle"), phases);
    form->addRow(tr("Search attempts"), attempts);
    form->addRow(tr("Time budget"), budget);
    connect(phases, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
            [this, phases] { settings.phaseCount = phases->currentData().toInt(); });
    connect(attempts, QOverload<int>::of(&QSpinBox::valueChanged), this,
            [this](int n) { settings.maxAttempts = n; });
    connect(budget, QOverload<int>::of(&QSpinBox::valueChanged), this,
            [this](int n) { settings.timeBudgetSeconds = n; });
    return page;
}

QWidget *LayoutDialog::sequentialOptions()
{
    auto *page = new QWidget;
    auto *form = new QFormLayout(page);
    form->setRowWrapPolicy(QFormLayout::WrapLongRows);
    form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);

    auto *states = new QLineEdit(settings.statePairs, page);
    states->setObjectName("statePairs");
    states->setPlaceholderText(tr("Auto-detect"));
    states->setToolTip(tr("Each pair connects a next-state output D to a state input Q. Separate pairs with commas."));
    form->addRow(tr("State pairs (D:Q)"), states);
    connect(states, &QLineEdit::textChanged, this, [this](const QString &text) {
        settings.statePairs = text;
        updateRunButton();
    });

    auto *intervals = new QLineEdit(settings.iiCandidates, page);
    intervals->setObjectName("iiCandidates");
    intervals->setPlaceholderText(tr("4,8,12,16"));
    intervals->setToolTip(tr("Initiation intervals in clock epochs. Enter positive multiples of four separated by commas."));
    form->addRow(tr("II candidates (×4)"), intervals);
    connect(intervals, &QLineEdit::textChanged, this, [this](const QString &text) {
        settings.iiCandidates = text;
        updateRunButton();
    });

    sequentialClock = new QStackedWidget(page);
    sequentialClock->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    auto *freeClock = new QLabel(tr("Free · 4 phases"), sequentialClock);
    freeClock->setIndent(px(9));
    sequentialClock->addWidget(freeClock);
    auto *clock = new QComboBox(sequentialClock);
    clock->setObjectName("sequentialClock");
    clock->addItem(tr("Free · 4 phases"), false);
    clock->addItem(tr("USE · 4 phases"), true);
    clock->setCurrentIndex(clock->findData(settings.useFixedClock));
    clock->setToolTip(tr("Let the solver assign clock phases freely or use the fixed USE grid."));
    sequentialClock->addWidget(clock);
    form->addRow(tr("Clock scheme"), sequentialClock);
    connect(clock, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
            [this, clock] { settings.useFixedClock = clock->currentData().toBool(); });

    auto *limit = integerInput(page, 1, 4, settings.maxSamePhase);
    limit->setObjectName("maxSamePhase");
    limit->setToolTip(tr("Maximum consecutive tiles with the same phase along a route."));
    form->addRow(tr("Same-phase limit"), limit);
    connect(limit, QOverload<int>::of(&QSpinBox::valueChanged), this, [this](int value) {
        settings.maxSamePhase = value;
        updateRunButton();
    });

    sequentialSpacing = integerInput(page, 2, 99999, settings.cutSpacing);
    sequentialSpacing->setObjectName("sequentialSpacing");
    sequentialSpacing->setSuffix(tr(" tiles"));
    sequentialSpacing->setToolTip(tr("Increase the spacing between gates to leave more room for routing."));
    form->addRow(tr("Gate spacing"), sequentialSpacing);
    connect(sequentialSpacing, QOverload<int>::of(&QSpinBox::valueChanged), this, [this](int value) {
        if (settings.method == LayoutMethod::CyclicFeedback) settings.feedbackSpacing = value;
        else settings.cutSpacing = value;
        updateRunButton();
    });

    feedbackOptions = new QWidget(page);
    feedbackOptions->setObjectName("feedbackOptions");
    feedbackOptions->setStyleSheet("QWidget#feedbackOptions { background: transparent; }");
    auto *checks = new QVBoxLayout(feedbackOptions);
    checks->setContentsMargins(0, 0, 0, 0);
    auto *seed = new QCheckBox(tr("Try feedback-aware placements"), feedbackOptions);
    seed->setObjectName("feedbackPlacementSeeds");
    seed->setToolTip(tr("Try extra gate arrangements that can shorten feedback paths. This can increase search time."));
    seed->setChecked(settings.feedbackPlacementSeeds);
    connect(seed, &QCheckBox::toggled, this, [this](bool on) { settings.feedbackPlacementSeeds = on; });
    checks->addWidget(seed);
    auto *align = new QCheckBox(tr("Align state outputs to the same epoch"), feedbackOptions);
    align->setObjectName("alignStateOutputs");
    align->setToolTip(tr("Require all next-state outputs (D) to be ready at the same clock epoch."));
    align->setChecked(settings.alignStateOutputs);
    connect(align, &QCheckBox::toggled, this, [this](bool on) { settings.alignStateOutputs = on; });
    checks->addWidget(align);
    form->addRow(feedbackOptions);
    return page;
}

QWidget *LayoutDialog::heuristicOptions(QPushButton *fixedChoice)
{
    auto *page = new QWidget;
    auto *grid = new QGridLayout(page);
    grid->setContentsMargins(0, 0, 0, 0);
    auto *schemes = new QButtonGroup(page);
    auto *shortcut = new QLabel(tr("For layered graph drawing, <a href=\"lgd\">switch to %1</a>.")
                               .arg(LayoutMethods::title(LayoutMethod::Fixed2DDWave)), page);
    shortcut->setObjectName("lgdShortcut");
    shortcut->setWordWrap(true);
    shortcut->setTextInteractionFlags(Qt::TextBrowserInteraction);
    connect(shortcut, &QLabel::linkActivated, fixedChoice, &QPushButton::click);
    auto *row = new QHBoxLayout;
    using Scheme = fcngraph::CLOCK_SCHEME;
    for (auto type : {Scheme::USE, Scheme::RES, Scheme::TDD}) {
        const auto name = FixedClock::name(type);
        auto *scheme = new QToolButton(page);
        scheme->setObjectName("clockPreview");
        scheme->setToolButtonStyle(Qt::ToolButtonTextUnderIcon);
        scheme->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Minimum);
        scheme->setText(name);
        scheme->setIcon(clockPreview(type));
        scheme->setCheckable(true);
        scheme->setToolTip(tr("Use the %1 clock grid for genetic placement and A* routing.").arg(name));
        if (type == Scheme::TDD) {
            shortcut->setVisible(settings.clockScheme == name);
            connect(scheme, &QToolButton::toggled, shortcut, &QLabel::setVisible);
        }
        scheme->setChecked(settings.clockScheme == name);
        schemes->addButton(scheme);
        row->addWidget(scheme);
        connect(scheme, &QToolButton::clicked, this, [this, scheme] { settings.clockScheme = scheme->text(); });
    }
    grid->addLayout(row, 0, 0, 1, 2);
    grid->addWidget(shortcut, 1, 0, 1, 2);

    auto *mode = new QHBoxLayout;
    mode->setSpacing(px(12));
    mode->addWidget(new QLabel(tr("Grid size"), page));
    auto *automatic = new QRadioButton(tr("Automatic"), page);
    auto *manual = new QRadioButton(tr("Manual"), page);
    automatic->setToolTip(tr("Try different grid sizes and clock offsets to find a routable layout."));
    manual->setToolTip(tr("Use only the width and height you enter, with the clock origin fixed at (0, 0)."));
    automatic->setObjectName("automaticGrid");
    manual->setObjectName("manualGrid");
    automatic->setChecked(settings.automaticGrid);
    manual->setChecked(!settings.automaticGrid);
    mode->addWidget(automatic);
    mode->addWidget(manual);
    mode->addStretch();
    grid->addLayout(mode, 2, 0, 1, 2);

    auto *fields = new QStackedWidget(page);
    fields->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    const auto addGridPage = [fields] {
        auto *panel = new QWidget;
        auto *layout = new QGridLayout(panel);
        layout->setContentsMargins(0, 0, 0, 0);
        layout->setColumnStretch(0, 1);
        layout->setColumnStretch(1, 1);
        fields->addWidget(panel);
        return layout;
    };
    const auto field = [this](QGridLayout *layout, int row, int column, const QString &label,
                              int &value, int minimum, int maximum = 99999) {
        auto *input = integerInput(layout->parentWidget(), minimum, maximum, value);
        auto *name = new QLabel(label, layout->parentWidget());
        name->setBuddy(input);
        layout->addWidget(name, row, column);
        layout->addWidget(input, row + 1, column);
        connect(input, QOverload<int>::of(&QSpinBox::valueChanged), this, [&value](int n) { value = n; });
        return input;
    };
    auto *search = addGridPage();
    auto *goal = new QComboBox(search->parentWidget());
    goal->setObjectName("gridGoal");
    goal->addItem(tr("Minimize area"), false);
    goal->addItem(tr("First legal layout"), true);
    goal->setToolTip(tr("Stop at the first valid layout or keep searching for a smaller one within the time budget."));
    goal->setCurrentIndex(goal->findData(settings.firstFeasible));
    connect(goal, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
            [this, goal] { settings.firstFeasible = goal->currentData().toBool(); });
    auto *goalLabel = new QLabel(tr("Search goal"), search->parentWidget());
    goalLabel->setBuddy(goal);
    search->addWidget(goalLabel, 0, 0);
    search->addWidget(goal, 1, 0);
    auto *budget = field(search, 0, 1, tr("Time budget"), settings.gridBudgetSeconds, 1, 3600);
    budget->setObjectName("gridBudgetSeconds");
    budget->setSuffix(tr(" s"));
    budget->setToolTip(tr("Set the time available for the layout search, in seconds."));

    auto *dimensions = addGridPage();
    auto *gridWidth = field(dimensions, 0, 0, tr("Grid width"), settings.width, 1);
    gridWidth->setObjectName("gridWidth");
    gridWidth->setToolTip(tr("Set the number of clock tiles per row."));
    auto *gridHeight = field(dimensions, 0, 1, tr("Grid height"), settings.height, 1);
    gridHeight->setObjectName("gridHeight");
    gridHeight->setToolTip(tr("Set the number of clock tiles per column."));
    fields->setCurrentIndex(settings.automaticGrid ? 0 : 1);
    connect(automatic, &QRadioButton::toggled, this, [this, fields](bool checked) {
        settings.automaticGrid = checked;
        fields->setCurrentIndex(checked ? 0 : 1);
    });
    grid->addWidget(fields, 3, 0, 1, 2);
    field(grid, 4, 0, tr("Generations"), settings.generations, 1)
        ->setToolTip(tr("Limit how many generations the genetic algorithm runs per grid trial."));
    field(grid, 4, 1, tr("Population"), settings.population, 2)
        ->setToolTip(tr("Set the number of candidate placements in a generation."));
    grid->setRowStretch(6, 1);
    return page;
}

QWidget *LayoutDialog::fixedClockOptions()
{
    auto *page = new QWidget;
    auto *layout = new QVBoxLayout(page);
    layout->setContentsMargins(0, px(4), 0, 0);
    for (auto *backend : {&lgdBackend, &largeBackend}) {
        auto *status = backend->status = new QLabel(page);
        status->setObjectName(backend == &lgdBackend ? "backendStatus" : "largeBackendStatus");
        status->setWordWrap(true);
        status->setTextFormat(Qt::PlainText);
        layout->addWidget(status);
    }
    auto *exports = new QLabel(tr("Optional exports"), page);
    exports->setObjectName("exportHeading");
    fixedExports.append(exports);
    layout->addWidget(exports);
    const auto addExport = [this, page, layout](const QString &text, const QString &hint, bool &value) {
        auto *check = new QCheckBox(text, page);
        fixedExports.append(check);
        check->setToolTip(hint);
        check->setChecked(value);
        connect(check, &QCheckBox::toggled, this, [&value](bool on) { value = on; });
        layout->addWidget(check);
    };
    addExport(tr("Circuit diagrams (SVG)"), tr("Save scalable circuit diagrams in the layout output folder."),
              settings.generateVisualizations);
    addExport(tr("Final clock layout (LaTeX)"), tr("Save the final clock layout as LaTeX source for typesetting."),
              settings.generateLatex);
    addExport(tr("Intermediate layouts (TeX)"), tr("Save TeX snapshots to compare the stages of placement and routing."),
              settings.generateStageSnapshots);
    largeResultHint = new QLabel(tr("After validation, iFCN saves the .ifcn layout and a JSON summary. "
                                    "Layout Info lists both total and repeat crossings. "
                                    "Very large layouts open in gate preview only."), page);
    largeResultHint->setObjectName("largeResultHint");
    largeResultHint->setWordWrap(true);
    layout->addWidget(largeResultHint);
    layout->addStretch();
    return page;
}

LayoutDialog::Backend &LayoutDialog::selectedBackend()
{
    return settings.method == LayoutMethod::Large2DDWave ? largeBackend : lgdBackend;
}

void LayoutDialog::checkBackend(Backend &backend)
{
    auto *probe = backend.probe = new QProcess(this);
    auto *backendStatus = backend.status;
    const bool large = &backend == &largeBackend;
    const auto finish = [this, &backend, backendStatus](bool ready, const QString &text) {
        backend.ready = ready;
        backendStatus->setStyleSheet(UiScale::style(ready
            ? "color: #116552; background: #e6f7f1; border-radius: 6px;"
            : "color: #92400e; background: #fff4de; border-radius: 6px;", controlScale));
        backendStatus->setText(text);
        backendStatus->updateGeometry();
        updateRunButton();
    };
    if (!VerilogHandler::configureFixedClockProcess(*probe)) {
        finish(false, tr("2DDWave backend missing. Set IFCN_LAYOUT_ROOT to the layout backend directory."));
        return;
    }

    backendStatus->setText(tr("Checking Python and iFCN_Lab…"));
    backendStatus->setToolTip(probe->program());
    connect(probe, &QProcess::errorOccurred, this, [finish](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart)
            finish(false, tr("Cannot start Python. Check IFCN_LAYOUT_PYTHON."));
    });
    connect(probe, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), this,
            [probe, backendStatus, finish, large](int code, QProcess::ExitStatus status) {
        if (code == 0 && status == QProcess::NormalExit) {
            finish(true, tr("Python backend ready · iFCN_Lab"));
        } else {
            const QString error = QString::fromLocal8Bit(probe->readAllStandardError()).trimmed();
            backendStatus->setToolTip(probe->program() + "\n" + error);
            const QString reason = error.section('\n', -1).left(160);
            if (reason.contains("iFCN_Lab"))
                finish(false, tr("Build iFCN_Lab with IFCN_BUILD_LAYOUT_BINDINGS=ON or set IFCN_LAYOUT_BINDINGS_DIR."));
            else if (large)
                finish(false, tr("2DDWave-LGD Large backend unavailable. %1").arg(reason));
            else
                finish(false, tr("Check the Python dependencies. %1").arg(reason));
        }
    });
    const auto imports = large
        ? QStringLiteral("from lib import iFCN_Lab; from main.large_2ddwave import solver_executable; solver_executable()")
        : QStringLiteral("from lib import iFCN_Lab; from src.normalGraphDraw import NormalGraphDraw");
    probe->setArguments({"-B", "-c", imports});
    probe->start();
    QTimer::singleShot(15000, probe, [probe] {
        if (probe->state() == QProcess::Running) probe->kill();
    });
}
