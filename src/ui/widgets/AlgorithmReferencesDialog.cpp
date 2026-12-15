#include "AlgorithmReferencesDialog.h"
#include "LayoutDialog.h"
#include "ui/UiScale.h"

#include <QApplication>
#include <QClipboard>
#include <QComboBox>
#include <QDesktopServices>
#include <QDialogButtonBox>
#include <QLabel>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QUrl>
#include <QVBoxLayout>
#include <algorithm>
#include <iterator>

namespace {
const QString repository = QStringLiteral("https://github.com/li-yangshuai/iFCN");
// These links cite the published implementations before the src/ reorganization.
const QString publishedSource = repository + "/blob/60908578ef53e3539b073e422a907b484389cccd/";
const QString releaseSource = repository + "/blob/d490f0b0656f6502aafcd4aac629b209e13989d9/src/";
const QString tcas = QStringLiteral("IEEE Transactions on Circuits and Systems I: Regular Papers");

struct Source {
    const char *label;
    QString path;
};

struct Paper {
    // The timeline uses the first publication or tool release. Citations
    // use the final issue date, which may be in another year.
    int timelineMonth; // YYYYMM
    const char *method, *keywords, *contribution;
    QString title;
    QStringList authors;
    QString journal, date, year, doi, key;
    QString volume, issue, pages, note;
    QList<Source> sources;
    QString articleUrl;

    QString url() const
    {
        return doi.isEmpty() ? articleUrl : "https://doi.org/" + doi;
    }

    QString publication() const
    {
        QStringList fields{journal};
        if (!volume.isEmpty()) fields << "vol. " + volume;
        if (!issue.isEmpty()) fields << "no. " + issue;
        if (!pages.isEmpty()) fields << "pp. " + QString(pages).replace("--", "–");
        fields << (date + " " + year).trimmed();
        return fields.join(", ");
    }

    QString citation() const
    {
        QString reference = publication();
        if (!note.isEmpty()) reference += " (" + note + ")";
        const QString names = authors.size() <= 2 ? authors.join(" and ")
            : authors.mid(0, authors.size() - 1).join(", ") + ", and " + authors.last();
        return QString("%1, “%2,” %3. %4").arg(names, title, reference, url());
    }

    QString bibTeX() const
    {
        QString text = "@article{" + key;
        const auto field = [&](const QString &name, const QString &value) {
            if (!value.isEmpty()) text += ",\n  " + name + " = {" + value + "}";
        };
        QStringList bibAuthors = authors;
        bibAuthors.replaceInStrings("Frank Sill Torres", "Sill Torres, Frank");
        field("author", bibAuthors.join(" and "));
        field("title", "{" + title + "}");
        field("journal", journal);
        field("year", year);
        field("volume", volume);
        field("number", issue);
        field("pages", pages);
        field("note", note);
        if (doi.isEmpty()) field("url", articleUrl);
        else field("doi", doi);
        return text + "\n}\n";
    }
};

const Paper papers[] = {
    {202211, "Heuristic (GA+A*)", "Genetic placement · A* routing · Fixed clocking",
     "A genetic algorithm searches for gate positions. A* connects the gates along the allowed clock directions.",
     "Field-Coupled Nanocomputing Placement and Routing With Genetic and A* Algorithms",
     {"Yangshuai Li", "Guangjun Xie", "Qian Han", "Xiaoshuai Li", "Gaisheng Li", "Bing Zhang", "Fei Peng"},
     tcas, "Nov.", "2022", "10.1109/TCSI.2022.3197450", "Li2022Genetic", "69", "11", "4619--4631", {},
     {{"GA placement", "include/autopr/algorithms/genetic.cpp"},
      {"A* routing", "include/autopr/algorithms/astar.cpp"}}},
    {202508, "iFCN", "RTL synthesis · Random clocking · Device mapping",
     "iFCN turns a Verilog netlist into a device layout by combining placement, routing and clock assignment with cell mapping.",
     "iFCN: An Automated RTL-to-Device Framework for Molecular Field-Coupled Nanocomputing Circuits",
     {"Yangshuai Li", "Fei Peng", "Xiansheng Tong", "Rongjie Zhu", "Qian Han", "Guangjun Xie"},
     tcas, "Feb.", "2026", "10.1109/TCSI.2025.3599115", "Li2026iFCN", "73", "2", "1196--1208", {},
     {{"Random clocking", "include/autopr/algorithms/irregularLayout.cpp"},
      {"Device mapping", "src/controllers/GateLevelMapping.cpp"}}},
    {202612, "Sequential circuits", "Sequential logic · Feedback routing · Clock constraints",
     "The algorithm routes feedback paths and assigns clock phases across the circuit to coordinate signal arrival times.",
     "Feedback-Aware Placement and Routing for Sequential Quantum-Dot Cellular Automata Circuits",
     {"Yangshuai Li", "Hao Xiao", "Tianyu Ma", "Liang Yao", "Qian Han", "Guangjun Xie"},
     "International Journal of Circuit Theory and Applications", "Dec. 6,", "2026",
     "10.1002/cta.70724", "Li2026Feedback", {}, {}, {}, "Early View",
     {{"Feedback routing", "src/app/ifcn_paper_cyclic_pnr.cpp"},
      {"Clock solver", "include/autopr/sequential/globalPhaseSolver.cpp"}}},
    {202602, "Cell-level mapping", "Gate templates · Wire routing · Crossovers",
     "The mapper converts gates and routes into QCA cells, connects neighboring tiles and checks wire crossings.",
     "A scalable and adaptive cell-level mapping algorithm for QCA placement and routing",
     {"Xiansheng Tong", "Yangshuai Li", "Rongjie Zhu", "Fei Peng", "Guangjun Xie"},
     "International Journal of Electronics", "Aug.", "2026", "10.1080/00207217.2026.2630811",
     "Tong2026Mapping", "113", "8", "1492--1517", {},
     {{"Gate templates", releaseSource + "mapping/mapping.cpp"},
      {"Device mapping", releaseSource + "mapping/GateLevelMapping.cpp"}}},
    {201911, "Simulation object model", "HFUT simon · C++ object model · QCA cells",
     "Peng and colleagues describe the object model used by HFUT’s simon framework. iFCN uses it for both simulation engines.",
     "Automatic object model generation for nanoelectronics using C++ meta programming",
     {"Fei Peng", "Zhenjie Xiao", "Dong Xu", "Jianhong Huang", "Guangjun Xie"},
     "Electronics Letters", "Nov.", "2019", "10.1049/el.2019.1861",
     "Peng2019ObjectModel", "55", "24", "1286--1288", {},
     {{"Cell model", releaseSource + "simulation/Model.hpp"},
      {"Simulation engines", releaseSource + "simulation/Simulation.hpp"}}},
    {200403, "QCA simulation", "QCADesigner · Bistable approximation · Coherence vector",
     "QCADesigner is a reference simulator. In iFCN, the bistable engine solves for cell polarization, while the coherence-vector engine tracks its evolution over time.",
     "QCADesigner: A Rapid Design and Simulation Tool for Quantum-Dot Cellular Automata",
     {"K. Walus", "T. J. Dysart", "G. A. Jullien", "R. A. Budiman"},
     "IEEE Transactions on Nanotechnology", "Mar.", "2004", "10.1109/TNANO.2003.820815",
     "Walus2004QCADesigner", "3", "1", "26--31", {},
     {{"iFCN bistable engine", releaseSource + "simulation/AcceleratedBistable.hpp"},
      {"iFCN coherence vector", releaseSource + "simulation/AcceleratedCoherence.hpp"}}},
    {201812, "Energy analysis", "QCADesigner-E · Energy per cycle · Average power",
     "iFCN adapts the QCADesigner-E energy model to simon. It estimates heat transfer per cell and clock cycle, then computes average power.",
     "An Energy-Aware Model for the Logic Synthesis of Quantum-Dot Cellular Automata",
     {"Frank Sill Torres", "Robert Wille", "Philipp Niemann", "Rolf Drechsler"},
     "IEEE Transactions on Computer-Aided Design of Integrated Circuits and Systems", "Dec.", "2018",
     "10.1109/TCAD.2018.2789782", "SillTorres2018Energy", "37", "12", "3031--3041", {},
     {{"QCADesigner-E", "https://github.com/FSillT/QCADesigner-E/blob/master/QCADesignerE/src/coherence_vector_energy.c"},
      {"iFCN energy analysis", releaseSource + "power/EnergyAnalysis.hpp"}}},
    {200201, "Energy dissipation model", "Cell polarization · Clock work · Heat bath",
     "Timler and Lent model how a clocked QCA cell exchanges energy with its neighbors, the clock and the environment. This is the physical basis for QCADesigner-E.",
     "Power gain and dissipation in quantum-dot cellular automata",
     {"John Timler", "Craig S. Lent"}, "Journal of Applied Physics", "Jan.", "2002",
     "10.1063/1.1421217", "Timler2002Dissipation", "91", "2", "823--831", {},
     {{"iFCN energy equations", releaseSource + "power/EnergyAnalysis.hpp#L578-L606"}}},
    {202104, "Spars", "iFCN predecessor · Majority-inverter graphs · Logic depth",
     "Spars brought QCA synthesis, layout and simulation into one design flow. Its synthesis algorithm targets logic depth in majority-inverter graphs.",
     "Spars: A Full Flow Quantum-Dot Cellular Automata Circuit Design Tool",
     {"Fei Peng", "Yongqiang Zhang", "Rui Kuang", "Guangjun Xie"},
     "IEEE Transactions on Circuits and Systems II: Express Briefs", "Apr.", "2021",
     "10.1109/TCSII.2020.3039532", "Peng2021Spars", "68", "4", "1233--1237", {}, {},
     "https://wdzxy.hfut.edu.cn/2022/0828/c11308a282182/page.htm"},
    {201912, "Simulation framework", "HFUT simon · Bistable approximation · Coherence vector",
     "Xiao and colleagues reimplemented both simulation algorithms in an extensible C++ framework and demonstrated its use for energy analysis.",
     "Design of an extensible framework for QCA circuit simulation software",
     {"Zhen-jie Xiao", "Fei Peng", "Dong Xu", "Rui Kuang", "Guang-jun Xie"},
     "Microelectronics & Computer", {}, "2019", {}, "Xiao2019Simulation", "36", "12", "6--10", {},
     {{"Simulation engines", releaseSource + "simulation/Simulation.hpp"},
      {"iFCN energy analysis", releaseSource + "power/EnergyAnalysis.hpp"}},
     "https://mc.spacejournal.cn/article/id/3477bf7b-40db-499a-895c-76c15d43edac"}
};

QString link(const QString &label, const QString &url)
{
    return QString("<a style='color:%1' href='%2' title='%2'>%3</a>")
        .arg(UiScale::color(QColor("#165cb6")).name(), url.toHtmlEscaped(),
             label.toHtmlEscaped().replace(" ", "&nbsp;"));
}
} // namespace

AlgorithmReferencesDialog::AlgorithmReferencesDialog(QWidget *parent) : QDialog(parent)
{
    setWindowTitle(tr("Algorithm References"));
    setObjectName("algorithmReferencesDialog");
    auto *outer = new QVBoxLayout(this);
    outer->setContentsMargins(0, 0, 0, 0);
    outer->setSpacing(0);
    auto *navigation = new QHBoxLayout;
    auto *jumpLabel = new QLabel(tr("Timeline"), this);
    auto *jump = new QComboBox(this);
    jump->setObjectName("referenceNavigator");
    jump->setToolTip(tr("Jump to a method by year and name."));
    jump->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    jump->setMinimumContentsLength(12);
    jumpLabel->setBuddy(jump);
    navigation->addWidget(jumpLabel);
    navigation->addWidget(jump, 1);
    outer->addLayout(navigation);

    auto *scroll = new QScrollArea(this);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setWidgetResizable(true);
    auto *content = new QWidget;
    content->setObjectName("referenceList");
    auto *list = new QVBoxLayout(content);
    scroll->setWidget(content);
    outer->addWidget(scroll, 1);

    auto *status = new QLabel(this);
    status->setAccessibleName(tr("Citation status"));
    status->setWordWrap(true);
    const auto links = [this, status](const QString &html) {
        auto *label = new QLabel(html);
        label->setTextFormat(Qt::RichText);
        label->setTextInteractionFlags(Qt::TextBrowserInteraction);
        label->setWordWrap(true);
        connect(label, &QLabel::linkActivated, this, [status](const QString &url) {
            if (!QDesktopServices::openUrl(QUrl(url)))
                status->setText(tr("Could not open the link. Right-click it to copy the address."));
        });
        return label;
    };

    QList<QLabel *> anchors;
    const auto heading = [&](const QString &name, int year) {
        if (!anchors.isEmpty()) {
            auto *line = new QFrame(content);
            line->setObjectName("divider");
            line->setFixedHeight(1);
            list->addSpacing(6);
            list->addWidget(line);
            list->addSpacing(6);
        }
        const QString caption = QString::number(year) + " · " + name;
        auto *label = new QLabel(caption, content);
        label->setObjectName("method");
        label->setWordWrap(true);
        anchors << label;
        jump->addItem(caption);
        return label;
    };
    // Keep action identities stable when a newly cited work predates an existing one.
    QVector<int> timeline;
    for (int i = 0; i < int(std::size(papers)); ++i) timeline.append(i);
    std::stable_sort(timeline.begin(), timeline.end(), [](int a, int b) {
        return papers[a].timelineMonth < papers[b].timelineMonth;
    });
    for (int index : timeline) {
        const auto &paper = papers[index];
        auto *method = heading(tr(paper.method), paper.timelineMonth / 100);
        auto *bar = new QHBoxLayout;
        bar->addWidget(method, 1);
        const auto copyButton = [&](const QString &label, const QString &name, const QString &hint,
                                    const QString &text, const QString &confirmation) {
            auto *button = new QPushButton(label);
            button->setObjectName(name + QString::number(index));
            button->setAccessibleName(label + " — " + method->text());
            button->setToolTip(hint);
            button->setAutoDefault(false);
            connect(button, &QPushButton::clicked, this, [status, text, confirmation] {
                QApplication::clipboard()->setText(text);
                status->setText(confirmation);
            });
            bar->addWidget(button);
        };
        copyButton(tr("Copy citation"), "copyCitation", tr("Copy the formatted reference as plain text."),
                   paper.citation(), tr("Citation copied."));
        copyButton(tr("Copy BibTeX"), "copyBibTeX", tr("Copy this paper's BibTeX entry for a .bib file."),
                   paper.bibTeX(), tr("BibTeX copied."));
        list->addLayout(bar);

        const auto addText = [&](const QString &text, const QString &role = {}) {
            auto *label = new QLabel(text);
            label->setTextFormat(Qt::PlainText);
            label->setObjectName(role);
            label->setWordWrap(true);
            label->setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard);
            list->addWidget(label);
            return label;
        };
        addText(tr(paper.keywords), "keywords")->setAccessibleName(tr("Keywords"));
        addText(tr(paper.contribution), "contribution")->setAccessibleName(tr("Contribution"));
        addText(paper.title, "paperTitle");
        addText(paper.authors.join(", "));
        addText(paper.publication());
        QStringList sources;
        for (const auto &source : paper.sources) {
            const auto url = source.path.startsWith("https://") ? source.path : publishedSource + source.path;
            sources << link(tr(source.label), url);
        }
        QString details = paper.doi.isEmpty() ? link(tr("Journal article"), paper.url())
                                              : "DOI&nbsp; " + link(paper.doi, paper.url());
        if (!paper.doi.isEmpty() && !paper.articleUrl.isEmpty())
            details += " &nbsp;· " + link(tr("HFUT project history"), paper.articleUrl);
        if (!sources.isEmpty())
            details += " &nbsp;&nbsp; " + tr("Source code").toHtmlEscaped() + "&nbsp; " + sources.join(" &nbsp;· ");
        list->addWidget(links(details));
    }
    // The year here is the implementation year of LGD and LGD Max in iFCN.
    list->addWidget(heading(LayoutMethods::title(LayoutMethod::Fixed2DDWave), 2026));
    auto *lgdKeywords = new QLabel(tr("iFCN implementation · Layered graph drawing · Row and column compaction"));
    lgdKeywords->setObjectName("keywords");
    lgdKeywords->setWordWrap(true);
    list->addWidget(lgdKeywords);
    auto *guide = new QLabel(tr("Under Place & Route → Combinational, choose %1 to keep inputs aligned "
                                "on the four-phase 2DDWave grid. Choose %2 to remove more rows and columns "
                                "with relaxed input timing. Check Input sync before using the layout.")
                             .arg(LayoutMethods::title(LayoutMethod::Fixed2DDWave),
                                  LayoutMethods::title(LayoutMethod::MaxCompaction2DDWave)));
    guide->setWordWrap(true);
    guide->setObjectName("contribution");
    list->addWidget(guide);
    list->addWidget(links(tr("Source code").toHtmlEscaped() + "&nbsp; " +
        link(tr("2DDWave layout"), releaseSource + "layout/backend/src/algorithm/main/test_normal_graph_draw.py")));
    list->addStretch();

    // Jump within a single scrollable list, keeping every citation available
    // for keyboard navigation and text selection.
    connect(jump, qOverload<int>(&QComboBox::activated), this, [jump, scroll, anchors, list](int index) {
        auto *target = anchors.value(index);
        if (!target) return;
        scroll->verticalScrollBar()->setValue(target->y() - list->contentsMargins().top());
        // The last entries may fit entirely below an earlier heading.
        jump->setCurrentIndex(index);
    });
    connect(scroll->verticalScrollBar(), &QScrollBar::valueChanged, this, [jump, anchors, list](int top) {
        int index = 0;
        while (index + 1 < anchors.size() && anchors[index + 1]->y() <= top + list->contentsMargins().top())
            ++index;
        jump->setCurrentIndex(index);
    });

    auto *footer = new QHBoxLayout;
    footer->addWidget(links(link(tr("iFCN on GitHub"), repository)));
    footer->addWidget(status, 1, Qt::AlignCenter);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    footer->addWidget(buttons);
    outer->addLayout(footer);
    UiScale::installZoomShortcuts(this);
    UiScale::onChanged(this, [this, navigation, list, footer] {
        const int scale = parentWidget() ? UiScale::workspacePercent(parentWidget()->window()->size()) : UiScale::percent();
        const int margin = UiScale::px(18, scale);
        const int gap = UiScale::px(8, scale);
        navigation->setSpacing(gap);
        navigation->setContentsMargins(margin, gap, margin, gap);
        list->setContentsMargins(margin, gap, margin, gap);
        list->setSpacing(UiScale::px(5, scale));
        footer->setContentsMargins(margin, gap, margin, gap);
        setFont(UiScale::uiFont(scale));
        setStyleSheet(UiScale::style(QStringLiteral(
            "QWidget#referenceList { background: #ffffff; }"
            "QLabel, QComboBox, QPushButton { font-size: @uiFont; }"
            "QLabel { background: transparent; color: #53667c; }"
            "QLabel#method { color: #202c38; font-size: 15px; font-weight: 500; }"
            "QLabel#keywords { color: #144d81; font-weight: 500; }"
            "QLabel#contribution { color: #273342; }"
            "QLabel#paperTitle { color: #435269; font-weight: 500; padding-top: 4px; }"
            "QFrame#divider { background: #b9c3cf; }"
            "QPushButton { min-height: 21px; padding: 2px 9px; }"), scale));
    });
    resize(UiScale::windowSize(this, {900, 640}));
}
