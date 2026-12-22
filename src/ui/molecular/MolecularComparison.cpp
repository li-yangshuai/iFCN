#include "MolecularComparison.h"
#include "ComparisonJob.h"
#include "ComparisonPlot.h"
#include "MolecularCanvas.h"
#include "MolecularEditor.h"
#include "ui/UiScale.h"
#include "ui/widgets/DesktopTray.h"
#include "ui/widgets/PreferencesDialog.h"

#include <QCheckBox>
#include <QComboBox>
#include <QCryptographicHash>
#include <QDesktopServices>
#include <QDialog>
#include <QDir>
#include <QFileDialog>
#include <QHeaderView>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLabel>
#include <QPushButton>
#include <QSaveFile>
#include <QScrollBar>
#include <QSet>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QSplitter>
#include <QStatusBar>
#include <QTableWidget>
#include <QTextStream>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>
#include <algorithm>
#include <cmath>

namespace
{
constexpr auto t = UiScale::bilingual;
QStringList strings(const QJsonArray &a)
{
    QStringList out;
    for (const auto &v : a) out.append(v.toString());
    return out;
}

QLabel *label(const QString &txt = {})
{
    auto *w = new QLabel(txt);
    w->setTextFormat(Qt::PlainText);
    return w;
}

QTableWidget *table(const QStringList &heads)
{
    auto *w = new QTableWidget(0, heads.size());
    w->setHorizontalHeaderLabels(heads);
    w->verticalHeader()->hide();
    w->verticalHeader()->setDefaultSectionSize(29);
    w->horizontalHeader()->setMinimumSectionSize(42);
    w->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
    w->setAlternatingRowColors(true);
    w->setShowGrid(false);
    w->setEditTriggers(QAbstractItemView::NoEditTriggers);
    w->setSelectionBehavior(QAbstractItemView::SelectRows);
    w->setSelectionMode(QAbstractItemView::SingleSelection);
    return w;
}

QTableWidgetItem *cell(QTableWidget *table, int row, int col, const QString &value)
{
    auto *item = new QTableWidgetItem(value);
    item->setTextAlignment(Qt::AlignCenter);
    item->setToolTip(value);
    table->setItem(row, col, item);
    return item;
}

QString methodName(const QString &id)
{
    if (id == "adaptive") return "PULSE";
    if (id == "fast") return t("Unguarded", "无预警");
    if (id == "full") return t("Full FFT", "全场 FFT");
    if (id == "scerpa") return "SCERPA 4";
    if (id == "ifcn") return "iFCN DB17";
    return id;
}

QString measured(double mV)
{
    if (mV == 0) return "0";
    if (mV < .000001) return "<0.001 µV";
    if (mV < .1) return QString::number(mV * 1000, 'g', 4) + " µV";
    if (mV >= 100) return QString::number(mV / 1000, 'g', 5) + " V";
    return QString::number(mV, 'g', 4) + " mV";
}

QString recordedDevice(const QJsonObject &record, const char *field = "device")
{
    const auto device = record[field].toString();
    return device=="cpu" || device=="gpu" ? device.toUpper() : QString();
}

QString adaptiveTimings(const QJsonObject &entry)
{
    const auto model = recordedDevice(entry, "model_device"), solver = recordedDevice(entry);
    const double setup = entry["model_seconds"].toDouble(-1), solve = entry["seconds"].toDouble(-1);
    if (model.isEmpty() || solver.isEmpty() || setup < 0 || solve < 0) return {};
    auto line = t("PULSE    ·    Model %1  %2 s    ·    Solve %3  %4 s",
                  "PULSE    ·    建模 %1  %2 s    ·    求解 %3  %4 s")
        .arg(model).arg(setup, 0, 'g', 4).arg(solver).arg(solve, 0, 'g', 4);
    if (solver=="GPU") {
        const auto algorithm = entry["gpu_solver"].toString();
        if (algorithm=="cuda_graph_fma") line += "  ·  CUDA Graph + FP64 FMA";
        else if (algorithm=="cuda_fma") line += "  ·  CUDA + FP64 FMA";
    }
    return line;
}

QString fallbackNotice()
{
    return t("GPU unavailable. Switched to CPU for PULSE.", "GPU 不可用，已自动切换到 CPU 仿真");
}

QString decode(const QJsonArray &row)
{
    QString bits;
    for (int j = 0; j < row.size(); j += 2) {
        const double a = row.at(j).toDouble(), b = row.at(j + 1).toDouble();
        bits += a > 0 && b > 0 ? '1' : a < 0 && b < 0 ? '0' : 'X';
    }
    return bits;
}

bool validRuntime(const QJsonObject &data)
{
    QSet<QString> cases{"c17","fa","adder2","adder4","adder8"};
    const auto key = data["case"].toString();
    if (!cases.contains(key) || data["methods"].toArray().size()!=1 ||
        data["methods"].toArray().first().toObject()["id"].toString()!="adaptive") return false;
    const auto holds = data["holds"].toArray(), words = data["expected"].toArray();
    if (data["truth_source"].toString("logic")!="logic" || words.size()!=holds.size()) return false;
    for (const auto &word : words) {
        const auto bits = word.toString();
        if (bits.size()!=data["outputs"].toArray().size()) return false;
        for (const auto bit : bits)
            if (bit!='1' && bit!='0') return false;
    }
    const auto rows = data["runtime"].toArray();
    for (const auto &item : rows) {
        const auto row = item.toObject();
        const auto id = row["case"].toString();
        if (!cases.remove(id) || !QStringList{"timeout","memory","error","completed"}
                                  .contains(row["stock_status"].toString())) return false;
        for (const auto field : {"molecules","steps","frames","median_s","peak_mib","stock_wall_s",
                                 "stock_steps","stock_peak_mib","limit_s","limit_gib","matrix_gib"})
            if (!row[field].isDouble() || row[field].toDouble()<0) return false;
        const auto status = row["stock_status"].toString();
        const int count = row["stock_steps"].toInt(-1), total = row["steps"].toInt();
        if (count<0 || total<=0 || count>total || (status=="completed" && count!=total) ||
            (status=="timeout" && row["stock_wall_s"].toDouble()<row["limit_s"].toDouble()))
            return false;
        if (id==key && (row["steps"]!=data["steps"] || row["molecules"]!=data["molecules"] ||
                        row["frames"].toInt()!=holds.size())) return false;
    }
    return cases.isEmpty() || (rows.size()==1 && !cases.contains(key));
}

// Validate stored traces before binding a comparison to its embedded layout.
// A saved result never supplies a script name, executable or file to open.
bool validReport(const QJsonObject &data)
{
    const auto xml = data["layout_xml"].toString().toUtf8();
    if (xml.isEmpty() || QCryptographicHash::hash(xml, QCryptographicHash::Sha256).toHex() !=
                         data["qll_sha256"].toString().toLatin1()) return false;
    const int n = data["steps"].toInt(), columns = 2 * data["outputs"].toArray().size();
    const auto methods = data["methods"].toArray();
    const bool direct = data["reference"].toString() == "scerpa";
    if (data.contains("operands")) {
        const auto key = data["case"].toString();
        const auto holds = data["holds"].toArray(), words = data["expected"].toArray();
        if (direct || words.size()!=holds.size() ||
            !QStringList{"fa","adder2","adder4","adder8"}.contains(key)) return false;
        const auto operands = data["operands"].toArray();
        const int width = data["outputs"].toArray().size()-1;
        if (width!=(key=="fa" ? 1 : key.mid(5).toInt()) || operands.size()!=holds.size()) return false;
        // The stored order is cout, s0, ..., sN. Validate it before displaying MSB first.
        const auto pins = data["outputs"].toArray();
        if (pins.first().toString()!="cout") return false;
        for (int j=0; j<width; ++j)
            if (pins.at(j+1).toString()!=QString("s%1").arg(j)) return false;
        for (int i=0; i<operands.size(); ++i) {
            const auto op = operands.at(i).toArray();
            if (op.size()!=3) return false;
            int sum = 0;
            for (int j=0; j<3; ++j) {
                const int v = op.at(j).toInt(-1);
                if (v<0 || v>=(j==2 ? 2 : 1<<width)) return false;
                sum += v;
            }
            auto bits = words.at(i).toString();
            if (bits.size()!=width+1) return false;
            for (const auto bit : bits)
                if (bit!='1' && bit!='0') return false;
            std::reverse(bits.begin()+1,bits.end());
            if (bits.toInt(nullptr,2)!=sum) return false;
        }
    }
    if (data["reference"].toString()=="runtime" && !validRuntime(data)) return false;
    if (direct && (methods.size()!=2 || methods.at(1).toObject()["id"].toString()!="adaptive" ||
                   !methods.at(0).toObject()["archived"].isBool() ||
                   methods.at(0).toObject()["source_sha256"].toString().isEmpty() ||
                   !methods.at(1).toObject()["max_hold_mV"].isDouble())) return false;
    if (n < 2 || columns <= 0 || methods.isEmpty() || methods.size() > 5 ||
        data["model"].toString() != "DB17" || data["steps_per_cycle"].toInt() != 28 ||
        (methods.size() > 1 && methods.first().toObject()["id"].toString() !=
            (direct ? "scerpa" : "full"))) return false;
    int last = 0;
    for (const auto &step : data["holds"].toArray()) {
        if (step.toInt() <= last || step.toInt() > n) return false;
        last = step.toInt();
    }
    QSet<QString> ids;
    const QStringList supported{"full","fast","adaptive","scerpa","ifcn"};
    for (const auto &m : methods) {
        const auto obj = m.toObject();
        const auto id = obj["id"].toString();
        if (!supported.contains(id) || ids.contains(id)) return false;
        ids.insert(id);
        const auto rows = obj["probes"].toArray();
        if (rows.size() != n) return false;
        for (const auto &r : rows) {
            const auto row = r.toArray();
            if (row.size() != columns) return false;
            for (const auto &v : row)
                if (!v.isDouble() || !std::isfinite(v.toDouble())) return false;
        }
    }
    return ids.contains("adaptive") && last > 0;
}

class Comparison final : public QDialog
{
    MolecularEditor *editor;
    db17::Job *job;
    MolecularCanvas *canvas;
    ComparisonPlot *plot;
    QComboBox *mode, *source, *device, *port, *lane;
    QCheckBox *archived, *rerun;
    QPushButton *run, *stop, *load, *csv, *timesCsv, *png, *location, *peak;
    QPushButton *fullTrace, *validOutputs;
    QSpinBox *cursor;
    QLabel *summary, *state, *timing, *pinOrder, *circuit, *flags, *sampleState;
    QTableWidget *samples, *metrics, *runtimes;
    QLabel *runtimeNote, *stageTimes;
    QJsonObject data;
    QString path, largeRoot;
    QWidget *controls;
    bool replay = false, switchedToCpu = false;

public:
    explicit Comparison(MolecularEditor *owner)
        : QDialog(owner), editor(owner), job(new db17::Job(this))
    {
        setWindowFlags(windowFlags() | Qt::WindowMinMaxButtonsHint);
        setObjectName("db17Comparison");
        setAttribute(Qt::WA_DeleteOnClose);
        setWindowModality(Qt::WindowModal);
        PreferencesDialog::installShortcut(this);
        auto *outer = new QVBoxLayout(this);
        outer->setContentsMargins(14, 12, 14, 10);
        outer->setSpacing(9);
        auto *top = new QHBoxLayout;
        outer->addLayout(top);
        auto *title = label("iFCN   /   DB17");
        title->setStyleSheet("font-size:17px; font-weight:600; padding-right:12px");
        top->addWidget(title);
        mode = new QComboBox;
        mode->setObjectName("comparisonMode");
        mode->setAccessibleName(t("Simulation mode", "仿真模式"));
        mode->addItem(t("PULSE only", "仅运行 PULSE"), "pulse");
        mode->addItem(t("PULSE vs. SCERPA 4", "PULSE 与 SCERPA 4 对比"), "scerpa");
        mode->addItem(t("Internal FFT diagnostics", "FFT 内部算法诊断"), "internal");
        mode->addItem(t("Large-circuit runtimes", "大电路耗时对比"), "runtime");
        top->addWidget(mode);
        source = new QComboBox;
        source->setObjectName("comparisonCase");
        source->setSizeAdjustPolicy(QComboBox::AdjustToContents);
        top->addWidget(source);
        auto *deviceLabel = label(t("PULSE device", "PULSE 计算设备"));
        device = new QComboBox;
        device->setObjectName("comparisonDevice");
        device->setAccessibleName(t("PULSE device", "PULSE 计算设备"));
#if defined(Q_OS_LINUX) || defined(Q_OS_WIN)
        device->addItem(t("Auto", "自动"), "auto");
        device->addItem("CPU", "cpu");
        device->addItem("GPU", "gpu");
        device->setToolTip(t("Auto prefers GPU for 3,000 or more molecules. If CUDA is unavailable, "
                             "Auto and GPU switch to CPU and show a notice. Applies only to PULSE.",
                             "分子数达到 3,000 时，自动模式优先使用 GPU。CUDA 不可用时，自动和 GPU 模式"
                             "会切换到 CPU 并提示。此设置仅适用于 PULSE。"));
#else
        device->addItem("CPU", "cpu");
        device->hide();
        deviceLabel->setText("PULSE · CPU");
#endif
        deviceLabel->setBuddy(device);
        top->addWidget(deviceLabel);
        top->addWidget(device);
        rerun = new QCheckBox(t("Rerun SCERPA 4", "现场重算 SCERPA 4"));
        rerun->setObjectName("rerunScerpa");
        rerun->setToolTip(t("Run the original Octave code. This can take hours. Leave unchecked to use validated SCERPA output.",
                            "运行原版 Octave 代码，可能耗时数小时。不勾选则读取校验过的 SCERPA 原始记录。"));
        top->addWidget(rerun);
        archived = new QCheckBox(t("Use saved full FFT", "使用已存的全场 FFT"));
        archived->setObjectName("useSavedFull");
        archived->setToolTip(t("Reuse the audited reference only. Rerun unguarded and PULSE solvers.",
                                "仅复用已核验的全场参考解。无预警和 PULSE 求解器仍会重新运行。"));
        top->addWidget(archived);
        auto button = [](const QString &txt, const QString &id) {
            auto *b = new QPushButton(txt);
            b->setObjectName(id);
            b->setAutoDefault(false);
            return b;
        };
        run = button(t("Run simulation", "运行仿真"), "runComparison");
        stop = button(t("Cancel", "取消"), "stopComparison");
        run->setStyleSheet("QPushButton{color:white;background:#196b75;border:1px solid #196b75;"
                           "border-radius:3px;padding:6px 14px;} QPushButton:hover{background:#145964;}");
        top->addWidget(run);
        top->addWidget(stop);
        top->addStretch();
        load = button(t("Open result…", "打开结果…"), "openResult");
        csv = button(t("Export CSV…", "导出 CSV…"), "saveComparisonCsv");
        timesCsv = button(t("Timings CSV…","导出耗时表…"), "saveRuntimeCsv");
        png = button(t("Screenshot…", "保存截图…"), "saveComparisonImage");
        top->addWidget(load);
        auto *split = new QSplitter(Qt::Horizontal);
        split->setChildrenCollapsible(false);
        split->setHandleWidth(6);
        outer->addWidget(split,1);
        auto *left = new QWidget;
        auto *layout = new QVBoxLayout(left);
        layout->setContentsMargins(0,0,5,0);
        split->addWidget(left);
        auto *line = new QHBoxLayout;
        circuit = label();
        circuit->setStyleSheet("font-size:15px; font-weight:600");
        line->addWidget(circuit);
        line->addStretch();
        const char *colors[] = {"#187c76","#3261b6","#8958bc","#c47324"};
        for (int i=0; i<4; ++i) {
            auto *key = label("φ" + QString::number(i));
            key->setStyleSheet(QString("background:%1; color:white; padding:2px 7px;").arg(colors[i]));
            line->addWidget(key);
        }
        auto *fit = button(t("Fit", "全览"), "fitLayout");
        line->addWidget(fit);
        layout->addLayout(line);
        canvas = new MolecularCanvas;
        canvas->setMinimumWidth(295);
        layout->addWidget(canvas, 1);
        timing = label(t("Valid output samples", "有效输出采样"));
        timing->setStyleSheet("font-weight:600");
        layout->addWidget(timing);
        pinOrder = label();
        pinOrder->setWordWrap(true);
        layout->addWidget(pinOrder);
        samples = table({t("Frame", "帧"),t("Step", "步号"),t("Expected", "期望值"),
                         methodName("adaptive"),t("Row 1 (V)", "第 1 排 (V)"),t("Row 2 (V)", "第 2 排 (V)")});
        samples->setObjectName("comparisonHolds");
        samples->setHorizontalScrollMode(QAbstractItemView::ScrollPerPixel);
        connect(samples->horizontalScrollBar(), &QScrollBar::rangeChanged, this, [this]{ sizeSampleTable(); });
        samples->setMinimumHeight(96);
        layout->addWidget(samples);
        auto *right = new QWidget;
        layout = new QVBoxLayout(right);
        layout->setContentsMargins(6,0,0,0);
        split->addWidget(right);
        split->setSizes({565,910});
        summary = label();
        summary->setStyleSheet("font-weight:600;font-size:15px");
        summary->setWordWrap(true);
        layout->addWidget(summary);
        stageTimes = label();
        stageTimes->setObjectName("comparisonStageTimes");
        stageTimes->setWordWrap(true);
        stageTimes->setTextInteractionFlags(Qt::TextSelectableByMouse);
        stageTimes->setToolTip(t("Model time includes building the physical parameters from the layout.",
                                  "建模耗时包括由版图构建物理参数的时间。"));
        layout->addWidget(stageTimes);
        controls = new QWidget;
        auto *select = new QHBoxLayout(controls);
        select->setContentsMargins(0,0,0,0);
        port = new QComboBox;
        port->setObjectName("comparisonOutput");
        lane = new QComboBox;
        lane->setObjectName("comparisonRow");
        lane->addItems({t("Row 1", "第 1 排"),t("Row 2", "第 2 排")});
        select->addWidget(label(t("Output", "输出")));
        select->addWidget(port);
        select->addWidget(lane);
        select->addStretch();
        fullTrace = button(t("Full Trace", "完整波形"), "fullTrace");
        validOutputs = button(t("Valid Outputs", "有效输出"), "validOutputs");
        fullTrace->setToolTip(t("Show every step, including pipeline fill.", "显示所有仿真步，包括流水线填充阶段。"));
        validOutputs->setToolTip(t("Show the recorded cycles containing valid holds. Step numbers stay unchanged.",
                                   "仅显示含有效采样点的输出周期，保留原始步号。"));
        auto *views = new QHBoxLayout;
        views->setSpacing(0);
        for (auto *view : {fullTrace, validOutputs}) {
            view->setCheckable(true);
            view->setAutoExclusive(true);
            view->setStyleSheet("QPushButton:checked { background: #156e78; color: white; border: 1px solid #156e78; }");
            views->addWidget(view);
        }
        fullTrace->setChecked(true);
        select->addLayout(views);
        select->addStretch();
        sampleState = label();
        sampleState->setStyleSheet("font-weight:600; padding-right:8px");
        select->addWidget(sampleState);
        cursor = new QSpinBox;
        cursor->setObjectName("comparisonStep");
        cursor->setMinimum(1);
        // Intermediate digits of a valid step can fall in the startup interval.
        cursor->setKeyboardTracking(false);
        cursor->setMinimumWidth(85);
        select->addWidget(label(t("Step", "步号")));
        select->addWidget(cursor);
        peak = button(t("Peak difference", "最大偏差"), "peakProbe");
        select->addWidget(peak);
        layout->addWidget(controls);
        plot = new ComparisonPlot;
        layout->addWidget(plot,1);
        metrics = table({t("Solver", "求解器"), t("Source", "来源"),t("At step (V)", "光标值 (V)"),
                         t("Probe peak Δ", "探针峰差"),t("All sites Δ", "分子峰差"),
                         t("Signs", "符号相符"),t("FFT calls", "全场调用"),t("Solve (s)", "求解 (s)")});
        metrics->setObjectName("comparisonMetrics");
        metrics->horizontalHeaderItem(6)->setToolTip(
            t("Algorithm calls excluding verification FFTs.", "算法全场调用次数，不含额外的验证计算。"));
        metrics->horizontalHeaderItem(7)->setToolTip(
            t("Wall time for this solve including verification.", "本次求解耗时包含额外的验证计算。"));
        metrics->setSelectionMode(QAbstractItemView::NoSelection);
        layout->addWidget(metrics);
        runtimeNote = label(t("PULSE CPU archive    ·    Median of three setup + solve runs on logical CPU 30. Peaks are resident memory.",
                              "PULSE CPU 历史记录    ·    表中耗时为逻辑核 30 上三次建模与求解的中位数。峰值为驻留内存。"));
        runtimeNote->setWordWrap(true);
        runtimeNote->setStyleSheet("font-weight:600");
        layout->addWidget(runtimeNote);
        runtimes = table({t("Circuit","电路"), t("Molecules","分子数"), t("Steps","总步数"),
                          t("Frames","帧数"), t("PULSE CPU median (s)","PULSE CPU 中位数 (s)"), t("Peak (MiB)","峰值 (MiB)"),
                          t("SCERPA 4 outcome","SCERPA 4 运行状态"), t("Steps run","已算步数"),
                          t("Peak (MiB)","峰值 (MiB)")});
        runtimes->setObjectName("comparisonRuntime");
        runtimes->horizontalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);
        runtimes->horizontalHeader()->setSectionResizeMode(6,QHeaderView::Stretch);
        runtimes->horizontalHeaderItem(5)->setToolTip(t("Archived CPU peak resident memory", "CPU 历史记录的峰值驻留内存"));
        runtimes->horizontalHeaderItem(8)->setToolTip(t("SCERPA 4 peak memory", "SCERPA 4 峰值内存"));
        runtimes->setCursor(Qt::PointingHandCursor);
        layout->addWidget(runtimes);
        flags = label();
        flags->setWordWrap(true);
        layout->addWidget(flags);
        auto *bottom = new QHBoxLayout;
        state = label();
        state->setObjectName("comparisonStatus");
        state->setWordWrap(true);
        state->setTextInteractionFlags(Qt::TextSelectableByMouse);
        bottom->addWidget(state,1);
        location = button(t("Results folder", "结果目录"), "comparisonDirectory");
        for (auto *b : {timesCsv, csv, png, location}) bottom->addWidget(b);
        outer->addLayout(bottom);
        connect(fit, &QPushButton::clicked, canvas, &MolecularCanvas::fit);
        connect(mode, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this]{
            const auto previous = name();
            populateCases();
            const int same = source->findData(previous);
            if (same >= 0) {
                const QSignalBlocker guard(source);
                source->setCurrentIndex(same);
            }
            reset();
        });
        connect(rerun, &QCheckBox::toggled, this,[this](bool live){
            if (!direct()) return;
            run->setText(live ? t("Run both (slow)", "重算双方（耗时长）") : t("Run simulation", "运行仿真"));
            if (data.isEmpty()) showReferenceInfo();
        });
        connect(source, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this]{reset();});
        connect(runtimes,&QTableWidget::cellClicked,this,[this](int r,int) {
            const int index = source->findData(runtimes->item(r,0)->data(Qt::UserRole));
            if (index>=0) source->setCurrentIndex(index);
        });
        connect(run, &QPushButton::clicked, this, [this]{start();});
        connect(stop, &QPushButton::clicked, job, &db17::Job::cancel);
        connect(load, &QPushButton::clicked, this, [this]{
            auto file = QFileDialog::getOpenFileName(this,t("Open comparison","打开对比结果"),path,
                                                       "iFCN comparison (comparison.json *.json)");
            if (!file.isEmpty()) open(file);
        });
        connect(location, &QPushButton::clicked, this,
                [this]{QDesktopServices::openUrl(QUrl::fromLocalFile(path));});
        connect(csv, &QPushButton::clicked, this, [this]{save(false);});
        connect(timesCsv, &QPushButton::clicked, this, [this]{save(false,true);});
        connect(png, &QPushButton::clicked, this, [this]{save(true);});
        connect(cursor, QOverload<int>::of(&QSpinBox::valueChanged), this, [this]{updateStep();});
        connect(port, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this]{updateProbe();});
        connect(lane, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this]{updateProbe();});
        connect(peak, &QPushButton::clicked, this, [this]{jumpToPeak();});
        connect(validOutputs, &QPushButton::toggled, this, [this](bool enabled) {
            plot->setOutputsOnly(enabled);
            if (enabled && !plot->inOutputWindow(cursor->value())) {
                const auto holds = data["holds"].toArray();
                cursor->setValue(cursor->value() < holds.first().toInt() ? holds.first().toInt() : holds.last().toInt());
            }
        });
        connect(samples, &QTableWidget::cellClicked, this, [this](int r,int) {
            cursor->setValue(data["holds"].toArray().at(r).toInt());
        });
        plot->onStep = [this](int step){cursor->setValue(step);};
        job->progress = [this](const QString &msg) {
            const QString fallback = QStringLiteral("IFCN_GPU_FALLBACK ");
            if (msg.startsWith(fallback)) {
                switchedToCpu = true;
                state->setToolTip(msg.mid(fallback.size()));
                state->setText(fallbackNotice());
                editor->statusBar()->showMessage(fallbackNotice(), 10000);
            } else if (switchedToCpu) {
                const auto detail = msg == "PULSE · CPU" ? t("Running…", "正在计算…") : msg;
                state->setText(fallbackNotice() + "  ·  " + detail);
            } else {
                state->setText(msg);
            }
        };
        job->failed = [this](const QString &why) {
            busy(false);
            if (data.isEmpty()) summary->setText(why.section('\n', 0, 0));
            state->setText(data.isEmpty() ? why : why + t("  ·  The previous result is still displayed.",
                                                          "  ·  当前仍显示上一次的结果。"));
            setProperty("jobState", "failed");
            DesktopTray::endTask(this, false);
        };
        job->finished = [this](const QString &dir,const QJsonObject &result){display(dir, result, false);};
        resize(UiScale::windowSize(this, {1520,865}));
        populateCases();
        reset();
        UiScale::onLanguageChanged(this, [this] {
            const QSignalBlocker guard(source);
            for (int bits : {2, 4, 8}) {
                const int row = source->findData("adder" + QString::number(bits));
                if (row >= 0) source->setItemText(row, t("%1-bit adder", "%1 位加法器").arg(bits));
            }
            // Reuse the in-memory report. Never reset the running job, solver
            // choices, current probe, cursor or canvas view to change language.
            if (!data.isEmpty()) {
                renderReport(false);
                updateProbeCaption();
                updateSampleState();
            }
            plot->update();
        });
    }

    void open(const QString &file, const QString &expectedCase = {})
    {
        QFile input(file);
        if (!input.open(QIODevice::ReadOnly) || input.size() > 128 * 1024 * 1024)
            return job->failed(t("Cannot open comparison file  ", "无法打开仿真对比文件  ") + file);
        const auto result = QJsonDocument::fromJson(input.readAll()).object();
        if (!expectedCase.isEmpty() && (result["case"].toString()!=expectedCase ||
                                        result["reference"].toString()!="runtime"))
            return job->failed(t("Wrong runtime record for ", "耗时记录与所选电路不匹配  ") + expectedCase);
        display(QFileInfo(file).absolutePath(), result, true);
    }

private:
    bool pulseOnly() const {return mode->currentData().toString() == "pulse";}
    bool direct() const {return mode->currentData().toString() == "scerpa";}
    bool runtimeMode() const {return mode->currentData().toString()=="runtime";}
    static bool hasCache() { return !qEnvironmentVariableIsEmpty("IFCN_PULSE_CACHE"); }
    void populateCases()
    {
        const QSignalBlocker guard(source);
        source->clear();
        if (runtimeMode()) {
            source->addItem("ISCAS-85 C17", "c17");
            source->addItem(t("Full adder (FA)","全加器 (FA)"), "fa");
            for (int bits : {2,4,8})
                source->addItem(t("%1-bit adder","%1 位加法器").arg(bits),"adder"+QString::number(bits));
            setWindowTitle(t("iFCN  ·  Large-circuit runtimes  ·  PULSE and SCERPA 4",
                             "iFCN  ·  大电路运行时间对比  ·  PULSE 与 SCERPA 4"));
            run->setText(t("Rerun circuit (slow)", "重算本电路（慢）"));
            run->setToolTip(t("Rerun both solvers. Original SCERPA 4 is limited to 720 s and 8 GiB, plus the time required for PULSE.",
                              "重新运行两种算法。原版 SCERPA 4 最多运行 720 秒，内存上限 8 GiB，另加 PULSE 运行时间。"));
#ifndef Q_OS_LINUX
            run->setEnabled(false);
            run->setToolTip(t("Live SCERPA runs require Linux and GNU Octave. Saved reports are available here.",
                              "实时运行 SCERPA 需要 Linux 和 GNU Octave。此处可查看已存的报告。"));
#endif
            rerun->hide();
            rerun->setChecked(false);
            return;
        }
        if (!direct()) {
            source->addItem(t("Current design", "当前设计"), "current");
            source->insertSeparator(1);
        }
        source->addItem(t("Wire", "导线"), "wire");
        source->addItem(t("Inverter", "反相器"), "inv");
        source->addItem("AND2", "and2");
        source->addItem("NAND2", "nand2");
        if (direct()) {
            const auto preset = QFileInfo(editor->documentName()).baseName().toLower();
            source->setCurrentIndex(source->findData(preset)>=0 ? source->findData(preset) : source->findData("nand2"));
        } else {
            source->addItem(t("Full adder", "全加器"), "fa");
            source->addItem("ISCAS-85 C17", "c17");
            for (int bits : {2,4,8})
                source->addItem(t("%1-bit adder", "%1 位加法器").arg(bits), "adder" + QString::number(bits));
        }
        setWindowTitle(pulseOnly() ? t("iFCN  ·  PULSE simulation", "iFCN  ·  PULSE 仿真") :
                       direct() ? t("iFCN  ·  PULSE vs. SCERPA 4", "iFCN  ·  PULSE 与 SCERPA 4 对比") :
                                  t("iFCN  ·  Internal FFT diagnostics", "iFCN  ·  FFT 内部算法诊断"));
        run->setEnabled(true);
#ifdef Q_OS_LINUX
        rerun->setVisible(direct());
#else
        rerun->hide();
#endif
        rerun->setChecked(false);
        run->setToolTip({});
        run->setText(t("Run simulation", "运行仿真"));
    }

    void showReferenceInfo()
    {
        summary->setText(t("SCERPA 4 and PULSE on the same SIM(7) preset",
                           "相同 SIM(7) 预设电路上的原版 SCERPA 4 与 PULSE"));
        flags->setText(rerun->isChecked() ?
            t("Recompute both methods. Original SCERPA 4 runs in GNU Octave and can take several hours.",
              "双方均重新计算。原版 SCERPA 4 使用 GNU Octave，可能耗时数小时。") :
            t("Recompute PULSE and compare with the verified original SCERPA 4 output.",
              "重新计算 PULSE ，直接对照经校验的原版 SCERPA 4 原始电压记录。"));
    }

    QString name() const {return source->currentData().toString();}
    int column() const {return 2*port->currentIndex()+lane->currentIndex();}
    bool largePreset() const {return name().startsWith("adder") || name()=="c17" || name()=="fa";}

    bool canUseCache() const
    {
        return hasCache() && mode->currentData().toString() == "internal" && largePreset();
    }

    void showInternalInfo()
    {
        summary->setText(pulseOnly()
            ? t("PULSE simulation", "PULSE 仿真")
            : t("Full FFT, unguarded FFT and PULSE","全场 FFT、无预警 FFT 与 PULSE"));
        if (name()=="current")
            flags->setText(t("Uses the editor’s input vectors and output delays. DB17 requires four load sites per row and equal output delays.",
                             "读取当前设计的输入向量和输出延迟。该模型要求各输出延迟一致，每排 4 个负载位点。"));
        else if (pulseOnly())
            flags->setText(t("Runs only PULSE and checks both probe rows against the expected logic.",
                             "仅运行 PULSE，并对照逻辑真值核验两排探针。"));
        else if (largePreset())
            flags->setText(t("Full FFT can take hours on large layouts. A saved reference skips only the full FFT run.",
                             "大版图逐轮计算全场可能需要数小时。使用已存参考解只跳过全场基准的重算。"));
        else
            flags->setText(t("Compares three new solves with stored SCERPA 4 and iFCN traces over their common interval.",
                             "重新运行三种算法，在共同时间段内与已存 SCERPA 4 及 iFCN 波形对比。"));
    }

    void sizeSampleTable()
    {
        if (data.isEmpty()) return;
        const int rows = qMin(8,samples->rowCount());
        auto *scroll = samples->horizontalScrollBar();
        const int needed = samples->horizontalHeader()->sizeHint().height() +
                           (scroll->maximum() > 0 ? scroll->sizeHint().height() : 0) +
                           samples->verticalHeader()->defaultSectionSize()*rows + 6;
        samples->setFixedHeight(qMax(96, qMin(height()/3,needed)));
    }

    void resizeEvent(QResizeEvent *event) override
    {
        QDialog::resizeEvent(event);
        sizeSampleTable();
    }

    void busy(bool on)
    {
        const bool ready = !on && !data.isEmpty();
        stop->setVisible(on);
        run->setVisible(!on);
        peak->setVisible(ready && data["methods"].toArray().size()>1);
        timesCsv->setVisible(runtimeMode());
        timesCsv->setEnabled(ready);
        csv->setText(runtimeMode() ? t("Voltages CSV…","导出波形…") : t("Export CSV…","导出 CSV…"));
        mode->setEnabled(!on);
        rerun->setEnabled(!on);
        source->setEnabled(!on);
        device->setEnabled(!on);
        archived->setEnabled(!on);
        load->setEnabled(!on);
        for (auto *w : {location,png,csv}) w->setEnabled(ready);
        controls->setEnabled(ready);
        samples->setVisible(ready);
        if (!ready) stageTimes->hide();
        metrics->setVisible(ready && !runtimeMode());
        runtimeNote->setVisible(ready && runtimeMode());
        runtimes->setVisible(ready && runtimeMode());
        timing->setVisible(ready);
        pinOrder->setVisible(ready);
    }
    void reset(bool loadStored = true)
    {
        switchedToCpu = false;
        state->setToolTip({});
        if (editor->statusBar()->currentMessage()==fallbackNotice()) editor->statusBar()->clearMessage();
        data = {};
        setProperty("resultPath",QString());
        sampleState->clear();
        path.clear();
        fullTrace->setChecked(true);
        fullTrace->hide();
        validOutputs->hide();
        plot->setData({}, 0);
        plot->setToolTip({});
        port->clear();
        cursor->setRange(1,1);
        setProperty("jobState","idle");
        busy(false);
        const bool current = name() == "current";
        archived->setChecked(hasCache() && largePreset() && name()!="fa");
        archived->setVisible(canUseCache());
        circuit->setText(t("DB17 layout", "DB17 版图"));
        canvas->setDesign({});
        if (runtimeMode()) {
            summary->setText(t("Large-circuit runtimes","大电路耗时对比"));
            if (!loadStored) {
                flags->setText(run->toolTip());
                return;
            }
            flags->setText(t("Open a saved large-circuit comparison.json or set IFCN_FFT_RESULTS.",
                             "请打开大电路实测记录 comparison.json，或设置 IFCN_FFT_RESULTS。"));
            if (largeRoot.isEmpty()) {
                const auto root = qEnvironmentVariable("IFCN_FFT_RESULTS");
                largeRoot = root.isEmpty() ? db17::Job::backendRoot().filePath("runs/large") : root+"/large";
            }
            return open(QDir(largeRoot).filePath(name()+"/comparison.json"),name());
        }
        if (direct()) showReferenceInfo();
        else showInternalInfo();
        state->setText(t("PULSE  ·  SCERPA DB17 charge model  ·  28 steps per cycle",
                         "PULSE  ·  SCERPA DB17 电荷模型  ·  每周期 28 步"));
        if (current)
            canvas->setDesign(editor->layoutData());
        else {
            QFile file(db17::Job::geometryPath(name()));
            if (!file.open(QIODevice::ReadOnly)) return job->failed(file.errorString());
            try { canvas->setDesign(mol::readQll(file.readAll())); }
            catch (const std::exception &e) { return job->failed(QString::fromUtf8(e.what())); }
        }
        canvas->fit();
    }
    void start()
    {
        if (name() == "current") {
            // A replay may be from another document. Show the active layout
            // before validation, even when it cannot start a solve.
            if (!data.isEmpty() && replay) reset(false);
            const auto &design = editor->layoutData();
            if (design.sites.isEmpty())
                return job->failed(t("Choose a circuit preset or open a DB17 design.",
                                     "请选择一个预设电路，或打开 DB17 版图。"));
            for (const auto &site : design.sites) {
                if (site.role == mol::Role::Output && site.angle != 0 && site.angle != 180)
                    return job->failed(t("PULSE needs left or right outputs. Use F5 for top or bottom output %1.",
                                         "PULSE 仅支持左右输出。端口 %1 位于上方或下方，请用 F5 运行 DB17 仿真。")
                                           .arg(site.name));
            }
            const auto &sim = editor->settings();
            if (sim.load != 4)
                return job->failed(t("Set the output load to 4 sites per row in F5 before running PULSE.",
                                     "请按 F5 将输出负载设为每排 4 个位点，然后再运行 PULSE。"));
            if (sim.latency.isEmpty())
                return job->failed(t("Connect the output pins and set their delays in F5 before running PULSE.",
                                     "请连接输出端口并按 F5 设置输出延迟，然后再运行 PULSE。"));
            for (int delay : sim.latency)
                if (delay != sim.latency.first())
                    return job->failed(t("PULSE requires equal output delays. Use F5 for different delays.",
                                         "PULSE 要求各输出延迟相同。延迟不同的电路请用 F5 运行 DB17 仿真。"));
        }
        using ModelUse = MolecularEditor::ModelUse;
        const auto use = runtimeMode() || (direct() && rerun->isChecked()) ? ModelUse::LiveScerpa : ModelUse::ChargeTables;
        if (!MolecularEditor::configureModels(this, use))
            return;
        const bool adaptiveOnly = pulseOnly();
        const bool cache = canUseCache() && archived->isChecked();
        reset(false);
        if (!adaptiveOnly) archived->setChecked(cache);
        busy(true);
        setProperty("jobState","running");
        DesktopTray::beginTask(this);
        state->setText(t("Preparing the solver…", "正在准备求解器…"));
        using db17::Reference;
        const auto reference = runtimeMode() ? Reference::CircuitRun : !direct() ? Reference::FullFFT :
            rerun->isChecked() ? Reference::ScerpaRun : Reference::ScerpaRecord;
        job->start(name(),editor->layoutData(),editor->settings(),cache,adaptiveOnly,reference,
                   device->currentData().toString());
    }

    void display(const QString &dir,const QJsonObject &d,bool fromFile)
    {
        const auto key = d["case"].toString();
        const bool pair = d["reference"].toString()=="scerpa";
        const bool small = QStringList{"wire","inv","and2","nand2"}.contains(key);
        if (!validReport(d) || (!small && (pair || !QStringList{"current","fa","c17","adder2","adder4","adder8"}.contains(key))))
            return job->failed(t("Invalid comparison data or layout hash.", "仿真数据或版图校验值无效。"));
        try {
            canvas->setDesign(mol::readQll(d["layout_xml"].toString().toUtf8()));
        } catch (const std::exception &e) {
            return job->failed(QString::fromUtf8(e.what()));
        }
        const QSignalBlocker blockMode(mode), blockCase(source), blockPort(port), blockLane(lane), blockStep(cursor);
        const bool runtime = d["reference"].toString()=="runtime";
        const auto methods = d["methods"].toArray();
        mode->setCurrentIndex(mode->findData(runtime ? "runtime" : pair ? "scerpa" :
                                             methods.size() == 1 ? "pulse" : "internal"));
        if (fromFile) populateCases();
        if (runtime && fromFile && d["runtime"].toArray().size()==5 && QDir(dir).dirName()==key)
            largeRoot = QFileInfo(dir).absolutePath();
        source->setCurrentIndex(source->findData(key));
        replay = fromFile;
        path = dir;
        data = d;
        const auto holds = d["holds"].toArray();
        const auto outputs = strings(d["outputs"].toArray());
        port->clear();
        port->addItems(outputs);
        lane->setCurrentIndex(0);
        cursor->setRange(1,d["steps"].toInt());
        if (!runtime && !pair)
            archived->setChecked(hasCache() && methods.first().toObject()["archived"].toBool());
        archived->setVisible(canUseCache());
        busy(false);
        renderReport(!replay);
        int initial = runtime ? 0 : holds.size()-1;
        if (!pair && d.contains("operands")) {
            // Highlight the first carry-out so the selected frame shows propagation.
            const auto truthWords = d["expected"].toArray();
            for (int i=0;i<truthWords.size();++i)
                if (truthWords.at(i).toString().startsWith('1')) { initial=i; break; }
        }
        cursor->setValue(holds.at(initial).toInt());
        if ((pair || d["steps"].toInt()>256) && methods.size()>1) jumpToPeak();
        updateProbe();
        fullTrace->setVisible(plot->hasOutputWindow());
        validOutputs->setVisible(plot->hasOutputWindow());
        // Comparisons start on the peak error, which can precede the first output.
        if (methods.size()==1 && plot->hasOutputWindow()) validOutputs->setChecked(true);
        else fullTrace->setChecked(true);
        canvas->fit();
        setProperty("resultPath",dir);
        setProperty("jobState","complete");
        DesktopTray::endTask(this, true);
    }

    void renderReport(bool announceFallback)
    {
        const auto &d = data;
        const auto key = d["case"].toString();
        const bool pair = direct(), runtime = runtimeMode();
        const auto methods = d["methods"].toArray(), holds = d["holds"].toArray();
        const auto truth = d["truth_source"].toString("logic");
        circuit->setText(t("DB17 layout", "DB17 版图"));
        summary->setText(t("%1 molecules    ·    %2 steps    ·    %3 output frames",
                           "%1 个分子    ·    %2 步    ·    %3 个有效输出帧")
                         .arg(d["molecules"].toInt()).arg(d["steps"].toInt()).arg(holds.size()));
        timing->setText(t("Hold samples    ·    %1-cycle delay    ·    step %2 of %3",
                          "有效采样    ·    延迟 %1 周期    ·    周期内第 %2 / %3 步")
                        .arg(d["latency"].toInt()).arg(d["hold_step"].toInt()).arg(d["steps_per_cycle"].toInt()));
        samples->horizontalHeaderItem(2)->setText(truth=="full" ? t("Full FFT", "全场 FFT") :
                                                   t("Expected", "期望值"));
        samples->setRowCount(holds.size());
        // Narrow splitters should scroll instead of hiding the sign or
        // significant digits of the two probe voltages.
        samples->horizontalHeader()->setMinimumSectionSize(samples->fontMetrics().horizontalAdvance("-0.12345") + 16);
        sizeSampleTable();
        samples->horizontalHeaderItem(3)->setText(pair ? "SCERPA 4" : methodName("adaptive"));
        samples->horizontalHeaderItem(4)->setText(pair ? methodName("adaptive") : t("Row 1 (V)","第 1 排 (V)"));
        samples->horizontalHeaderItem(5)->setText(pair ? "|ΔP| (µV)" : t("Row 2 (V)","第 2 排 (V)"));
        metrics->horizontalHeaderItem(5)->setText(pair ? t("Logic signs","真值相符") : t("Signs","符号相符"));
        metrics->horizontalHeaderItem(6)->setText(pair ? t("Probe RMSE","探针均方根差") : t("FFT calls","全场调用"));
        metrics->horizontalHeaderItem(7)->setText(pair ? t("Hold peak Δ","采样峰差") : t("Solve (s)","求解 (s)"));
        metrics->horizontalHeaderItem(6)->setToolTip(pair ?
            t("Root-mean-square difference over both probe rows and all steps.", "两排探针全部步数的电压均方根差。") :
            t("Algorithm calls excluding verification FFTs.", "算法全场调用次数，不含额外的验证计算。"));
        metrics->horizontalHeaderItem(7)->setToolTip(pair ?
            t("Peak absolute probe difference at valid holds.", "所有有效采样步、两排探针中的最大绝对差。") :
            t("Wall time for this solve including verification.", "本次求解耗时包含额外的验证计算。"));
        // Peak deviations require a second trajectory.
        metrics->setColumnHidden(3, methods.size()==1);
        metrics->setColumnHidden(4, methods.size()==1);
        metrics->setRowCount(methods.size());
        metrics->setFixedHeight(metrics->horizontalHeader()->sizeHint().height() +
                                metrics->verticalHeader()->defaultSectionSize()*methods.size()+6);
        for (int i=0; i<methods.size(); ++i) {
            const auto m = methods.at(i).toObject();
            const auto id = m["id"].toString();
            if (id=="adaptive") {
                stageTimes->setText(adaptiveTimings(m));
                stageTimes->setVisible(!stageTimes->text().isEmpty());
            }
            auto *title = cell(metrics,i,0,methodName(id));
            title->setForeground(ComparisonPlot::color(id));
            auto origin = m["archived"].toBool() ? t("Archive","存档") :
                          replay ? t("Recorded","实跑记录") : t("Computed","本次计算");
            if (id=="ifcn") origin = "RST";
            cell(metrics,i,1,origin)->setToolTip(m["source"].toString(origin));
            for (int j=0;j<2;++j) {
                const auto val = m[j==0 ? "max_probe_mV":"max_mV"];
                cell(metrics,i,3+j,val.isDouble() && !(pair && i==0) ? measured(val.toDouble()) : "—");
            }
            const int n = m["samples"].toInt(), correct = m["matches"].toInt();
            auto *score = cell(metrics,i,5,n ? QString("%1/%2").arg(correct).arg(n) : "—");
            if (correct!=n) score->setForeground(QColor("#c23c31"));
            if (pair) {
                cell(metrics,i,6,i ? measured(m["rms_probe_mV"].toDouble()) : "—");
                cell(metrics,i,7,i ? measured(m["max_hold_mV"].toDouble()) : "—");
            } else {
                cell(metrics,i,6,m["calls"].isDouble() ? QString::number(m["calls"].toDouble(),'f',0) : "—");
                cell(metrics,i,7,m["seconds"].isDouble() ? QString::number(m["seconds"].toDouble(),'g',4) : "—");
            }
        }
        if (runtime) {
            showRuntimes();
        } else if (pair) {
            const auto a = methods.at(1).toObject();
            flags->setText(t("Reference: SCERPA 4. Both rows agree in sign at %1 of %2 valid samples. Probe peak and RMSE include all steps.",
                             "以原版 SCERPA 4 为基准。两排探针的 %2 个有效采样中有 %1 个极性一致。探针峰差和均方根差覆盖全时段。")
                           .arg(a["pair_matches"].toInt()).arg(a["pair_samples"].toInt()));
        } else {
            QString note;
            if (methods.size()>1)
                note = t("Peaks use all steps vs. full FFT. ", "峰差按全部步数相对全场 FFT 计算。");
            if (truth=="full") note += t("Hold signs are compared with full FFT, with no independent logic oracle.",
                                          "有效采样极性与全场 FFT 对照，未提供独立逻辑参考。");
            else if (truth=="none") note += t("No logic reference is available.", "未提供逻辑参考。");
            else note += t("Both probe rows are checked against the expected bits at each hold.",
                            "仅在有效采样时刻核对两排探针的极性与逻辑期望值。");
            flags->setText(note + t(" Only timing includes extra checks.",
                                    " 全场调用次数不含验证，耗时包含验证。"));
        }
        auto msg = (d["archive_only"].toBool() ? t("Archive replay", "存档回放") :
                    replay ? t("Saved result", "已存结果") : t("Completed", "仿真完成")) +
                   "  ·  " + d["completed_utc"].toString() + "  ·  SCERPA DB17";
        state->setToolTip({});
        // A loaded report describes a past solve. It must never select a device for the next run.
        for (const auto &item : methods) {
            const auto entry = item.toObject();
            if (entry["id"].toString()!="adaptive") continue;
            const auto actual = recordedDevice(entry);
            if (actual.isEmpty()) continue;
            const auto reason = entry["device_reason"].toString().simplified();
            if (actual=="CPU" && !reason.isEmpty()) {
                msg += "  ·  " + fallbackNotice();
                state->setToolTip(reason);
                if (announceFallback) editor->statusBar()->showMessage(fallbackNotice(), 10000);
            } else {
                msg += t("  ·  PULSE on %1", "  ·  PULSE 使用 %1").arg(actual);
                const auto gpu = entry["gpu_name"].toString();
                if (actual=="GPU" && !gpu.isEmpty()) msg += "  ·  " + gpu;
            }
        }
        if (pair || runtime) msg += "  ·  SCERPA 4  /  Politecnico di Torino  ·  " +
                         (runtime ? d["scerpa_revision"] : methods.first().toObject()["revision"]).toString().left(12);
        if (replay && key == "current")
            msg += t("  ·  Run uses the current editor design.", "  ·  重新运行将使用编辑器中的当前设计。");
        state->setText(msg);
    }

    void showRuntimes()
    {
        const auto method = data["methods"].toArray().first().toObject();
        const auto probes = method["probes"].toArray();
        const auto holds = data["holds"].toArray(), expected = data["expected"].toArray();
        int matches = 0, total = 0;
        for (int i=0; i<holds.size(); ++i) {
            const auto values = probes.at(holds.at(i).toInt()-1).toArray();
            const auto word = expected.at(i).toString();
            for (int j=0; j<values.size(); ++j) {
                const double voltage = values.at(j).toDouble();
                matches += word.at(j/2)=='1' ? voltage>0 : voltage<0;
                ++total;
            }
        }
        circuit->setText(source->currentText());
        summary->setText(summary->text() + t("    ·    Logic sign matches (both rows)   %1/%2",
                                              "    ·    两排探针与逻辑期望极性相符   %1/%2")
                                          .arg(matches).arg(total));
        const auto rows = data["runtime"].toArray();
        runtimes->setRowCount(rows.size());
        runtimes->setFixedHeight(runtimes->horizontalHeader()->sizeHint().height() +
                                 runtimes->verticalHeader()->defaultSectionSize()*rows.size()+6);
        for (int r=0; r<rows.size(); ++r) {
            const auto row = rows.at(r).toObject();
            const auto id = row["case"].toString(), status = row["stock_status"].toString();
            const auto title = id.startsWith("adder") ? t("%1-bit adder","%1 位加法器").arg(id.mid(5)) : id.toUpper();
            cell(runtimes,r,0,title)->setData(Qt::UserRole,id);
            cell(runtimes,r,1,QString::number(row["molecules"].toInt()));
            cell(runtimes,r,2,QString::number(row["steps"].toInt()));
            cell(runtimes,r,3,QString::number(row["frames"].toInt()));
            auto *time = cell(runtimes,r,4,QString::number(row["median_s"].toDouble(),'g',5));
            time->setForeground(ComparisonPlot::color("adaptive"));
            const auto fresh = row["fresh_s"].isDouble() ? row["fresh_s"] : data["fresh_s"];
            const auto record = id==name() ? method : row;
            const auto actual = recordedDevice(record), model = recordedDevice(record, "model_device");
            const bool showDevice = !actual.isEmpty() && (model.isEmpty() || model==actual);
            const auto when = replay ? t("Recorded solve", "记录中的重算") : t("This run", "本次重算");
            const auto rerunTime = fresh.isDouble() ?
                (when + (showDevice ? " · " + actual : QString())
                 + t(" (setup + solve)   %1 s", "（建模与求解）  %1 s").arg(fresh.toDouble(),0,'g',5)) : QString();
            if (!rerunTime.isEmpty()) time->setToolTip(rerunTime);
            cell(runtimes,r,5,QString::number(row["peak_mib"].toDouble(),'f',1));
            const auto wall = QString::number(row["stock_wall_s"].toDouble(),'f',1);
            const int limit = row["limit_s"].toInt();
            const QString phase = row["stock_last_stage"].toString();
            const auto stage = phase=="layout_generation" ? t("Layout generation","生成版图") :
                phase=="clock_and_layout_files" ? t("Clock and layout files","时钟与版图文件") :
                phase=="layout_import" ? t("Importing layout","导入版图") :
                phase=="distance_matrix" ? t("Matrix","距离矩阵") :
                phase=="solver" ? t("Solver","自洽求解") : QString();
            const QString outcome =
                status=="timeout" ? t("Timeout ≥ %1 s","超时 ≥ %1 s").arg(limit) :
                status=="memory" ? t("Memory limit at %1 s","内存不足（%1 s 退出）").arg(wall) :
                status=="error" ? t("Error (exit %1 s)","错误（%1 s 退出）").arg(wall) :
                                  t("Completed in %1 s","%1 s 完成").arg(wall);
            const auto detail = stage.isEmpty() ? outcome : stage+" · "+outcome;
            auto *stock = cell(runtimes,r,6,detail);
            stock->setToolTip(detail + t("    ·    Wall time to exit   %1 s","    ·    退出时的墙钟时间   %1 s").arg(wall));
            if (status!="completed") stock->setForeground(QColor("#a64a16"));
            cell(runtimes,r,7,QString::number(row["stock_steps"].toInt()));
            cell(runtimes,r,8,QString::number(row["stock_peak_mib"].toDouble(),'f',1));
            if (id!=name()) continue;
            runtimes->selectRow(r);
            const auto note = t("SCERPA 4 limit   %1 s / %2 GiB address space    ·    %3 distance array alone   %4 GiB (calculated)",
                                "SCERPA 4 限时 %1 秒，地址空间上限 %2 GiB    ·    %3 单个距离数组理论大小 %4 GiB")
                             .arg(limit).arg(row["limit_gib"].toDouble()).arg(title).arg(row["matrix_gib"].toDouble(),0,'g',4);
            const auto unfinished = status=="completed" ? QString() :
                t("    ·    No complete SCERPA trace. Exit time is not a solve time.",
                  "    ·    原版未生成完整波形，退出耗时不代表完成时间。");
            flags->setText(note+"\n"+rerunTime+unfinished);
        }
    }

    bool useInputWord() const
    {
        // Cascaded adders have skewed pin launches. A single pin word does
        // not identify the operands for an output frame in those designs.
        return !name().startsWith("adder") && data["inputs"].toArray().size() <= 6;
    }

    void updateProbeCaption()
    {
        const bool useWord = useInputWord();
        const bool arithmetic = !data["operands"].toArray().isEmpty();
        samples->horizontalHeaderItem(0)->setText(arithmetic ? "A+B+Cin" : useWord ? t("Input","输入") : t("Frame","帧"));
        const auto prefix = useWord ? t("Input   %1    ·    ", "输入   %1    ·    ")
                                      .arg(strings(data["inputs"].toArray()).join(" ")) : QString();
        if (arithmetic) {
            auto bits = strings(data["outputs"].toArray());
            std::reverse(bits.begin()+1,bits.end());
            pinOrder->setText(t("Bit order   %1    ·    Probe   %2","输出位序   %1    ·    探针   %2")
                              .arg(bits.join(" "),port->currentText()));
        } else if (direct()) {
            pinOrder->setText(prefix + t("Output   %1    ·    |ΔP| for row %2",
                                          "输出   %1    ·    第 %2 排采样电压绝对差")
                                      .arg(port->currentText()).arg(lane->currentIndex()+1));
        } else {
            pinOrder->setText(prefix + t("Output   %1    ·    Voltages   %2 (PULSE)",
                                         "输出   %1    ·    PULSE 探针电压   %2")
                                       .arg(strings(data["outputs"].toArray()).join(" "),port->currentText()));
        }
    }

    void updateProbe()
    {
        if (data.isEmpty() || port->currentIndex()<0) return;
        canvas->setProbe(port->currentText(),lane->currentIndex());
        QString readouts;
        updateProbeCaption();
        const bool useWord = useInputWord();
        const auto operands = data["operands"].toArray();
        const bool arithmetic = !operands.isEmpty();
        const auto words = data["words"].toArray();
        const auto expected = data["expected"].toArray(), holds = data["holds"].toArray();
        QJsonArray probes;
        for (const auto &item : data["methods"].toArray())
            if (item.toObject()["id"].toString()=="adaptive") probes=item.toObject()["probes"].toArray();
        for (int r=0;r<holds.size();++r) {
            const int step = holds.at(r).toInt();
            const auto row = probes.at(step-1).toArray();
            auto input = useWord ? words.at(r).toString() : QString::number(r+1);
            if (arithmetic) {
                const auto op = operands.at(r).toArray();
                input = QString("%1+%2+%3").arg(op.at(0).toInt()).arg(op.at(1).toInt()).arg(op.at(2).toInt());
            }
            cell(samples,r,0,input);
            cell(samples,r,1,QString::number(step));
            auto target = expected.at(r).toString("—"), result = decode(row);
            // Take the selected bit before reordering the word for the table.
            readouts += result.at(port->currentIndex());
            if (arithmetic) {
                std::reverse(target.begin()+1,target.end());
                std::reverse(result.begin()+1,result.end());
            }
            cell(samples,r,2,target);
            auto *actual = cell(samples,r,direct() ? 4 : 3,result);
            if (!expected.isEmpty() && actual->text()!=target)
                actual->setForeground(QColor("#c23c31"));
            if (direct()) {
                const auto ref = data["methods"].toArray().first().toObject()["probes"].toArray().at(step-1).toArray();
                auto *original = cell(samples,r,3,decode(ref));
                if (original->text()!=expected.at(r).toString()) original->setForeground(QColor("#c23c31"));
                const auto diff = std::abs(row.at(column()).toDouble() - ref.at(column()).toDouble());
                cell(samples,r,5,QString::number(diff*1.e6,'f',4));
            } else {
                for (int j=0;j<2;++j)
                    cell(samples,r,4+j,QString::number(row.at(2*port->currentIndex()+j).toDouble(),'f',5));
            }
        }
        plot->setData(data, column(), readouts);
        updateStep();
    }

    void updateStep()
    {
        if (data.isEmpty() || port->currentIndex()<0) return;
        const int step = cursor->value();
        if (validOutputs->isChecked() && !plot->inOutputWindow(step))
            fullTrace->setChecked(true);
        plot->setStep(step);
        const auto methods = data["methods"].toArray();
        for (int r=0;r<methods.size();++r) {
            const auto row = methods.at(r).toObject()["probes"].toArray().at(step-1).toArray();
            cell(metrics,r,2,QString::number(row.at(column()).toDouble(),'f',direct()?8:6));
        }
        samples->clearSelection();
        updateSampleState();
        const auto holds = data["holds"].toArray();
        for (int r=0;r<holds.size();++r)
            if (holds.at(r).toInt()==step) {samples->selectRow(r); break;}
    }

    void updateSampleState()
    {
        const int step = cursor->value();
        const auto holds = data["holds"].toArray();
        sampleState->setText(step < holds.first().toInt() ? t("Before first hold","首个有效采样前") :
                             holds.contains(step) ? t("Valid hold","有效采样") : t("Off sample","非采样步"));
        if (runtimeMode())
            sampleState->setText(sampleState->text()+"    ·    "+metrics->item(0,2)->text()+" V");
    }

    void jumpToPeak()
    {
        const auto methods = data["methods"].toArray();
        if (methods.size()<2) return;
        const auto ref = methods.first().toObject()["probes"].toArray();
        int step = 1;
        double peakValue = -1.;
        for (int i=1;i<methods.size();++i) {
            const auto trace = methods.at(i).toObject()["probes"].toArray();
            for (int j=0;j<trace.size();++j) {
                const double diff = std::abs(trace.at(j).toArray().at(column()).toDouble() -
                                             ref.at(j).toArray().at(column()).toDouble());
                if (diff>peakValue) { peakValue=diff; step=j+1; }
            }
        }
        cursor->setValue(step);
    }

    void save(bool image, bool durations=false)
    {
        const auto filename = QFileDialog::getSaveFileName(this,t("Save comparison","保存仿真结果"),
            QDir(path).filePath(durations ? "timings.csv" : name() + (image ? ".png" : ".csv")),
            image ? "PNG (*.png)" : "CSV (*.csv)");
        if (filename.isEmpty()) return;
        QSaveFile out(filename);
        bool ok = out.open(QIODevice::WriteOnly);
        if (ok && image) ok = grab().save(&out,"PNG");
        else if (ok) {
            QTextStream stream(&out);
            stream.setCodec("UTF-8");
            stream.setRealNumberPrecision(17);
            const auto holds = data["holds"].toArray();
            auto ports = strings(data["outputs"].toArray());
            for (auto &p: ports) p.replace('"',"\"\"");
            const auto methods = data["methods"].toArray();
            if (durations) {
                const QStringList fields{"case","molecules","steps","frames","median_s","peak_mib",
                    "fresh_s","stock_status","stock_wall_s","stock_steps","stock_peak_mib",
                    "limit_s","limit_gib","matrix_gib"};
                stream << fields.join(',') << ",median_device,fresh_device\n";
                for (const auto &item : data["runtime"].toArray()) {
                    const auto row = item.toObject();
                    QStringList values;
                    for (const auto &field : fields) {
                        const auto value = row[field];
                        if (field=="case" || field=="stock_status") values.append(value.toString());
                        else values.append(value.isDouble() ? QString::number(value.toDouble(),'g',15) : QString());
                    }
                    const auto actual = row["case"].toString()==name() ?
                        recordedDevice(methods.first().toObject()) : recordedDevice(row);
                    stream << values.join(',') << ",cpu," << actual.toLower() << '\n';
                }
            } else if (direct()) {
                stream << "step,hold,output,row,scerpa4_V,pulse_V,pulse_minus_scerpa4_uV\n";
                const auto ref = methods.at(0).toObject()["probes"].toArray();
                const auto pulse = methods.at(1).toObject()["probes"].toArray();
                for (int j=0;j<ref.size();++j) {
                    const auto x = ref.at(j).toArray(), y = pulse.at(j).toArray();
                    for (int i=0;i<x.size();++i) {
                        const double a = x.at(i).toDouble(), b = y.at(i).toDouble();
                        stream << j+1 << ',' << int(holds.contains(j+1)) << ",\"" << ports.at(i/2)
                               << "\"," << i%2+1 << ',' << a << ',' << b << ',' << 1.e6*(b-a) << '\n';
                    }
                }
            } else {
                stream << "method,step,hold,output,row,voltage_V\n";
                writeTraces(stream,methods,holds,ports);
            }
            stream.flush();
            ok = stream.status()==QTextStream::Ok;
        }
        if (!ok || !out.commit()) state->setText(t("Save failed. ", "保存失败。") + out.errorString());
        else state->setText(t("Saved to ", "已保存至 ") + filename);
    }

    static void writeTraces(QTextStream &stream,const QJsonArray &methods,const QJsonArray &holds,
                            const QStringList &ports)
    {
            for (const auto &item : methods) {
                const auto m = item.toObject();
                const auto rows = m["probes"].toArray();
                for (int j=0;j<rows.size();++j) {
                    const auto row = rows.at(j).toArray();
                    const bool hold = holds.contains(j+1);
                    for (int i=0;i<row.size();++i)
                        stream << m["id"].toString() << ',' << j+1 << ',' << int(hold) << ",\""
                               << ports.at(i/2) << "\"," << i%2+1 << ',' << row.at(i).toDouble() << '\n';
                }
            }
    }
};
} // namespace

void showMolecularComparison(MolecularEditor *editor,const QString &report)
{
    auto *dlg = new Comparison(editor);
    dlg->show();
    if (!report.isEmpty()) QTimer::singleShot(0,dlg,[dlg,report]{dlg->open(report);});
}
