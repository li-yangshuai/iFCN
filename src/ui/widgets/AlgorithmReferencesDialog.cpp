#include "AlgorithmReferencesDialog.h"
#include "LayoutDialog.h"
#include "ui/UiScale.h"

#include <QApplication>
#include <QClipboard>
#include <QDesktopServices>
#include <QDialogButtonBox>
#include <QLabel>
#include <QPushButton>
#include <QScrollArea>
#include <QUrl>
#include <QVBoxLayout>

namespace {
const QString repository = QStringLiteral("https://github.com/li-yangshuai/iFCN");
// These links cite the published implementations before the src/ reorganization.
const QString publishedSource = repository + "/blob/60908578ef53e3539b073e422a907b484389cccd/";
const QString tcas = QStringLiteral("IEEE Transactions on Circuits and Systems I: Regular Papers");

struct Source {
    const char *label;
    QString path;
};

struct Paper {
    const char *method, *edition, *description;
    QString title;
    QStringList authors;
    QString journal, date, year, doi, key;
    QString volume, issue, pages, note;
    QList<Source> sources;

    QString publication() const
    {
        QString text = journal;
        if (!volume.isEmpty()) {
            text += QString(", vol. %1, no. %2, pp. %3").arg(volume, issue, QString(pages).replace("--", "–"));
        }
        return text + ", " + date + " " + year;
    }

    QString citation() const
    {
        QString reference = publication();
        if (!note.isEmpty()) reference += " (" + note + ")";
        return QString("%1, and %2, “%3,” %4. https://doi.org/%5")
            .arg(authors.mid(0, authors.size() - 1).join(", "), authors.last(), title, reference, doi);
    }

    QString bibTeX() const
    {
        QString text = "@article{" + key;
        const auto field = [&](const QString &name, const QString &value) {
            if (!value.isEmpty()) text += ",\n  " + name + " = {" + value + "}";
        };
        field("author", authors.join(" and "));
        field("title", "{" + title + "}");
        field("journal", journal);
        field("year", year);
        field("volume", volume);
        field("number", issue);
        field("pages", pages);
        field("note", note);
        field("doi", doi);
        return text + "\n}\n";
    }
};

const Paper papers[] = {
    {"Heuristic (GA+A*)", "TCAS-I  ·  2022",
     "A genetic algorithm places gates on a regular clock grid. A* routes the connections.",
     "Field-Coupled Nanocomputing Placement and Routing With Genetic and A* Algorithms",
     {"Yangshuai Li", "Guangjun Xie", "Qian Han", "Xiaoshuai Li", "Gaisheng Li", "Bing Zhang", "Fei Peng"},
     tcas, "Nov.", "2022", "10.1109/TCSI.2022.3197450", "Li2022Genetic", "69", "11", "4619--4631", {},
     {{"GA placement", "include/autopr/algorithms/genetic.cpp"},
      {"A* routing", "include/autopr/algorithms/astar.cpp"}}},
    {"iFCN", "TCAS-I  ·  2026  ·  First published online in 2025",
     "The iFCN design flow converts RTL into a device layout through placement, routing and cell mapping.",
     "iFCN: An Automated RTL-to-Device Framework for Molecular Field-Coupled Nanocomputing Circuits",
     {"Yangshuai Li", "Fei Peng", "Xiansheng Tong", "Rongjie Zhu", "Qian Han", "Guangjun Xie"},
     tcas, "Feb.", "2026", "10.1109/TCSI.2025.3599115", "Li2026iFCN", "73", "2", "1196--1208", {},
     {{"Random clocking", "include/autopr/algorithms/irregularLayout.cpp"},
      {"Device mapping", "src/controllers/GateLevelMapping.cpp"}}},
    {"Sequential circuits", "IJCTA  ·  2026 Early View",
     "The sequential layout algorithm routes feedback paths and solves clock constraints across the circuit.",
     "Feedback-Aware Placement and Routing for Sequential Quantum-Dot Cellular Automata Circuits",
     {"Yangshuai Li", "Hao Xiao", "Tianyu Ma", "Liang Yao", "Qian Han", "Guangjun Xie"},
     "International Journal of Circuit Theory and Applications", "Dec. 6,", "2026",
     "10.1002/cta.70724", "Li2026Feedback", {}, {}, {}, "Early View",
     {{"Feedback routing", "src/app/ifcn_paper_cyclic_pnr.cpp"},
      {"Clock solver", "include/autopr/sequential/globalPhaseSolver.cpp"}}}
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
    using UiScale::px;
    setWindowTitle(tr("Algorithm References"));
    setObjectName("algorithmReferencesDialog");
    setStyleSheet(UiScale::style(QStringLiteral(
        "QWidget#referenceList, QWidget#referenceList QLabel { background: #ffffff; }"
        "QLabel { background: transparent; color: #435269; font-size: 13px; }"
        "QLabel#method { color: #16498a; font-weight: 600; font-size: 15px; }"
        "QLabel#paperTitle { color: #18283e; font-weight: 600; font-size: 15px; }"
        "QFrame#divider { background: #d6dfe9; }"
        "QPushButton { border-radius: 3px; min-height: 21px; padding: 2px 9px; font-size: 12px; }")));

    auto *outer = new QVBoxLayout(this);
    outer->setContentsMargins(0, 0, 0, 0);
    outer->setSpacing(0);
    auto *scroll = new QScrollArea(this);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setWidgetResizable(true);
    auto *content = new QWidget;
    content->setObjectName("referenceList");
    auto *list = new QVBoxLayout(content);
    list->setContentsMargins(px(22), px(16), px(22), px(16));
    list->setSpacing(px(6));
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

    int index = 0;
    for (const Paper &paper : papers) {
        if (index) {
            list->addSpacing(px(8));
            auto *line = new QFrame(content);
            line->setObjectName("divider");
            line->setFixedHeight(1);
            list->addWidget(line);
            list->addSpacing(px(8));
        }
        auto *bar = new QHBoxLayout;
        bar->setSpacing(px(10));
        auto *method = new QLabel(tr(paper.method));
        method->setObjectName("method");
        bar->addWidget(method);
        auto *edition = new QLabel(tr(paper.edition));
        edition->setWordWrap(true);
        bar->addWidget(edition, 1);
        const auto copyButton = [&](const QString &label, const QString &name,
                                    const QString &text, const QString &confirmation) {
            auto *button = new QPushButton(label);
            button->setObjectName(name + QString::number(index));
            button->setAccessibleName(label + " — " + method->text());
            button->setAutoDefault(false);
            connect(button, &QPushButton::clicked, this, [status, text, confirmation] {
                QApplication::clipboard()->setText(text);
                status->setText(confirmation);
            });
            bar->addWidget(button);
        };
        copyButton(tr("Copy citation"), "copyCitation", paper.citation(), tr("Citation copied."));
        copyButton(tr("Copy BibTeX"), "copyBibTeX", paper.bibTeX(), tr("BibTeX copied."));
        list->addLayout(bar);

        const auto addText = [&](const QString &text) {
            auto *label = new QLabel(text);
            label->setWordWrap(true);
            label->setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard);
            list->addWidget(label);
            return label;
        };
        addText(tr(paper.description));
        addText(paper.title)->setObjectName("paperTitle");
        addText(paper.authors.join(", "));
        addText(paper.publication());
        QStringList sources;
        for (const auto &source : paper.sources)
            sources << link(tr(source.label), publishedSource + source.path);
        list->addWidget(links(tr("DOI&nbsp; %1 &nbsp;&nbsp;&nbsp; Source code&nbsp; %2")
            .arg(link(paper.doi, "https://doi.org/" + paper.doi), sources.join(" &nbsp;·&nbsp; "))));
        ++index;
    }
    // The fixed-clock method has no separate paper in this bibliography.
    list->addSpacing(px(12));
    auto *lgd = new QLabel(tr("%1 · Layered Graph Drawing")
                           .arg(LayoutMethods::title(LayoutMethod::Fixed2DDWave)));
    lgd->setObjectName("method");
    lgd->setWordWrap(true);
    list->addWidget(lgd);
    auto *guide = new QLabel(tr("Under Place & Route → Combinational, choose %1 to keep inputs aligned "
                                "on the four-phase 2DDWave grid. Choose %2 to remove more rows and columns "
                                "with relaxed input timing. Check Input sync before using the layout.")
                             .arg(LayoutMethods::title(LayoutMethod::Fixed2DDWave),
                                  LayoutMethods::title(LayoutMethod::MaxCompaction2DDWave)));
    guide->setWordWrap(true);
    list->addWidget(guide);
    list->addStretch();

    auto *footer = new QHBoxLayout;
    footer->setContentsMargins(px(22), px(10), px(16), px(10));
    footer->addWidget(links(link(tr("iFCN on GitHub"), repository)));
    footer->addWidget(status, 1, Qt::AlignCenter);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    footer->addWidget(buttons);
    outer->addLayout(footer);
    resize(UiScale::windowSize(this, {920, 590}));
}
