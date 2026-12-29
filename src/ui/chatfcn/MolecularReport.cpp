#include "MolecularReport.h"
#include "molecular/Array32Logic.h"
#include "ui/UiScale.h"
#include "ui/molecular/Array32Editor.h"
#include "ui/molecular/MolecularEditor.h"

#include <QCoreApplication>
#include <QRegularExpression>
#include <exception>

namespace chatfcn {
namespace {
using UiScale::bilingual;
constexpr int portLimit = 8;

QString ports(const QStringList &names, const QMap<QString, int> &latency = {})
{
    // Imported QLL names can contain arbitrary text, including file paths.
    static const QRegularExpression identifier(QStringLiteral(R"(\A[A-Za-z0-9_]{1,32}\z)"));
    QStringList labels;
    for (int i = 0; i < names.size() && i < portLimit; ++i) {
        const QString &name = names.at(i);
        QString label = identifier.match(name).hasMatch() ? name : QString("#%1").arg(i + 1);
        if (latency.contains(name))
            label += QString(" (+%1)").arg(latency.value(name));
        labels << label;
    }
    if (names.size() > portLimit) labels << "…";
    return labels.join(", ");
}

QString issue(const QString &error)
{
    // Do not copy free-form terminal names or unknown template IDs into a report.
    if (error.startsWith("Terminal "))
        return bilingual("Check paired pins and their clock phases.", "请检查端口引脚配对及其时钟相位。");
    static const QRegularExpression timing(QStringLiteral(
        R"(^Unbalanced input timing at (\(-?\d+, -?\d+\)) \(cycles (\d+) and (\d+)\)\.$)"));
    const auto match = timing.match(error);
    if (match.hasMatch())
        return bilingual("Unbalanced input timing at %1 (cycles %2 and %3).",
                         "%1 处的输入时序不平衡，信号分别在第 %2 和第 %3 个周期到达。")
            .arg(match.captured(1), match.captured(2), match.captured(3));
    static const QRegularExpression phase(QStringLiteral(
        R"(^Expected phase 3 to 0 at (\(-?\d+, -?\d+\)) face ([NESW])\.$)"));
    const auto face = phase.match(error);
    if (face.hasMatch())
        return bilingual("Expected phase 3 → 0 at %1 face %2.", "%1 的 %2 侧应从相位 3 连接到相位 0。")
            .arg(face.captured(1), face.captured(2));
    if (error.startsWith("Unknown SIM(7) template") || error.size() > 128 ||
        error.contains('/') || error.contains('\\') || error.contains('\n'))
        return bilingual("Open Check Design for details.", "请打开“检查设计”查看详情。");
    return QCoreApplication::translate("MolecularDesign", error.toUtf8().constData());
}

QString layoutReport(const MolecularEditor &editor)
{
    const auto &design = editor.layoutData();
    if (design.sites.isEmpty())
        return bilingual("MolFCN · Empty layout. Place a SIM(7) cell to start.",
                         "MolFCN · 版图为空，请先放置 SIM(7) 单元。");

    const auto &sim = editor.settings();
    const auto check = mol::check(design);
    const bool raw = design.tiles.isEmpty();
    QStringList lines;
    if (raw) {
        lines << bilingual("MolFCN · Imported geometry · %1 sites", "MolFCN · 导入版图 · %1 个位点")
                     .arg(design.sites.size());
    } else {
        lines << bilingual("MolFCN · SIM(7) · %1 tiles · %2 sites", "MolFCN · SIM(7) · %1 个单元 · %2 个位点")
                     .arg(design.tiles.size()).arg(design.sites.size());
        QMap<QString, int> counts;
        for (const auto &placement : design.tiles)
            if (const auto *tile = mol::findTile(placement.id)) ++counts[tile->kind];
        QStringList kinds;
        for (auto it = counts.cbegin(); it != counts.cend(); ++it)
            kinds << QString("%1 × %2").arg(it.key()).arg(it.value());
        lines << kinds.join(" · ");
    }
    lines << bilingual("Inputs (%1) · %2", "输入 (%1) · %2").arg(check.inputs.size()).arg(ports(check.inputs))
          << bilingual("Outputs (%1) · %2", "输出 (%1) · %2").arg(check.outputs.size())
                 .arg(ports(check.outputs, raw ? sim.latency : check.latency));
    if (!check.errors.isEmpty()) {
        lines << bilingual("Design issues · %1", "设计问题 · %1").arg(check.errors.size());
        for (const auto &message : check.errors.mid(0, 3))
            lines << issue(message);
    } else if (raw) {
        lines << bilingual("Geometry checks passed. Manual delays (cycles) set for %1/%2 outputs.",
                           "版图检查通过。已为 %1/%2 个输出手动设置延迟（周期）。")
                     .arg(sim.latency.size()).arg(check.outputs.size());
    } else {
        lines << bilingual("Design checks passed · Output delays in cycles", "设计检查通过 · 输出延迟单位为周期");
        // evaluate() validates the entire layout again. Keep this sidebar preview small.
        if (!sim.words.isEmpty() && design.sites.size() <= 65536 &&
            sim.inputs.size() <= portLimit && check.outputs.size() <= portLimit) {
            const auto words = sim.words.mid(0, 8);
            const auto outputs = mol::evaluate(design, sim.inputs, words);
            QStringList rows;
            for (int i = 0; i < words.size(); ++i) {
                QString bits;
                for (const auto &column : outputs) bits += column.at(i);
                rows << words.at(i) + " → " + bits;
            }
            lines << bilingual("Digital preview · %1/%2 vectors", "数字逻辑预览 · %1/%2 组向量")
                         .arg(words.size()).arg(sim.words.size())
                  << rows.join(", ");
        } else {
            lines << bilingual("Input vectors · %1", "输入向量 · %1").arg(sim.words.size());
        }
    }
    const auto &sample = editor.sampleSummary();
    if (sample.samples) {
        lines << QString()
              << bilingual("DB17 · Hold step %1/28 · Load %2", "DB17 · 保持采样步 %1/28 · 负载 %2")
                     .arg(sim.holdStep).arg(sim.load)
              << bilingual("Maximum residual · %1 V", "最大残差 · %1 V").arg(sample.maxResidual, 0, 'g', 4);
        if (raw)
            lines << bilingual("%1 output samples · No digital reference", "%1 个输出样本 · 无数字参考")
                         .arg(sample.samples);
        else
            lines << bilingual("Samples matching digital logic · %1/%2", "与数字逻辑一致的样本 · %1/%2")
                         .arg(sample.samples - sample.differences).arg(sample.samples);
        lines << bilingual("Indeterminate (X) · %1", "不确定样本 (X) · %1").arg(sample.indeterminate);
        if (sample.firstVector)
            lines << bilingual("First difference at vector %1, output %2 · Expected %3, observed %4",
                               "首处差异在第 %1 组向量的第 %2 个输出，预期 %3，采样 %4")
                         .arg(sample.firstVector).arg(sample.firstOutput).arg(sample.expected).arg(sample.observed);
    }
    return lines.join('\n');
}

QString arrayReport(const Array32Editor &editor)
{
    using namespace mol::fpga;
    const auto &bits = editor.configuration();
    const quint32 input = editor.inputWord();
    quint32 lutOutputs = 0;
    const quint32 output = evaluateArray32(bits, input, &lutOutputs);
    const auto word = [](quint32 value) { return QString::number(value, 16).rightJustified(8, '0').toUpper(); };
    QStringList lines;
    lines << bilingual("Array32 FPGA · 32 lanes · 32 LUTs", "Array32 FPGA · 32 路 · 32 个 LUT")
          << bilingual("Static logic · PI 0x%1 → PO 0x%2", "静态逻辑 · PI 0x%1 → PO 0x%2")
                 .arg(word(input), word(output))
          << bilingual("LUTs with high output · %1/32", "输出为高电平的 LUT · %1/32").arg(qPopulationCount(lutOutputs))
          << bilingual("Target read cycle · k + %1", "目标读取周期 · k + %1").arg(array32().latency);
    const int mismatches = array32DelayMismatches(bits);
    lines << (mismatches ? bilingual("Unmatched LUT input delays · %1/96", "未对齐的 LUT 输入延迟 · %1/96")
                              .arg(mismatches)
                         : bilingual("All 96 LUT input delays aligned.", "96 个 LUT 输入延迟均已对齐。"));
    if (const auto *verified = editor.verifiedCompilation()) {
        lines << QString()
              << (verified->exhaustive
                  ? bilingual("Exhaustive frame check · %1/%1 passed", "逐帧穷举验证 · %1/%1 通过")
                  : bilingual("Sampled frame check · %1/%1 passed", "抽样帧验证 · %1/%1 通过")).arg(verified->vectors)
              << bilingual("LUTs · Logic %1 · Relay %2 · Constant %3", "LUT · 逻辑 %1 · 中继 %2 · 常量 %3")
                     .arg(verified->luts).arg(verified->relays).arg(verified->constants)
              << bilingual("Switches %1 · Crossovers %2", "开关 %1 · 交叉 %2")
                     .arg(verified->switches).arg(verified->crossings);
    } else {
        lines << bilingual("No frame verification for this configuration.", "当前配置暂无逐帧验证结果。");
    }
    return lines.join('\n');
}
} // namespace

QString molecularReport(const MolecularPage *page)
{
    try {
        if (const auto *editor = qobject_cast<const MolecularEditor *>(page)) return layoutReport(*editor);
        if (const auto *array = qobject_cast<const Array32Editor *>(page)) return arrayReport(*array);
    } catch (const std::exception &) {
        return bilingual("Could not evaluate this design. Check the layout and settings.",
                         "无法对当前设计求值，请检查版图和设置。");
    }
    return {};
}
} // namespace chatfcn
