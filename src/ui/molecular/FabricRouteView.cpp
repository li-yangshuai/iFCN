#include "FabricRouteView.h"
#include "FabricVoltageDialog.h"
#include "MolecularPage.h"
#include <QDateTime>
#include <QUuid>
#include "FabricSchematic.h"
#include <QStackedWidget>
#include "ui/UiScale.h"
#include "ui/widgets/PreferencesDialog.h"
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QFrame>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLabel>
#include <QListWidget>
#include <QMenu>
#include <QPlainTextEdit>
#include <QProcess>
#include <QPushButton>
#include <QSaveFile>
#include <QScreen>
#include <QScrollBar>
#include <QSignalBlocker>
#include <QSplitter>
#include <QStandardPaths>
#include <QTabWidget>
#include <QTemporaryDir>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>
#include <QPainter>

namespace fabric
{
QString t(const char *english, const char *chinese)
{
    return UiScale::bilingual(english, chinese);
}

namespace
{
QString workspace()
{
    const QString configured = qEnvironmentVariable("IFCN_MOLFCN_ROOT").trimmed();
    if (!configured.isEmpty())
        return QDir(configured).absolutePath();
    // A neighboring checkout is a convenience for local development only.
    const QDir bin(QCoreApplication::applicationDirPath()), build(QStringLiteral(IFCN_PROJECT_BINARY_DIR));
    if (bin == build || QDir(bin.filePath("..")) == build)
        return QDir(QStringLiteral(IFCN_PROJECT_SOURCE_DIR)).absoluteFilePath("../molfcn");
    return {};
}
QString interpreter()
{
    const auto configured = qEnvironmentVariable("IFCN_FABRIC_PYTHON").trimmed();
    if (!configured.isEmpty())
        return QStandardPaths::findExecutable(configured);
    for (const auto &name : {QStringLiteral("python3"), QStringLiteral("python")}) {
        const auto path = QStandardPaths::findExecutable(name);
        if (!path.isEmpty() && !path.contains("/Microsoft/WindowsApps/", Qt::CaseInsensitive))
            return path;
    }
    return {};
}
bool hasTool(const QString &name)
{
    const auto root = workspace();
    return !root.isEmpty() && QFileInfo(QDir(root).filePath("fpga_fabric/" + name + ".py")).isFile();
}
QLabel *label(QString text, QString id = {})
{
    auto *l = new QLabel(text);
    l->setTextFormat(Qt::PlainText);
    l->setObjectName(id);
    return l;
}
QIcon marker(QColor c)
{
    QPixmap tile(18, 18);
    tile.fill(Qt::transparent);
    QPainter p(&tile);
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(QPen(c, 2.4, Qt::SolidLine, Qt::RoundCap));
    p.drawLine(2, 9, 16, 9);
    p.setBrush(c);
    p.drawEllipse(6, 6, 6, 6);
    return QIcon(tile);
}
QStringList strings(QJsonArray a)
{
    QStringList out;
    for (auto v : a)
        out.append(v.toString("–"));
    return out;
}
const char *sheet = R"CSS(
QDialog#fabricRouteDialog { background:#111c2c; color:#dce7f4; }
QDialog#fabricRouteDialog QWidget { font-size:13px; color:#cfdeec; }
QFrame#side, QFrame#deck, QFrame#tools { background:#18283b; border:1px solid #2b3f55; border-radius:6px; }
QLabel { background:transparent; border:0; }
QLabel#title {font-size:17px;font-weight:600;color:#f0f6fd;}
QLabel#metric {font-size:14px;font-weight:600;color:#e4f1ff;}
QLabel#muted {color:#96afc7;font-size:12px;}
QLabel#pass {color:#63e4bd;font-weight:600;}
QLabel#error {color:#ffa787;}
QPushButton,QToolButton,QComboBox {background:#22384e;border:1px solid #385169;border-radius:4px;padding:6px 12px;min-height:18px;}
QPushButton:hover,QToolButton:hover,QComboBox:hover{background:#304b65;border-color:#5680a8;}
QPushButton:checked,QToolButton:checked {background:#194d64;color:#91edff;border-color:#4095ab;}
QPushButton#fabricRun {background:#197cbe;color:white;font-weight:600;border:1px solid #4398d8;padding:6px 17px;}
QPushButton#fabricRun:hover {background:#228cd4;}
QPushButton:disabled,QToolButton:disabled,QComboBox:disabled{color:#7793ae;background:#1b2e43;}
QToolButton::menu-indicator { image:none; }
QComboBox {padding-right:22px;}
QComboBox QAbstractItemView,QMenu {background:#192c41;color:#dfebfa;selection-background-color:#255781;}
QMenu::item {padding:7px 20px;} QMenu::item:selected {background:#2b5581;}
QTabWidget::pane {border:0;background:#18283b;}
QTabBar::tab {background:#18283b; color:#9fb6ce;border:0;border-bottom:2px solid #2b3d54;padding:9px 12px;}
QTabBar::tab:selected{color:#eaf6ff;border-bottom:2px solid #48b5ff;}
QListWidget, QPlainTextEdit {background:#18283b;border:0;outline:none;font-family:"DejaVu Sans Mono",monospace;selection-background-color:#294c6e;}
QListWidget::item {padding:7px 5px;border-radius:4px;color:#c7d8e9;}
QListWidget::item:selected {background:#2b4b6c;color:white;}
QListWidget::item:hover{background:#203b56;}
QListWidget::item:disabled{color:#708395;}
QScrollBar:vertical{width:9px;background:#162537;} QScrollBar::handle:vertical{background:#44617e;border-radius:4px;}
QCheckBox {spacing:6px;color:#c7d8ea;}
QSplitter::handle{background:#111c2c;}
)CSS";

class Viewer final : public QDialog
{
    QTemporaryDir dir;
    QProcess *proc = new QProcess(this);
    QTimer timeout;
    QComboBox *circuit = new QComboBox;
    QPushButton *add = new QPushButton(t("Import Verilog…", "导入 Verilog…"));
    QPushButton *run = new QPushButton(t("Run implementation", "综合并布线"));
    QToolButton *exports = new QToolButton;
    QListWidget *nets = new QListWidget, *sites = new QListWidget;
    QPlainTextEdit *rtl = new QPlainTextEdit;
    QTabWidget *tabs = new QTabWidget;
    QLabel *status = label({}, "muted"), *summary = label({}, "metric"), *info = label({}, "muted");
    QLabel *cursor = label({}, "muted"), *selected = label({}, "metric"), *message = label({}, "muted");
    Canvas *canvas = new Canvas(this);
    Schematic *schematic = new Schematic(this);
    QStackedWidget *views = new QStackedWidget;
    QPushButton *mode = new QPushButton;
    QLabel *usage = label({}, "muted");
    QJsonObject data;
    QString path;
    QString file(const QString &name) const { return QDir(dir.path()).absoluteFilePath(name); }
    void setStatus(QString text, const QString &color)
    {
        status->setText(text);
        status->setToolTip(text);
        status->setStyleSheet("color:" + color + ";font-weight:600;");
    }
    void progress(QString stage)
    {
        const QStringList states{"synthesis", "mapping", "verification", "tracing", "project"};
        const QStringList names{t("Logic synthesis", "逻辑综合"), t("Placement and routing", "布局布线"),
                                t("SIM(7) verification", "逐周期验证"), t("Tracing nets", "追踪信号路径"),
                                t("Generating layout", "生成分子版图")};
        int i = states.indexOf(stage);
        if (i >= 0)
            setStatus(QString("%1/5   %2").arg(i + 1).arg(names[i]), "#87c9ff");
    }
    void fail(QString reason)
    {
        timeout.stop();
        run->setEnabled(true);
        circuit->setEnabled(true);
        add->setEnabled(true);
        setProperty("routeStatus", "error");
        setStatus(t("Cannot map design", "未生成版图"), "#ffa787");
        if (!data.isEmpty())
            reason = t("Still showing %1. ", "画布保留上次成功的 %1。").arg(data["name"].toString()) + reason;
        message->setText(reason.left(600));
        message->setToolTip(reason);
        message->setStyleSheet("color:#ffb08e;");
        message->setVisible(true);
        QMessageLogger().warning("%s", qPrintable(reason));
    }
    QProcess *probe = new QProcess(this);
    QToolButton *simulate = new QToolButton;
    QMenu *probeMenu = new QMenu(simulate);
    QString runDir;
    bool stopping = false;

    void probeNotice(const QString &text, bool error = false)
    {
        message->setStyleSheet(error ? "color:#ffa787;" : "color:#9edbff;");
        message->setText(text.left(440));
        message->setToolTip(text);
        message->show();
    }

    void endProbe(const QString &problem = {})
    {
        run->setEnabled(true);
        circuit->setEnabled(true);
        add->setEnabled(true);
        simulate->setMenu(probeMenu);
        simulate->setText(t("SCERPA cell", "SCERPA 单元仿真"));
        simulate->setEnabled(true);
        if (stopping || !problem.isEmpty())
        {
            setProperty("probeStatus", stopping ? "cancelled" : "error");
            probeNotice(stopping ? t("Simulation cancelled.", "已取消仿真。") : problem, !stopping);
            return;
        }
        QFile raw(runDir + "/result.json");
        QJsonObject result;
        if (raw.open(QIODevice::ReadOnly))
            result = QJsonDocument::fromJson(raw.readAll()).object();
        if (result.isEmpty() || result["design"] != data["name"] ||
            result["trace"].toArray().size() != result["steps"].toInt(-1) ||
            result["samples"].toArray().isEmpty())
            return endProbe(t("Incomplete SCERPA trace.", "SCERPA 波形不完整。"));
        const bool ok = result["pass"].toBool();
        setProperty("probeStatus", ok ? "passed" : "mismatch");
        setProperty("probeDir", runDir);
        const auto desc = QString("%1  ·  %2  ·  X%3  Y%4  ·  %5")
                              .arg(result["net"].toString(), result["block"].toString())
                              .arg(result["x"].toInt())
                              .arg(result["y"].toInt())
                              .arg(result["kind"].toString());
        const auto prefix = ok ? t("Cell verified", "单元验证通过") : t("Cell mismatch", "单元读出不符");
        probeNotice(prefix + "    " + desc + "    ·    " + QString::number(result["steps"].toInt()) +
                        t(" quasi-static steps", " 个准静态步"),
                    !ok);
        showFabricVoltage(this, result, runDir);
    }
    void startProbe(const QString &engine)
    {
        if (probe->state() != QProcess::NotRunning || proc->state() != QProcess::NotRunning ||
            property("routeStatus").toString() != "ready" || circuit->currentData().toString() != path)
            return;
        stopping = false;
        const QString root = qEnvironmentVariable("IFCN_SCERPA_RESULTS", QDir::homePath() + "/iFCN/SCERPA");
        runDir = QDir(root).absoluteFilePath(QDateTime::currentDateTime().toString("yyyyMMdd-HHmmss-zzz") +
                                             "-" + QUuid::createUuid().toString(QUuid::Id128).left(8));
        setProperty("probeStatus", "running");
        setProperty("probeDir", QString());
        run->setEnabled(false);
        circuit->setEnabled(false);
        add->setEnabled(false);
        simulate->setMenu(nullptr);
        simulate->setText(t("Cancel simulation", "取消仿真"));
        probeNotice(t("Selecting a SIM(7) cell on this net for SCERPA…",
                      "正在从布线中选取 SIM(7) 单元，准备 SCERPA 仿真…"));
        const int net = qMax(0, nets->currentRow() - 1);
        const QPoint target = mode->isChecked() ? QPoint(-1, -1) : canvas->target();
        nets->setCurrentRow(net + 1);
        tabs->setCurrentIndex(0);
        mode->setChecked(false);
        QStringList args = {"-B",       "-u",
                            "-m",       "fpga_fabric.scerpa_probe",
                            "--view",   file("view.json"),
                            "--net",    QString::number(net),
                            "--engine", engine,
                            "--out",    runDir};
        if (target.x() >= 0)
            args << "--target" << QString::number(target.x()) << QString::number(target.y());
        probe->setWorkingDirectory(workspace());
        const auto python = interpreter();
        if (python.isEmpty())
            return endProbe("Set IFCN_FABRIC_PYTHON to Python 3.");
        probe->start(python, args);
    }

    void setupProbe(QHBoxLayout *top)
    {
        simulate->setObjectName("fabricSimulate");
        simulate->setText(t("SCERPA cell", "SCERPA 单元仿真"));
        simulate->setEnabled(false);
        simulate->setToolTip(hasTool("scerpa_probe")
            ? t("Run SCERPA with MolFCN FFT on a routed SIM(7) cell. Zoom in to choose a nearby cell.",
                "使用 SCERPA 和 MolFCN 网格卷积仿真所选网络的一个单元。放大后优先选取视野中心附近的单元。")
            : t("SCERPA requires fpga_fabric/scerpa_probe.py in IFCN_MOLFCN_ROOT.",
                "SCERPA 需要 IFCN_MOLFCN_ROOT 下的 fpga_fabric/scerpa_probe.py。"));
        simulate->setStyleSheet(
            "QToolButton{background:#16564e;color:#e2fff6;border:1px solid #288a7f;"
            "font-weight:600;padding:6px 19px 6px 10px;} QToolButton:hover{background:#236f66;}"
            "QToolButton:disabled{color:#82a39f;background:#21384a;}"
            "QToolButton::menu-button{width:16px;border:0;}"
            "QToolButton::menu-arrow{image:url(:/chevron-down.svg);width:10px;height:7px;}");
        probeMenu->addAction(t("SCERPA + MolFCN FFT (default)", "SCERPA + MolFCN 网格卷积（默认）"), this,
                             [this] { startProbe("lattice"); });
        probeMenu->addAction(t("SCERPA + vectorized direct sum", "SCERPA + 向量化直接求和"), this,
                             [this] { startProbe("vectorized"); });
        probeMenu->addAction(t("Original SCERPA (slow)", "原版 SCERPA（耗时较长）"), this,
                             [this] { startProbe("original"); });
        probeMenu->addSeparator();
        probeMenu->addAction(
            t("Separate example · Compare two-stage NAND…", "独立示例 · 两级 NAND 对照实验…"), this,
            [this] { runFabricNand(this); });
        simulate->setMenu(probeMenu);
        simulate->setPopupMode(QToolButton::MenuButtonPopup);
        top->addWidget(simulate);
        connect(simulate, &QToolButton::clicked, this,
                [this]
                {
                    if (probe->state() == QProcess::NotRunning)
                        return startProbe("lattice");
                    stopping = true;
                    simulate->setEnabled(false);
                    probe->terminate();
                });
        connect(probe, &QProcess::readyReadStandardOutput, this,
                [this]
                {
                    while (probe->canReadLine())
                    {
                        const auto line = QString::fromUtf8(probe->readLine()).trimmed();
                        const auto parts = line.split(' ');
                        if (parts.size() == 3 && parts[0] == "TILE")
                            canvas->locateProbe(QPoint(parts[1].toInt(), parts[2].toInt()));
                        if (line.startsWith("STEP "))
                            probeNotice(t("SCERPA   ·   Local cell   ·   Step ",
                                          "SCERPA   ·   单元仿真   ·   准静态步 ") +
                                        line.mid(5));
                    }
                });
        connect(probe, &QProcess::errorOccurred, this,
                [this](QProcess::ProcessError e)
                {
                    if (e == QProcess::FailedToStart)
                        endProbe(probe->errorString());
                });
        connect(probe, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), this,
                [this](int code, QProcess::ExitStatus end)
                {
                    const auto err = QString::fromUtf8(probe->readAllStandardError()).trimmed();
                    if (code || end != QProcess::NormalExit)
                        return endProbe(err.isEmpty() ? t("SCERPA stopped.", "SCERPA 进程已停止。") : err);
                    endProbe();
                });
    }

    void buildUi()
    {
        auto *layout = new QVBoxLayout(this);
        layout->setSpacing(9);
        layout->setContentsMargins(13, 10, 13, 8);
        auto *top = new QHBoxLayout;
        top->setSpacing(9);
        auto *title = label(t("MolFCN  /  FPGA layout", "MolFCN  /  FPGA 版图"), "title");
        top->addWidget(title);
        top->addSpacing(12);
        circuit->setObjectName("fabricCircuit");
        circuit->setMinimumWidth(137);
        for (const auto &name : QStringList{"c17", "mux21", "HA", "fa", "xor", "xnor2", "1bitAdderMaj",
                                            "par_gen", "paper_2ddwave_carry_demo"}) {
            const auto example = workspace() + "/artifacts/circuits/small/" + name + ".v";
            if (QFileInfo(example).isFile())
                circuit->addItem(name, example);
        }
        circuit->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
        circuit->setMinimumContentsLength(9);
        circuit->view()->setMinimumWidth(255);
        top->addWidget(circuit);
        top->addWidget(add);
        add->setObjectName("fabricImport");
        connect(add, &QPushButton::clicked, this,
                [this]
                {
                    if (proc->state() != QProcess::NotRunning)
                        return;
                    auto fn = QFileDialog::getOpenFileName(this, t("Combinational circuit", "组合逻辑电路"),
                                                           {}, "Verilog (*.v *.sv)");
                    if (fn.isEmpty())
                        return;
                    int row = circuit->findData(fn);
                    if (row < 0)
                    {
                        row = circuit->count();
                        circuit->addItem(QFileInfo(fn).fileName(), fn);
                    }
                    circuit->setCurrentIndex(row);
                });
        connect(run, &QPushButton::clicked, this, [this] { compile(); });
        run->setObjectName("fabricRun");
        top->addWidget(run);
        setupProbe(top);
        top->addStretch();
        top->addWidget(status);
        top->addSpacing(6);
        auto *menu = new QMenu(exports);
        for (auto type : QStringList{"molfcn", "qll", "png", "json"})
        {
            const auto title = [type] {
                const auto detail = type == "molfcn" ? t("iFCN project (HOLD_)", "iFCN 配置工程（HOLD_）")
                                  : type == "qll"    ? t("Unconfigured geometry", "固定版图")
                                  : type == "png"    ? t("Current view", "当前视图")
                                                     : t("Routing report", "布线报告");
                return detail + "   ." + type;
            };
            auto *action = menu->addAction(title());
            action->setObjectName("fabricExport_" + type);
            UiScale::onLanguageChanged(action, [action, title] { action->setText(title()); });
            connect(action, &QAction::triggered, this, [this, type] { save(type); });
        }
        exports->setText(t("Export  ▾", "导出  ▾"));
        exports->setMenu(menu);
        exports->setPopupMode(QToolButton::InstantPopup);
        exports->setEnabled(false);
        top->addWidget(exports);
        layout->addLayout(top);
        message->hide();
        message->setWordWrap(true);
        message->setTextInteractionFlags(Qt::TextSelectableByMouse);
        layout->addWidget(message);
        auto *deck = new QFrame;
        deck->setObjectName("deck");
        auto *line = new QHBoxLayout(deck);
        line->setContentsMargins(13, 9, 13, 9);
        line->addWidget(summary);
        line->addStretch();
        line->addWidget(info);
        layout->addWidget(deck);
        auto *body = new QSplitter;
        body->setHandleWidth(9);
        body->setChildrenCollapsible(false);
        auto *side = new QFrame;
        side->setObjectName("side");
        auto *l = new QVBoxLayout(side);
        l->setContentsMargins(8, 2, 8, 9);
        l->setSpacing(7);
        nets->setObjectName("fabricNets");
        sites->setObjectName("fabricSites");
        for (auto list : {nets, sites})
        {
            list->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
            list->setTextElideMode(Qt::ElideRight);
            list->setSpacing(1);
        }
        rtl->setReadOnly(true);
        rtl->setObjectName("fabricRTL");
        tabs->addTab(nets, t("Nets", "网络"));
        tabs->addTab(sites, t("LUTs", "布局"));
        tabs->addTab(rtl, "RTL");
        l->addWidget(tabs, 1);
        auto *hint = label(t("Double-click a net or a LUT to locate it.", "双击网络或 LUT 定位"), "muted");
        hint->setWordWrap(true);
        l->addWidget(hint);
        selected->setWordWrap(true);
        selected->setTextInteractionFlags(Qt::TextSelectableByMouse);
        l->addWidget(selected);
        body->addWidget(side);
        auto *panel = new QFrame;
        panel->setObjectName("tools");
        auto *r = new QVBoxLayout(panel);
        r->setContentsMargins(1, 1, 1, 6);
        r->setSpacing(5);
        auto *actions = new QHBoxLayout;
        actions->setContentsMargins(8, 5, 8, 0);
        auto *showBlock = new QCheckBox(t("Fabric", "固定阵列"));
        showBlock->setChecked(true);
        auto *showNet = new QCheckBox(t("Routes", "信号走线"));
        showNet->setChecked(true);
        auto *physical = new QCheckBox(t("Tile paths", "实际 tile 路径"));
        physical->setObjectName("fabricPaths");
        auto *mols = new QPushButton(t("Molecules", "分子位点"));
        mols->setObjectName("fabricMolecules");
        mols->setAutoDefault(false);
        mols->setStyleSheet("padding:3px 9px;");
        mols->setToolTip(
            t("Zoom to a tile on the selected net", "放大到所选网络上的分子位点，颜色表示四相时钟"));
        connect(mols, &QPushButton::clicked, canvas,
                [this, showNet]
                {
                    showNet->setChecked(true);
                    canvas->molecules();
                });
        physical->setToolTip(t("Display actual gate branches. Overview lines connect switch ports.",
                               "展开开关内部的真实门级分支。总览以端口连线表示逻辑连接。"));
        mode->setObjectName("fabricToggleView");
        mode->setCheckable(true);
        mode->setStyleSheet("QPushButton{background:#214860;border:1px solid #427896;"
                            "color:#9ee8ff;font-weight:600;padding:4px 11px;}"
                            "QPushButton:checked{background:#324669;color:#e0daff;}");
        mode->setEnabled(false);
        actions->addWidget(mode);
        auto display = [this, showBlock, showNet, physical, mols](bool logic)
        {
            views->setCurrentIndex(logic ? 1 : 0);
            setProperty("logicView", logic);
            mode->setText(logic ? t("⇄  Molecular layout", "⇄  分子版图")
                                : t("⇄  Logic diagram", "⇄  逻辑示意图"));
            mode->setToolTip(logic ? t("Show the placement and routed fabric", "切换到实际布线与分子位点")
                                   : t("Show synthesized two-input LUTs", "切换到综合后逻辑示意图"));
            showBlock->setVisible(!logic);
            showNet->setVisible(!logic);
            physical->setVisible(!logic);
            mols->setVisible(!logic);
            usage->setText(logic ? t("Click a gate to follow its output", "点击逻辑门追踪输出信号")
                                 : t("Zoom  /  pan  /  double-click for molecules",
                                     "滚轮缩放   ·   拖动平移   ·   双击查看分子"));
            cursor->setText(logic ? t("LUT2 logic   ·   Yosys + ABC", "LUT2 逻辑示意图   ·   Yosys + ABC")
                                  : t("MolFCN   ·   SIM(7) layout", "MolFCN   ·   SIM(7) 分子版图"));
        };
        views->addWidget(canvas);
        views->addWidget(schematic);
        schematic->setObjectName("fabricSchematic");
        connect(mode, &QPushButton::toggled, this, display);
        display(false);
        actions->addWidget(showBlock);
        actions->addWidget(showNet);
        actions->addWidget(physical);
        actions->addWidget(mols);
        actions->addStretch();
        connect(showBlock, &QCheckBox::toggled, canvas, &Canvas::showResources);
        connect(showNet, &QCheckBox::toggled, canvas, &Canvas::showNets);
        connect(physical, &QCheckBox::toggled, canvas, &Canvas::showPaths);
        auto button = [&](QString text, auto fn)
        {
            auto *b = new QPushButton(text);
            b->setAutoDefault(false);
            b->setStyleSheet("padding:3px 9px;");
            actions->addWidget(b);
            connect(b, &QPushButton::clicked, this, fn);
        };
        button(t("All nets", "全部网络"), [this] { nets->setCurrentRow(0); });
        button("−", [this] { mode->isChecked() ? schematic->zoom(.72) : canvas->zoom(.72); });
        button("+", [this] { mode->isChecked() ? schematic->zoom(1.4) : canvas->zoom(1.4); });
        button(t("Fit", "全览"),
               [this]
               {
                   canvas->fit();
                   schematic->fit();
                   nets->setCurrentRow(0);
               });
        r->addLayout(actions);
        r->addWidget(views, 1);
        auto *footer = new QHBoxLayout;
        footer->setContentsMargins(9, 0, 9, 0);
        cursor->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        footer->addWidget(cursor, 1);
        footer->addWidget(usage);
        r->addLayout(footer);
        body->addWidget(panel);
        body->setStretchFactor(1, 1);
        body->setSizes({235, 1100});
        layout->addWidget(body, 1);
        connect(nets, &QListWidget::currentRowChanged, this,
                [this](int row)
                {
                    canvas->select(row - 1);
                    schematic->select(row - 1);
                    if (row <= 0)
                    {
                        selected->setText(t("All routed nets", "全部已布线网络"));
                        return;
                    }
                    auto n = data["routes"].toObject()["nets"].toArray().at(row - 1).toObject();
                    QString sinks = strings(n["sinks"].toArray()).join(", ");
                    selected->setText(n["name"].toString() + "   ·   " + n["source"].toString() + "\n→ " +
                                      sinks);
                });
        connect(nets, &QListWidget::itemDoubleClicked, this,
                [this]
                {
                    if (!mode->isChecked())
                        canvas->focus(nets->currentRow() - 1);
                });
        connect(sites, &QListWidget::currentRowChanged, this,
                [this](int row)
                {
                    if (row < 0)
                        return;
                    auto *item = sites->item(row);
                    nets->setCurrentRow(item->data(Qt::UserRole + 1).toInt());
                    mode->setChecked(false);
                    canvas->focusLut(item->data(Qt::UserRole).toInt());
                    selected->setText(item->toolTip());
                });
        connect(sites, &QListWidget::itemDoubleClicked, this,
                [this](QListWidgetItem *it)
                {
                    mode->setChecked(false);
                    canvas->focusLut(it->data(Qt::UserRole).toInt());
                });
        canvas->picked = schematic->picked = [this](int id)
        {
            tabs->setCurrentIndex(0);
            nets->setCurrentRow(id + 1);
        };
        canvas->describe = schematic->describe = [this](QString s) { cursor->setText(s); };
        connect(circuit, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
                [this]
                {
                    bool current = path == circuit->currentData().toString() &&
                                   property("routeStatus").toString() == "ready";
                    run->setEnabled(circuit->currentIndex() >= 0 && proc->state() == QProcess::NotRunning);
                    simulate->setEnabled(current && hasTool("scerpa_probe"));
                    if (current)
                        showVerified();
                    if (!current && proc->state() == QProcess::NotRunning)
                    {
                        setStatus(t("Press Run to update", "点击综合并布线更新"), "#ffcb82");
                        circuit->setToolTip(circuit->currentData().toString());
                    }
                });
        connect(add, &QPushButton::clicked, this, [this] { canvas->setFocus(); });
    }
    void showResult()
    {
        QFile result(file("view.json"));
        if (!result.open(QIODevice::ReadOnly))
            return fail(result.errorString());
        const auto json = QJsonDocument::fromJson(result.readAll()).object();
        auto route = json["routes"].toObject(), layout = json["layout"].toObject(),
             verification = json["verification"].toObject();
        if (json["schema"] != "ifcn-fabric-view/1" || layout["tiles"].toArray().isEmpty() ||
            verification["wrong_bits"].toInt(-1) != 0)
            return fail(t("The route report is incomplete.", "布线报告不完整。"));
        data = json;
        canvas->load(data);
        schematic->load(data);
        mode->setEnabled(true);
        const auto netlist = route["nets"].toArray(), bindings = route["placements"].toArray();
        QHash<QString, int> ids;
        nets->clear();
        sites->clear();
        nets->addItem(QString());
        int id = 0;
        for (auto item : netlist)
        {
            auto n = item.toObject();
            const QString name = n["name"].toString();
            ids.insert(name, id);
            auto *entry = new QListWidgetItem(
                marker(netColor(id)), QString("%1   %2").arg(name, -7).arg(n["source"].toString()), nets);
            entry->setToolTip(name + "    " + n["source"].toString() + "  →  " +
                              strings(n["sinks"].toArray()).join(", "));
            ++id;
        }
        for (auto item : bindings)
        {
            auto binding = item.toObject();
            const QString name = binding["name"].toString();
            int bank = binding["bank"].toInt(), site = binding["site"].toInt(), i = ids.value(name, -1);
            bool relay = binding["kind"] == "relay";
            auto *entry = new QListWidgetItem(
                marker(netColor(i)),
                QString("R%1  LUT%2   %3").arg(bank + 1).arg(site).arg(name) + (relay ? "  ↦" : ""), sites);
            entry->setData(Qt::UserRole, bank * (layout["lanes"].toInt() / 4) + site);
            entry->setData(Qt::UserRole + 1, i + 1);
            entry->setToolTip(QString("R%1 · LUT%2   %3   0x%4\n")
                                  .arg(bank + 1)
                                  .arg(site)
                                  .arg(name)
                                  .arg(QString::number(binding["truth"].toInt(), 16).toUpper()) +
                              strings(binding["inputs"].toArray()).join(", ") + "  →  " + name);
        }
        rtl->setPlainText(data["source"].toString());
        nets->setCurrentRow(0);
        tabs->setCurrentIndex(0);
        updateSummary();
        showVerified();
        cursor->setText(mode->isChecked()
                            ? t("LUT2 logic    ·    Yosys + ABC", "LUT2 逻辑示意图   ·   Yosys + ABC")
                            : t("MolFCN    ·    SIM(7) layout", "MolFCN   ·   SIM(7) 分子版图"));
        exports->setEnabled(true);
        simulate->setEnabled(hasTool("scerpa_probe"));
        setProperty("routeName", data["name"].toString());
        setProperty("routeStatus", "ready");
    }
    void showVerified()
    {
        const int count = data["verification"].toObject()["frames"].toInt();
        setStatus(QString("✓  %1 %2").arg(count).arg(t("frames verified", "组输入通过")), "#63e4bd");
    }
    void updateSummary()
    {
        const auto route = data["routes"].toObject();
        const auto layout = data["layout"].toObject();
        const auto verification = data["verification"].toObject();
        nets->item(0)->setText(t("All nets", "全部网络") + QString("   ·   %1").arg(nets->count() - 1));
        int relays = 0;
        for (const auto &binding : route["placements"].toArray())
            relays += binding.toObject()["kind"] == "relay";
        int logical = data["luts"].toArray().size(), sw = route["switches"].toArray().size();
        summary->setText(QString("%1    ·    %2    ·    %3 LUT2    +    %4 %5    ·    %6 / 128 %7")
                             .arg(data["name"].toString().left(19))
                             .arg(t("16 lanes × 3 rows", "16 通道 × 3 行"))
                             .arg(logical)
                             .arg(relays)
                             .arg(t("relays", "中继"))
                             .arg(sw)
                             .arg(t("switches", "开关")));
        info->setText(t("%1 tiles    ·    %2 %3", "%1 个单元    ·    %2 %3")
                          .arg(QLocale(QLocale::English).toString(layout["tiles"].toArray().size()))
                          .arg(verification["read_cycle"].toInt())
                          .arg(t("cycles", "周期")));
    }
    void compile()
    {
        if (proc->state() != QProcess::NotRunning)
            return;
        simulate->setEnabled(false);
        setProperty("probeStatus", "idle");
        run->setEnabled(false);
        circuit->setEnabled(false);
        add->setEnabled(false);
        exports->setEnabled(false);
        message->hide();
        setProperty("routeStatus", "running");
        path = circuit->currentData().toString();
        if (!dir.isValid())
            return fail(t("Cannot create a temporary folder.", "无法创建临时工作目录。"));
        const auto problem = fabricRouteUnavailableReason();
        if (!problem.isEmpty())
            return fail(problem);
        for (const auto &ext : {"json", "qll", "molfcn"})
            QFile::remove(file("view." + QString(ext)));
        progress("synthesis");
        proc->setWorkingDirectory(workspace());
        proc->start(interpreter(), {"-B", "-u", "-m", "fpga_fabric.interactive_view", "--rtl", path, "--out",
                             file("view.json"), "--bundle"});
        timeout.start(120000);
    }
    void save(const QString &type)
    {
        const auto dest = MolecularPage::savePath(this, t("Export design", "导出设计"),
                                                  QDir::homePath() + "/" + data["name"].toString() + "-MolFCN." + type,
                                                  type.toUpper() + " (*." + type + ")", type);
        if (dest.isEmpty())
            return;
        QSaveFile out(dest);
        bool ok = out.open(QIODevice::WriteOnly);
        if (ok && type == "png")
        {
            ok = grab().save(&out, "PNG");
        }
        else if (ok)
        {
            QFile src(file("view." + type));
            ok = src.open(QIODevice::ReadOnly);
            while (ok && !src.atEnd())
            {
                const auto bytes = src.read(1 << 20);
                ok = !bytes.isEmpty() && out.write(bytes) == bytes.size();
            }
        }
        if (ok && out.commit())
        {
            message->setStyleSheet("color:#65deb9");
            message->setText(t("Saved  ", "保存成功  ") + dest);
        }
        else
        {
            out.cancelWriting();
            message->setStyleSheet("color:#ffa787");
            message->setText(out.errorString());
        }
        message->show();
    }

  public:
    explicit Viewer(QWidget *parent) : QDialog(parent, Qt::Window)
    {
        setObjectName("fabricRouteDialog");
        PreferencesDialog::installShortcut(this);
        setAttribute(Qt::WA_DeleteOnClose);
        setWindowTitle(t("iFCN  ·  MolFCN FPGA implementation", "iFCN  ·  MolFCN 阵列布局布线"));
        setWindowFlags(windowFlags() | Qt::WindowMaximizeButtonHint | Qt::WindowMinimizeButtonHint);
        setStyleSheet(QString::fromUtf8(sheet));
        buildUi();
        UiScale::onLanguageChanged(this, [this] {
            if (!data.isEmpty()) {
                updateSummary();
                if (property("routeStatus") == "ready" && circuit->currentData().toString() == path)
                    showVerified();
            }
            canvas->update();
            schematic->update();
        });
        auto area = QGuiApplication::primaryScreen()->availableGeometry();
        resize(qMin(1640, int(area.width() * .92)), qMin(896, int(area.height() * .89)));
        move(area.center() - rect().center());
        connect(proc, &QProcess::readyReadStandardOutput, this,
                [this]
                {
                    while (proc->canReadLine())
                    {
                        auto line = QString::fromUtf8(proc->readLine()).trimmed();
                        if (line.startsWith("IFCN:"))
                            progress(line.mid(5));
                    }
                });
        connect(proc, &QProcess::errorOccurred, this,
                [this](QProcess::ProcessError e)
                {
                    if (e == QProcess::FailedToStart)
                        fail(proc->errorString());
                });
        connect(proc, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), this,
                [this](int code, QProcess::ExitStatus end)
                {
                    timeout.stop();
                    run->setEnabled(true);
                    circuit->setEnabled(true);
                    add->setEnabled(true);
                    if (code || end != QProcess::NormalExit)
                    {
                        auto s = QString::fromUtf8(proc->readAllStandardError()).trimmed();
                        return fail(s.isEmpty()
                                        ? t("The compiler stopped or exceeded 120 s.", "编译进程中止或超时。")
                                        : s);
                    }
                    showResult();
                });
        timeout.setSingleShot(true);
        connect(&timeout, &QTimer::timeout, this, [this] { proc->kill(); });
        if (circuit->count()) {
            QTimer::singleShot(0, this, [this] { compile(); });
        } else {
            run->setEnabled(false);
            setStatus(t("Import a Verilog file to begin.", "请先导入 Verilog 文件。"), "#87c9ff");
        }
    }
    ~Viewer() override
    {
        probe->disconnect(this);
        if (probe->state() != QProcess::NotRunning)
        {
            probe->terminate();
            if (!probe->waitForFinished(3500))
                probe->kill();
        }
        proc->disconnect(this);
        if (proc->state() != QProcess::NotRunning)
        {
            proc->kill();
            proc->waitForFinished(1500);
        }
    }
};
} // namespace
} // namespace fabric
QString fabricRouteLabel()
{
    return fabric::t("Generate FPGA Layout", "生成 FPGA 版图");
}
QString fabricRouteTip()
{
    return fabric::t(
        "Map a circuit to the fixed 16-lane, 3-row fabric. Use the arrow for the 32-lane editor.",
        "将电路映射到 16 通道 × 3 行固定阵列。可切换或导入电路。点右侧箭头可编辑 32 路阵列。");
}
QString fabricRouteUnavailableReason()
{
    if (!fabric::hasTool("interactive_view"))
        return fabric::t("Set IFCN_MOLFCN_ROOT to a MolFCN folder containing fpga_fabric/interactive_view.py.",
                         "请将 IFCN_MOLFCN_ROOT 设为含 fpga_fabric/interactive_view.py 的 MolFCN 目录。");
    if (fabric::interpreter().isEmpty())
        return fabric::t("Set IFCN_FABRIC_PYTHON to a Python 3 interpreter with the MolFCN dependencies.",
                         "请将 IFCN_FABRIC_PYTHON 设为已安装 MolFCN 依赖的 Python 3 解释器。");
    return {};
}
void showFabricRoutes(QWidget *editor)
{
    auto *dialog = editor->findChild<QDialog *>("fabricRouteDialog", Qt::FindDirectChildrenOnly);
    if (!dialog)
        dialog = new fabric::Viewer(editor);
    dialog->show();
    dialog->raise();
    dialog->activateWindow();
}
