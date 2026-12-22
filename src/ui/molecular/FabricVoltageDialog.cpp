#include "FabricVoltageDialog.h"
#include "ComparisonJob.h"
#include "ui/UiScale.h"
#include <QDialog>
#include <QDir>
#include <QFileDialog>
#include <QFrame>
#include <QGridLayout>
#include <QJsonArray>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QToolTip>
#include <QVBoxLayout>
#include <cmath>
#include <QXmlStreamReader>
#include <QJsonDocument>
#include <QProcess>
#include <QProgressDialog>
#include <QUuid>
#include <QFileInfo>

namespace
{
constexpr auto t = UiScale::bilingual;
const QColor upperColor("#54ddff"), lowerColor("#ffbb63");
const QColor good("#66e8bb"), bad("#ff917d"), muted("#a2b8ce");

QString voltage(QJsonValue v)
{
    if (!v.isDouble())
        return QStringLiteral("—");
    return (v.toDouble() > 0 ? "+" : "") + QString::number(v.toDouble(), 'f', 4);
}

bool matches(const QJsonObject &sample)
{
    const int bit = sample["bit"].toInt(-1);
    return (bit == 0 || bit == 1) && bit == sample["expected"].toInt(-1);
}

QLabel *label(const QString &text, QColor color = QColor("#e3eefb"), int px = 14, bool bold = false)
{
    auto *l = new QLabel(text);
    l->setTextFormat(Qt::PlainText);
    l->setStyleSheet(QString("background:transparent; border:none; color:%1; font-size:%2px; font-weight:%3;")
                         .arg(color.name())
                         .arg(px)
                         .arg(bold ? 600 : 400));
    return l;
}

// Read the same two-tile geometry passed to the solvers. Display both molecules
// per active site. The clock-zero output loads are external to the QLL.
class NandLayout final : public QWidget
{
    struct Site
    {
        int x, y, phase;
        QString pin;
    };
    QVector<Site> sites;
    bool valid = false;

  public:
    explicit NandLayout(const QString &path)
    {
        setMinimumSize(310, 230);
        QFile input(path);
        if (!input.open(QIODevice::ReadOnly))
            return;
        QXmlStreamReader xml(&input);
        Site s{};
        while (!xml.atEnd())
        {
            xml.readNext();
            if (!xml.isStartElement())
                continue;
            const auto a = xml.attributes();
            if (xml.name() == "item" || xml.name() == "pin")
            {
                s = {a.value("x").toInt(), a.value("y").toInt(), -1, a.value("name").toString()};
                if (s.x < 0 || s.x > 20 || s.y < 0 || s.y > 11)
                    return;
                if (xml.name() == "pin")
                    sites.append(s);
            }
            if (xml.name() == "property" && a.value("name") == "phase")
            {
                s.phase = a.value("value").toInt();
                if (s.phase < 0 || s.phase > 3)
                    return;
                sites.append(s);
            }
        }
        valid = !xml.hasError() && sites.size() == 80;
    }
    void paintEvent(QPaintEvent *) override
    {
        QPainter p(this);
        p.fillRect(rect(), QColor("#0b1624"));
        p.setRenderHint(QPainter::Antialiasing);
        p.setPen(muted);
        if (!valid)
        {
            p.drawText(rect(), Qt::AlignCenter, t("QLL unavailable", "无可用的 QLL 版图"));
            return;
        }
        QFont f = p.font();
        f.setPixelSize(13);
        p.setFont(f);
        const double d = qMin((width() - 54) / 21., (height() - 78) / 12.);
        const double ox = (width() - 21 * d) / 2, oy = (height() - 12 * d) / 2;
        const QColor colors[] = {"#33cbb4", "#669dff", "#bd86ff", "#ffaa51"};
        for (int i = 0; i < 2; ++i)
        {
            p.setPen(QColor("#364d66"));
            p.setBrush(QColor(i ? "#12243a" : "#16283d"));
            p.drawRect(QRectF(ox + 10 * i * d, oy + d, 10 * d, 10 * d));
            p.setPen(Qt::white);
            p.drawText(QRectF(ox + i * 10 * d, 8, 10 * d, 24), Qt::AlignCenter, i ? "INV" : "AND");
        }
        for (auto s : sites)
        {
            const double x = ox + (s.x + .5) * d, y = oy + (s.y + .5) * d;
            p.setPen(Qt::NoPen);
            if (s.phase == -1)
            {
                p.setBrush(QColor(s.pin == "Y" ? "#f16d84" : s.pin == "C0" ? "#8499ac" : "#219adb"));
                p.drawRoundedRect(QRectF(x - .44 * d, y - .44 * d, .88 * d, .88 * d), 2, 2);
                continue;
            }
            p.setBrush(colors[s.phase]);
            for (double offset : {-.215, .215})
                p.drawEllipse(QPointF(x + d * offset, y), d * .17, d * .17);
        }
        p.setPen(Qt::white);
        p.drawText(QRectF(ox - 26, oy + 6 * d - 11, 22, 22), Qt::AlignCenter, "0");
        p.drawText(QRectF(ox + 21 * d + 2, oy + 6 * d - 11, 22, 22), Qt::AlignCenter, "Y");
        p.drawText(QRectF(ox + 6 * d + 2, oy + .5 * d - 11, 22, 22), Qt::AlignCenter, "A");
        p.drawText(QRectF(ox + 6 * d + 2, oy + 11.5 * d - 11, 22, 22), Qt::AlignCenter, "B");
        for (int i = 0; i < 4; ++i)
        {
            p.setPen(colors[i]);
            p.drawText(QRectF(width() * .25 * i, height() - 32, width() * .25, 24), Qt::AlignCenter,
                       QString("●  φ%1").arg(i));
        }
    }
};

class VoltagePlot final : public QWidget
{
    QJsonArray trace, samples;
    double range;
    QRectF area() const { return QRectF(70, 42, width() - 110, height() - 96); }
    double x(int step) const
    {
        return area().left() + area().width() * (step - 1) / qMax(1, trace.size() - 1);
    }
    double y(double volts) const { return area().center().y() - volts / range * area().height() / 2; }
    void mouseMoveEvent(QMouseEvent *event) override
    {
        const auto box = area();
        if (!box.contains(event->pos()) || trace.isEmpty())
        {
            QToolTip::hideText();
            return;
        }
        const int index = qRound((event->x() - box.left()) / box.width() * (trace.size() - 1));
        const auto pair = trace.at(index).toArray();
        QToolTip::showText(
            event->globalPos(),
            QString("%1 %2   %3 %4 V   %5 %6 V")
                .arg(t("Step", "步"))
                .arg(index + 1)
                .arg(t("Upper", "上排"), voltage(pair.at(0)), t("Lower", "下排"), voltage(pair.at(1))),
            this);
    }
    void paintEvent(QPaintEvent *) override
    {
        QPainter p(this);
        p.fillRect(rect(), QColor("#0b1624"));
        p.setRenderHint(QPainter::Antialiasing);
        QFont font = p.font();
        font.setPixelSize(13);
        p.setFont(font);
        const QRectF box = area();
        p.setPen(muted);
        p.drawText(QRectF(0, 6, 68, 24), Qt::AlignCenter, "V");
        p.drawText(QRectF(0, height() - 27, width(), 22), Qt::AlignCenter,
                   t("Quasi-static step", "准静态步"));
        for (int i = -2; i <= 2; ++i)
        {
            const double v = range * i / 2;
            const double yy = y(v);
            p.setPen(i ? QColor("#243952") : QColor("#68849f"));
            p.drawLine(QPointF(box.left(), yy), QPointF(box.right(), yy));
            p.setPen(muted);
            p.drawText(QRectF(0, yy - 11, 58, 22), Qt::AlignRight | Qt::AlignVCenter,
                       (v > 0 ? "+" : "") + QString::number(v, 'g', 3));
        }
        if (trace.isEmpty())
        {
            p.drawText(box, Qt::AlignCenter, t("No voltage data", "无电压数据"));
            return;
        }
        const int pitch = qMax(1, int(std::ceil(trace.size() / 60.)) * 10);
        for (int step = 1; step <= trace.size(); step = (step == 1 ? pitch : step + pitch))
        {
            if (step != 1 && trace.size() - step < pitch / 2.)
                break;
            const double xx = x(step);
            p.setPen(QColor("#21374e"));
            p.drawLine(QPointF(xx, box.top()), QPointF(xx, box.bottom()));
            p.setPen(muted);
            p.drawText(QRectF(xx - 30, box.bottom() + 4, 60, 20), Qt::AlignCenter, QString::number(step));
        }
        p.drawText(QRectF(box.right() - 30, box.bottom() + 4, 60, 20), Qt::AlignCenter,
                   QString::number(trace.size()));
        for (auto item : samples)
        {
            const auto s = item.toObject();
            const int step = s["step"].toInt();
            if (step < 1 || step > trace.size())
                continue;
            const double xx = x(step);
            const QColor color = matches(s) ? good : bad;
            p.setPen(QPen(color, 1, Qt::DashLine));
            p.drawLine(QPointF(xx, box.top() - 5), QPointF(xx, box.bottom()));
            p.setPen(color);
            p.drawText(QRectF(xx - 38, 7, 76, 25), Qt::AlignCenter, s["word"].toString());
        }
        for (int row = 0; row < 2; ++row)
        {
            const QColor color = row ? lowerColor : upperColor;
            QPainterPath path;
            bool start = true;
            for (int i = 0; i < trace.size(); ++i)
            {
                const auto v = trace.at(i).toArray().at(row);
                if (!v.isDouble())
                {
                    start = true;
                    continue;
                }
                const QPointF point(x(i + 1), y(v.toDouble()));
                if (start)
                    path.moveTo(point);
                else
                    path.lineTo(point);
                start = false;
            }
            p.setPen(QPen(color, row ? 2.1 : 2.6, row ? Qt::DashLine : Qt::SolidLine, Qt::RoundCap,
                          Qt::RoundJoin));
            p.setBrush(Qt::NoBrush);
            p.drawPath(path);
            p.setPen(QPen(color, 2));
            p.setBrush(row ? color : QColor("#0b1624"));
            for (auto item : samples)
            {
                const auto s = item.toObject();
                const int step = s["step"].toInt();
                const auto v = s[row ? "lower" : "upper"];
                if (step >= 1 && step <= trace.size() && v.isDouble())
                    p.drawEllipse(QPointF(x(step), y(v.toDouble())), row ? 2. : 6., row ? 2. : 6.);
            }
        }
    }

  public:
    explicit VoltagePlot(const QJsonObject &result)
        : trace(result["trace"].toArray()), samples(result["samples"].toArray())
    {
        setObjectName("fabricVoltagePlot");
        setMouseTracking(true);
        setMinimumSize(500, 230);
        double peak = 0.001;
        for (auto pair : trace)
            for (auto value : pair.toArray())
                peak = qMax(peak, std::abs(value.toDouble()));
        const double unit = std::pow(10., std::floor(std::log10(peak)));
        range = unit * std::ceil(peak * 1.08 / unit);
    }
};
} // namespace

static void rerunNand(QWidget *parent);

void showFabricVoltage(QWidget *parent, const QJsonObject &result, const QString &runDir)
{
    const auto cmp = result["comparison"].toObject();
    const bool dual = !cmp.isEmpty();
    const bool archived = result["archived"].toBool();
    auto *dialog = new QDialog(parent);
    dialog->setObjectName("fabricVoltageDialog");
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setWindowTitle(dual ? t("SCERPA · NAND comparison", "SCERPA · 两级 NAND 对照实验")
                                : t("SCERPA output voltage", "SCERPA 输出电压"));
    dialog->setStyleSheet(R"CSS(
QDialog#fabricVoltageDialog, QFrame#voltageReport {background:#111c2c;}
QFrame#samples {background:#18283b; border:1px solid #2b3f55; border-radius:5px;}
QLineEdit, QPushButton {background:#22384e; color:#deecfa; border:1px solid #385169;
                       border-radius:4px; padding:6px 10px; font-size:13px;}
QPushButton:hover {background:#304b65;}
QLineEdit {background:#0b1624; selection-background-color:#256491;}
)CSS");
    auto *layout = new QVBoxLayout(dialog);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    auto *report = new QFrame;
    report->setObjectName("voltageReport");
    layout->addWidget(report, 1);
    auto *body = new QVBoxLayout(report);
    body->setContentsMargins(18, 14, 18, 10);
    body->setSpacing(10);
    const auto samples = result["samples"].toArray();
    bool pass = result["pass"].toBool() && !samples.isEmpty();
    for (auto item : samples)
        pass &= matches(item.toObject());
    auto *title = new QHBoxLayout;
    title->addWidget(label(t("SCERPA   /   Output voltage", "SCERPA   /   输出电压"), Qt::white, 18, true));
    title->addStretch();
    if (archived)
    {
        title->addWidget(label(t("Archived example", "存档示例"), lowerColor, 14, true));
        title->addSpacing(12);
    }
    title->addWidget(label(dual ? t("Two-stage NAND · Full circuit", "两级 NAND · 完整小电路")
                                : t("Single SIM(7) tile only", "仅验证单个 SIM(7) tile 的局部条件"),
                           upperColor, 14, true));
    title->addSpacing(12);
    title->addWidget(label(pass ? t("PASS", "通过") : t("FAIL", "未通过"), pass ? good : bad, 16, true));
    body->addLayout(title);
    QStringList inputs;
    for (auto input : result["inputs"].toArray())
        inputs.append(input.toString());
    const QString identity = dual ? t("AND → INV    ·    2 cycles    ·    Four consecutive inputs",
                                      "AND → INV    ·    两周期延迟    ·    4 组连续输入")
                                  : QString("%1   /   %2   /   %3     ·     %4  (%5, %6)")
                                        .arg(result["design"].toString(), result["net"].toString(),
                                             result["block"].toString(), result["kind"].toString())
                                        .arg(result["x"].toInt())
                                        .arg(result["y"].toInt());
    auto *info = new QHBoxLayout;
    auto *name = label(identity);
    name->setWordWrap(true);
    info->addWidget(name, 1);
    info->addWidget(label(inputs.join(", ") + "  →  " + result["output"].toString(), upperColor, 15, true));
    info->addSpacing(15);
    auto *moleculeCount = label({}, muted);
    info->addWidget(moleculeCount);
    body->addLayout(info);
    auto *legend = new QHBoxLayout;
    if (dual)
    {
        legend->addWidget(
            label(t("SIM(7) layout   ·   144 active molecules", "SIM(7) 版图   ·   144 个有源分子"),
                  Qt::white, 13, true));
        legend->addStretch();
    }
    legend->addWidget(label(t("━━  Upper row", "━━  上排"), upperColor, 13));
    legend->addSpacing(14);
    legend->addWidget(label(t("╍╍  Lower row", "╍╍  下排"), lowerColor, 13));
    legend->addStretch();
    legend->addWidget(label(t("Input words at hold samples", "虚线标出保持采样点及输入组合"), muted, 13));
    body->addLayout(legend);
    auto *plots = new QHBoxLayout;
    if (dual)
        plots->addWidget(new NandLayout(runDir + "/nand2.qll"), 4);
    auto *plot = new VoltagePlot(result);
    plots->addWidget(plot, 8);
    body->addLayout(plots, 1);

    auto *table = new QFrame;
    table->setObjectName("samples");
    auto *grid = new QGridLayout(table);
    grid->setContentsMargins(10, 8, 10, 9);
    grid->setSpacing(6);
    auto cell = [&](int row, int col, const QString &value, QColor color)
    {
        auto *l = label(value, color, row ? 14 : 13, row && col == 5);
        l->setAlignment(Qt::AlignCenter);
        grid->addWidget(l, row, col);
        grid->setColumnStretch(col, 1);
        return l;
    };
    auto *inputHeader = cell(0, 0, {}, muted);
    QStringList columns{t("Hold step", "保持步"),
                        t("Expected", "期望"),
                        t("Upper (V)", "上排 (V)"),
                        t("Lower (V)", "下排 (V)"),
                        t("Readout", "实际读出")};
    for (int i = 0; i < columns.size(); ++i)
        cell(0, i + 1, columns[i], muted);
    int row = 0;
    for (auto value : samples)
    {
        const auto s = value.toObject();
        const int bit = s["bit"].toInt(-1);
        cell(++row, 0, s["word"].toString(), Qt::white);
        cell(row, 1, QString::number(s["step"].toInt()), Qt::white);
        cell(row, 2, QString::number(s["expected"].toInt()), Qt::white);
        cell(row, 3, voltage(s["upper"]), upperColor);
        cell(row, 4, voltage(s["lower"]), lowerColor);
        cell(row, 5, bit < 0 ? t("Invalid", "无效") : QString::number(bit), matches(s) ? good : bad);
    }
    body->addWidget(table);
    auto *times = dual ? label({}, upperColor, 14, true) : nullptr;
    if (times) body->addWidget(times);
    auto *attribution = label({}, muted, 12);
    body->addWidget(attribution);
    const auto refresh = [=, count = result["molecules"].toInt(), id = result["engine"].toString()] {
        plot->update();
        moleculeCount->setText(QString::number(count) + t(" solved molecules", " 个待求解分子"));
        inputHeader->setText(t("Input", "输入") + "  " + inputs.join(""));
        QString engine = id;
        if (id == "octave-lattice")
            engine = t("MolFCN FFT", "MolFCN 网格卷积加速");
        else if (id == "octave-vectorized")
            engine = t("MolFCN vectorization", "MolFCN 向量化加速");
        else if (id == "octave-original")
            engine = t("Original solver", "原版求解器");
        attribution->setText(t("Third-party SCERPA", "第三方 SCERPA") +
                             " (Politecnico di Torino)    ·    GNU Octave    ·    DB17    ·    " + engine);
        if (!times) return;
        const int n = cmp["trials"].toInt(1);
        const auto timing = archived ? t("Recorded run", "存档测量")
                            : n > 1 ? t("Median of %1 runs", "%1 轮求解中位数").arg(n)
                                    : t("Single run", "本轮求解");
        times->setText(
            timing + t("    ·    Vectorized sum  %1 s    ·    FFT  %2 s    ·    %3×    ·    max |ΔV|  %4 V",
                       "    ·    向量化直接求和  %1 s    ·    FFT  %2 s    ·    加速  %3×    ·    最大电压差 "
                       " %4 V")
                         .arg(cmp["direct_s"].toDouble(), 0, 'f', 2)
                         .arg(cmp["lattice_s"].toDouble(), 0, 'f', 2)
                         .arg(cmp["speedup"].toDouble(), 0, 'f', 2)
                         .arg(cmp["max_error_V"].toDouble(), 0, 'e', 2));
    };
    refresh();
    UiScale::onLanguageChanged(dialog, refresh);
    auto *footer = new QHBoxLayout;
    footer->setSpacing(9);
    footer->setContentsMargins(18, 0, 18, 14);
    footer->addWidget(label(archived ? t("Example folder", "示例目录") : t("Run folder", "运行目录"),
                            muted, 13));
    auto *path = new QLineEdit(QDir::toNativeSeparators(runDir));
    path->setReadOnly(true);
    path->setToolTip(path->text());
    footer->addWidget(path, 1);
    auto *save = new QPushButton(t("Save PNG…", "另存 PNG…"));
    save->setObjectName("fabricVoltageSave");
    save->setAutoDefault(false);
    if (dual)
    {
        auto *again = new QPushButton(t("Run both again", "重新运行对照"));
        again->setObjectName("rerunNand");
        again->setAutoDefault(false);
        again->setToolTip(t("Requires Python 3.9+, GNU Octave and a local SCERPA 4 checkout on Linux or macOS.",
                            "需在 Linux 或 macOS 下安装 Python 3.9+、GNU Octave，并配置本地 SCERPA 4。"));
#if !defined(Q_OS_LINUX) && !defined(Q_OS_MACOS)
        again->setEnabled(false);
#endif
        QObject::connect(again, &QPushButton::clicked, dialog, [parent] { rerunNand(parent); });
        footer->addWidget(again);
    }
    footer->addWidget(save);
    layout->addLayout(footer);
    QObject::connect(
        save, &QPushButton::clicked, dialog,
        [dialog, report, runDir, archived]
        {
            QFileDialog picker(dialog, t("Save voltage report", "保存电压报告"),
                               archived ? QDir::homePath() : runDir, "PNG (*.png)");
            picker.setAcceptMode(QFileDialog::AcceptSave);
            picker.setDefaultSuffix("png");
            picker.selectFile("SCERPA.png");
            if (picker.exec() != QDialog::Accepted)
                return;
            const QString file = picker.selectedFiles().value(0);
            if (!report->grab().save(file, "PNG"))
                QMessageBox::warning(dialog, "SCERPA", t("Could not save the PNG.", "无法保存 PNG。"));
        });
    dialog->resize(dual ? 1210 : 920, dual ? 710 : 675);
    dialog->show();
}

void openFabricNandReport(QWidget *parent, const QString &file)
{
    QFile data(file);
    QJsonObject result;
    if (data.open(QIODevice::ReadOnly))
        result = QJsonDocument::fromJson(data.readAll()).object();
    const auto comparison = result["comparison"].toObject();
    if (result["design"].toString() != "nand2" || result["trace"].toArray().size() != 148 ||
        result["samples"].toArray().size() != 4 || comparison["count"].toInt() != 23680 ||
        comparison["direct_s"].toDouble() <= 0 || comparison["lattice_s"].toDouble() <= 0 ||
        !comparison["max_error_V"].isDouble() || !comparison["speedup"].isDouble())
    {
        QMessageBox::warning(parent, "SCERPA",
                             t("Incomplete NAND comparison.", "NAND 对照数据不完整。") + "\n" + file);
        return;
    }
    showFabricVoltage(parent, result, QFileInfo(file).absolutePath());
}

void runFabricNand(QWidget *parent)
{
    openFabricNandReport(parent, db17::Job::backendRoot().absoluteFilePath("../nand/result.json"));
}

static void rerunNand(QWidget *parent)
{
    if (auto *old = parent->findChild<QProgressDialog *>("nandProgress", Qt::FindDirectChildrenOnly))
    {
        old->raise();
        return;
    }
    const auto root = qEnvironmentVariable("IFCN_SCERPA_RESULTS", QDir::homePath() + "/iFCN/SCERPA");
    const auto folder = QDir(root).absoluteFilePath("NAND-" + QUuid::createUuid().toString(QUuid::Id128));
    const auto script = db17::Job::backendRoot().absoluteFilePath("../nand/compare.py");
    const auto python = db17::Job::python();
    const auto database = db17::Job::database();
    if (python.isEmpty() || database.isEmpty() || !QFileInfo(QDir(database).filePath("SCERPA.m")).isFile() ||
        !QFileInfo::exists(script))
    {
        QMessageBox::warning(parent, "SCERPA",
            t("This comparison needs the iFCN NAND example, Python 3.9+ and GNU Octave. "
              "Choose a full SCERPA 4 checkout under File → Molecular Models.",
              "本实验需要 iFCN NAND 示例、Python 3.9+ 和 GNU Octave。"
              "请在“文件 → 分子模型”中选择完整的 SCERPA 4 源码目录。"));
        return;
    }
    auto *progress = new QProgressDialog(t("Checking the SCERPA 4 installation…", "正在检查 SCERPA 4 安装…"),
                                         t("Cancel", "取消"), 0, 296, parent);
    progress->setObjectName("nandProgress");
    progress->setWindowTitle(t("SCERPA · Two-stage NAND", "SCERPA · 两级 NAND 对照实验"));
    progress->setMinimumWidth(420);
    progress->setAutoClose(false);
    progress->setAutoReset(false);
    progress->setValue(0);
    auto *proc = new QProcess(progress);
    proc->setWorkingDirectory(QFileInfo(script).absolutePath());
    QObject::connect(progress, &QProgressDialog::canceled, proc, &QProcess::terminate);
    QObject::connect(progress, &QObject::destroyed, proc,
                     [proc]
                     {
                         if (proc->state() != QProcess::NotRunning)
                         {
                             proc->terminate();
                             proc->waitForFinished(2500);
                         }
                     });
    QObject::connect(proc, &QProcess::readyReadStandardOutput, progress,
                     [progress, proc]
                     {
                         while (proc->canReadLine())
                         {
                             const auto line = QString::fromUtf8(proc->readLine()).trimmed();
                             if (line.startsWith("RUN "))
                                 progress->setProperty("fft", line == "RUN lattice");
                             if (!line.startsWith("STEP ") || progress->wasCanceled())
                                 continue;
                             const int step = line.mid(5).section('/', 0, 0).toInt();
                             const bool fft = progress->property("fft").toBool();
                             progress->setLabelText(
                                 (fft ? t("2/2    FFT convolution", "2/2    FFT 网格卷积")
                                      : t("1/2    Vectorized sum", "1/2    向量化直接求和")) +
                                 QString("    ·    %1 / 148").arg(step));
                             progress->setValue((fft ? 148 : 0) + step);
                         }
                     });
    auto done = [parent, progress, proc, folder](bool ok)
    {
        progress->hide();
        progress->deleteLater();
        if (progress->wasCanceled())
            return;
        if (!ok && !QFileInfo::exists(folder + "/result.json"))
        {
            auto err = QString::fromUtf8(proc->readAllStandardError()).trimmed();
            QMessageBox::warning(parent, "SCERPA", err.isEmpty() ? proc->errorString() : err);
            return;
        }
        openFabricNandReport(parent, folder + "/result.json");
    };
    QObject::connect(proc, &QProcess::errorOccurred, progress,
                     [done](QProcess::ProcessError e)
                     {
                         if (e == QProcess::FailedToStart)
                             done(false);
                     });
    QObject::connect(proc, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), progress,
                     [done](int code, QProcess::ExitStatus exit)
                     { done(code == 0 && exit == QProcess::NormalExit); });
    progress->show();
    proc->start(python, {"-B", "-u", script, "--scerpa", database, "--out", folder});
}
