#include "DesignHome.h"
#include "DesignFile.h"
#include "DesignPreview.h"
#include "TabbedMainWindow.h"
#include "ui/UiScale.h"
#include "ui/widgets/AlgorithmReferencesDialog.h"
#include "ui/widgets/ContactUsDialog.h"
#include "ui/widgets/PreferencesDialog.h"
#include "ui/widgets/UpdateDialog.h"

#include <QBoxLayout>
#include <QFileDialog>
#include <QLabel>
#include <QMenuBar>
#include <QPushButton>
#include <QResizeEvent>
#include <QScrollArea>

namespace
{
QPushButton *button(const char *name, const QString &text, QWidget *parent)
{
    auto *b = new QPushButton(text, parent);
    b->setObjectName(name);
    b->setCursor(Qt::PointingHandCursor);
    b->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    return b;
}

QLabel *label(const char *name, const QString &text, QWidget *parent)
{
    auto *l = new QLabel(text, parent);
    l->setObjectName(name);
    l->setTextFormat(Qt::PlainText);
    l->setAttribute(Qt::WA_TransparentForMouseEvents);
    return l;
}
} // namespace

DesignHome::DesignHome(TabbedMainWindow *window, QWidget *parent)
    : QMainWindow(parent, Qt::Widget), host(window)
{
    setObjectName("designHome");
    setWindowFlags(Qt::Widget);
    menuBar()->hide();
    auto *file = menuBar()->addMenu(tr("&File"));
    auto *create = file->addMenu(tr("&New"));
    auto *fcn =
        create->addAction(tr("FCN · QCA Design"), host, &TabbedMainWindow::openNewTab, QKeySequence::New);
    auto *mol = create->addAction(
        tr("MolFCN · SIM(7) Design"), this, [this] { host->openMolecularTab(); }, QKeySequence("Ctrl+Shift+N"));
    auto *sw = create->addAction(tr("MolFCN · 2×2 Switch"), this,
                                 [this] { host->openMolecularTab(":/molecular/examples/switch_2x2.qll"); });
    auto *fpga = create->addAction(tr("MolFCN · 32-lane FPGA"), this, [this] { host->openArray32Tab(); });
    auto *open = file->addAction(tr("&Open"), this, &DesignHome::openFile, QKeySequence::Open);
    for (auto *action : {fcn, mol, open}) {
        action->setShortcutContext(Qt::WidgetWithChildrenShortcut);
        addAction(action);
    }
    PreferencesDialog::addToEditMenu(this, menuBar()->addMenu(tr("&Edit")));
    auto *help = menuBar()->addMenu(tr("&Help"));
    help->setObjectName("helpMenu");
    help->addAction(tr("Check for Updates…"), this, [this] { UpdateDialog::check(host); })
        ->setObjectName("checkForUpdates");
    help->addAction(tr("Research Timeline…"), this, [this] { AlgorithmReferencesDialog(this).exec(); })
        ->setObjectName("algorithmReferences");
    help->addAction(tr("Contact Us…"), this, [this] { ContactUsDialog(this).exec(); })
        ->setObjectName("contactUs");

    auto *page = new QWidget;
    auto *stack = new QVBoxLayout(page);
    stack->setSpacing(0);
    stack->setContentsMargins(0, 0, 0, 0);
    tabs = new QWidget(page);
    tabs->setFixedHeight(30);
    stack->addWidget(tabs);
    scroll = new QScrollArea(page);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setAlignment(Qt::AlignCenter);
    stack->addWidget(scroll, 1);
    setCentralWidget(page);

    content = new QWidget;
    content->setObjectName("homeContent");
    column = new QVBoxLayout(content);
    column->setContentsMargins(0, 0, 0, 0);
    auto *header = new QHBoxLayout;
    logo = label("homeLogo", {}, content);
    header->setSpacing(10);
    header->addWidget(logo);
    header->addWidget(label("homeTitle", "iFCN", content));
    header->addWidget(label("homeSubtitle", tr("Choose a design workspace"), content));
    header->addStretch();
    auto *browse = button("homeOpen", tr("Open Design…"), content);
    browse->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
    browse->setToolTip(tr("Open an FCN or MolFCN project, layout or Verilog source."));
    connect(browse, &QPushButton::clicked, open, &QAction::trigger);
    header->addWidget(browse);
    column->addLayout(header);

    families = new QHBoxLayout;
    column->addLayout(families);
    using Kind = DesignPreview::Kind;
    for (auto kind : {Kind::FCN, Kind::MolFCN}) {
        const bool molecular = kind == Kind::MolFCN;
        auto *family = new QWidget(content);
        family->setObjectName("family");
        auto *box = new QVBoxLayout(family);
        auto *preview = new DesignPreview(kind, family);
        preview->setObjectName("devicePreview");
        preview->setAccessibleName(molecular ? tr("SIM(7) molecular AND gate") : tr("QCA AND gate"));
        box->addWidget(preview);
        auto *title = label("familyTitle", molecular ? "MolFCN" : "FCN", family);
        box->addWidget(title);
        auto *summary = label(
            "familySummary",
            molecular ? tr("Build SIM(7) molecular circuits and simulate them with DB17 or PULSE.")
                      : tr("Design and simulate QCA circuits. Route large Verilog netlists with 2DDWave-LGD Large."),
            family);
        summary->setWordWrap(true);
        summary->setAlignment(Qt::AlignLeft | Qt::AlignTop);
        box->addWidget(summary, 1);
        auto *enter = button(molecular ? "homeMolFCN" : "homeFCN",
                             molecular ? tr("New MolFCN Design") : tr("New FCN Design"), family);
        connect(enter, &QPushButton::clicked, molecular ? mol : fcn, &QAction::trigger);
        box->addWidget(enter);
        auto *tools = new QHBoxLayout;
        box->addLayout(tools);
        if (molecular) {
            auto *example = button("homeSwitch", tr("2×2 Switch"), family);
            connect(example, &QPushButton::clicked, sw, &QAction::trigger);
            tools->addWidget(example, 1);
            auto *array = button("homeArray32", tr("32-lane FPGA"), family);
            connect(array, &QPushButton::clicked, fpga, &QAction::trigger);
            tools->addWidget(array, 1);
        } else {
            auto *manual = button("homeManual", tr("QCA Canvas"), family);
            connect(manual, &QPushButton::clicked, host, &TabbedMainWindow::openManualTab);
            tools->addWidget(manual, 1);
            auto *source = button("homeVerilog", tr("Import Verilog…"), family);
            connect(source, &QPushButton::clicked, this, [this] {
                const auto path = QFileDialog::getOpenFileName(this, tr("Import Verilog"), {},
                                                               tr("Verilog source (*.v *.sv)"));
                if (!path.isEmpty())
                    host->openFileInNewTab(path);
            });
            tools->addWidget(source, 1);
        }
        families->addWidget(family, 1);
    }
    auto *history = new QVBoxLayout;
    history->setSpacing(0);
    column->addLayout(history);
    history->addWidget(label("homeRecentTitle", tr("Recent Designs"), content));
    hint = label("homeHint", tr("Drop a layout, project or Verilog file here."), content);
    hint->setWordWrap(true);
    history->addWidget(hint);
    for (int i = 0; i < 4; ++i) {
        auto *row = button("homeRecent", {}, content);
        auto *line = new QHBoxLayout(row);
        line->setContentsMargins(6, 4, 6, 4);
        line->addWidget(label("recentType", {}, row));
        auto *name = label("recentName", {}, row);
        auto *directory = label("recentFolder", {}, row);
        for (auto *field : {name, directory})
            field->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        line->addWidget(name, 2);
        line->addWidget(directory, 3);
        connect(row, &QPushButton::clicked, this, [this, row] {
            const auto path = row->property("path").toString();
            if (QFileInfo(path).isFile())
                host->openFileInNewTab(path);
            else
                refresh();
        });
        recent.append(row);
        history->addWidget(row);
    }
    scroll->setWidget(content);
    UiScale::installZoomShortcuts(this);
    UiScale::onChanged(this, [this] {
        scale = 0;
        reflow();
    });
    UiScale::onLanguageChanged(this, [this] { reflow(); });
}

void DesignHome::openFile()
{
    const auto path = DesignFile::chooseDesign(this);
    if (!path.isEmpty())
        host->openFileInNewTab(path);
}

void DesignHome::refresh()
{
    const auto paths = DesignFile::recentDesigns();
    hint->setVisible(paths.isEmpty());
    for (int i = 0; i < recent.size(); ++i) {
        const auto path = paths.value(i);
        auto *row = recent[i];
        row->setProperty("path", path);
        row->setAccessibleName(QFileInfo(path).fileName());
        row->setToolTip(QDir::toNativeSeparators(path));
        row->findChild<QLabel *>("recentType")->setText(DesignFile::isMolecular(path) ? "MolFCN" : "FCN");
        row->setVisible(!path.isEmpty());
    }
    reflow();
}

void DesignHome::showEvent(QShowEvent *event)
{
    QMainWindow::showEvent(event);
    refresh();
}

void DesignHome::resizeEvent(QResizeEvent *event)
{
    QMainWindow::resizeEvent(event);
    reflow();
}

void DesignHome::reflow()
{
    const int target = UiScale::workspacePercent(size());
    const auto px = [target](int n) { return UiScale::px(n, target); };
    if (scale != target) {
        scale = target;
        setFont(UiScale::uiFont(scale));
        menuBar()->setStyleSheet(UiScale::style("QMenu { font-size:12px; }", scale));
        content->setStyleSheet(UiScale::style(
            "QWidget#homeContent, QLabel, QPushButton { font-size:%1px; }"
            "QWidget#homeContent, QLabel { background:transparent; color:#52647a; }"
            "QLabel#homeTitle { font-size:26px; font-weight:600; color:#142b49; padding-right:6px; }"
            "QLabel#homeSubtitle { font-size:14px; }"
            "QLabel#familyTitle { font-size:18px; font-weight:600; color:#253242; }"
            "QLabel#homeRecentTitle { font-size:14px; font-weight:600; color:#253242; padding-bottom:6px; }"
            "QWidget#family { background:#ffffff; border:1px solid #c6d0dc; border-radius:5px; }"
            "QPushButton { min-height:0; padding:5px 7px; border-radius:3px; }"
            "QPushButton#homeFCN,QPushButton#homeMolFCN { background:@primary; color:white; "
            "border-color:@primary; font-weight:600; padding:7px; }"
            "QPushButton#homeFCN:hover,QPushButton#homeMolFCN:hover { background:@primaryHover; }"
            "QPushButton#homeRecent { padding:0; border:1px solid transparent; background:transparent; }"
            "QPushButton#homeRecent:hover { background:#eaf3fd; }"
            "QPushButton:focus,QPushButton#homeRecent:focus { border:1px solid @accent; }"
            "QLabel#recentType { color:#144d81; font-weight:600; min-width:65px; }"
            "QLabel#recentName { color:#253242; }",
            scale).arg(UiScale::workspaceFont(scale).pixelSize()));
        logo->setPixmap(QIcon(":/icons/ifcn.png").pixmap(px(40), px(40)));
    }
    const bool compact = height() < px(605) || width() < px(690);
    const bool tiny = height() < px(455);
    const int w = qMin(width() - px(36), px(840));
    const int gap = px(compact ? 8 : 16);
    column->setSpacing(gap);
    families->setSpacing(gap);
    content->findChild<QLabel *>("homeSubtitle")->setVisible(w > px(545));
    for (int i = 0; i < families->count(); ++i) {
        auto *family = families->itemAt(i)->widget();
        const int pad = px(compact ? 8 : 16);
        family->layout()->setContentsMargins(pad, pad, pad, pad);
        family->layout()->setSpacing(px(compact ? 5 : 9));
        auto *preview = family->findChild<QWidget *>("devicePreview");
        preview->setFixedHeight(px(compact ? 88 : 130));
        preview->setVisible(!tiny);
        family->findChild<QLabel *>("familySummary")->setVisible(!tiny);
        family->layout()->activate();
    }
    column->invalidate();
    column->activate();
    const int width = qMax(w, column->minimumSize().width());
    const int h = tiny ? column->sizeHint().height() : column->totalHeightForWidth(width);
    content->resize(width, qMax(column->minimumSize().height(), h));
    for (auto *row : recent) {
        if (row->isHidden())
            continue;
        const QFileInfo file(row->property("path").toString());
        row->layout()->activate();
        auto *name = row->findChild<QLabel *>("recentName");
        auto *dir = row->findChild<QLabel *>("recentFolder");
        name->setText(name->fontMetrics().elidedText(file.fileName(), Qt::ElideMiddle, name->width()));
        dir->setText(dir->fontMetrics().elidedText(QDir::toNativeSeparators(file.absolutePath()), Qt::ElideLeft,
                                                   dir->width()));
    }
}
