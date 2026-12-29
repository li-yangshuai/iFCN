#include "AlgorithmReferencesDialog.h"
#include "ui/UiScale.h"

#include <QApplication>
#include <QClipboard>
#include <QComboBox>
#include <QDesktopServices>
#include <QDialogButtonBox>
#include <QLabel>
#include <QListView>
#include <QPainter>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QStyle>
#include <QStyledItemDelegate>
#include <QTabBar>
#include <QTabWidget>
#include <QTimer>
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

using Track = AlgorithmReferencesDialog::Track;

struct Paper {
    Track track;
    // The timeline uses the first publication date. Citations
    // use the final issue date, which may be in another year.
    int timelineMonth; // YYYYMM
    const char *method, *keywords;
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
        if (!pages.isEmpty()) {
            if (pages.contains("--")) fields << "pp. " + QString(pages).replace("--", "–");
            else fields << "Art. no. " + pages;
        }
        fields << (date + " " + year).trimmed();
        QString reference = fields.join(", ");
        if (!note.isEmpty()) reference += " (" + note + ")";
        return reference;
    }

    QString authorNames() const
    {
        return authors.size() <= 2 ? authors.join(" and ")
            : authors.mid(0, authors.size() - 1).join(", ") + ", and " + authors.last();
    }

    QString citation() const
    {
        return QString("%1, “%2,” %3. %4").arg(authorNames(), title, publication(), url());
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
    {Track::QCA, 202211, "Heuristic (GA+A*)", "Genetic placement · A* routing",
     "Field-Coupled Nanocomputing Placement and Routing With Genetic and A* Algorithms",
     {"Yangshuai Li", "Guangjun Xie", "Qian Han", "Xiaoshuai Li", "Gaisheng Li", "Bing Zhang", "Fei Peng"},
     tcas, "Nov.", "2022", "10.1109/TCSI.2022.3197450", "Li2022Genetic", "69", "11", "4619--4631", {},
     {{"GA placement", "include/autopr/algorithms/genetic.cpp"},
      {"A* routing", "include/autopr/algorithms/astar.cpp"}}},
    // Group by the workspace using the implementation, keeping the published title intact.
    {Track::QCA, 202508, "iFCN", "RTL synthesis · Device mapping",
     "iFCN: An Automated RTL-to-Device Framework for Molecular Field-Coupled Nanocomputing Circuits",
     {"Yangshuai Li", "Fei Peng", "Xiansheng Tong", "Rongjie Zhu", "Qian Han", "Guangjun Xie"},
     tcas, "Feb.", "2026", "10.1109/TCSI.2025.3599115", "Li2026iFCN", "73", "2", "1196--1208", {},
     {{"Random clocking", "include/autopr/algorithms/irregularLayout.cpp"},
      {"Device mapping", "src/controllers/GateLevelMapping.cpp"}}},
    {Track::QCA, 202612, "Sequential circuits", "Feedback routing · Clocking",
     "Feedback-Aware Placement and Routing for Sequential Quantum-Dot Cellular Automata Circuits",
     {"Yangshuai Li", "Hao Xiao", "Tianyu Ma", "Liang Yao", "Qian Han", "Guangjun Xie"},
     "International Journal of Circuit Theory and Applications", "Dec. 6,", "2026",
     "10.1002/cta.70724", "Li2026Feedback", {}, {}, {}, "Early View",
     {{"Feedback routing", "src/app/ifcn_paper_cyclic_pnr.cpp"},
      {"Clock solver", "include/autopr/sequential/globalPhaseSolver.cpp"}}},
    {Track::QCA, 202602, "Cell-level mapping", "Gate templates · Crossovers",
     "A scalable and adaptive cell-level mapping algorithm for QCA placement and routing",
     {"Xiansheng Tong", "Yangshuai Li", "Rongjie Zhu", "Fei Peng", "Guangjun Xie"},
     "International Journal of Electronics", "Aug.", "2026", "10.1080/00207217.2026.2630811",
     "Tong2026Mapping", "113", "8", "1492--1517", {},
     {{"Gate templates", releaseSource + "mapping/mapping.cpp"},
      {"Device mapping", releaseSource + "mapping/GateLevelMapping.cpp"}}},
    {Track::QCA, 201911, "Simulation object model", "simon · C++ models",
     "Automatic object model generation for nanoelectronics using C++ meta programming",
     {"Fei Peng", "Zhenjie Xiao", "Dong Xu", "Jianhong Huang", "Guangjun Xie"},
     "Electronics Letters", "Nov.", "2019", "10.1049/el.2019.1861",
     "Peng2019ObjectModel", "55", "24", "1286--1288", {},
     {{"Cell model", releaseSource + "simulation/Model.hpp"},
      {"Simulation engines", releaseSource + "simulation/Simulation.hpp"}}},
    {Track::QCA, 200403, "QCA simulation", "Bistable · Coherence vector",
     "QCADesigner: A Rapid Design and Simulation Tool for Quantum-Dot Cellular Automata",
     {"K. Walus", "T. J. Dysart", "G. A. Jullien", "R. A. Budiman"},
     "IEEE Transactions on Nanotechnology", "Mar.", "2004", "10.1109/TNANO.2003.820815",
     "Walus2004QCADesigner", "3", "1", "26--31", {},
     {{"iFCN bistable engine", releaseSource + "simulation/AcceleratedBistable.hpp"},
      {"iFCN coherence vector", releaseSource + "simulation/AcceleratedCoherence.hpp"}}},
    {Track::QCA, 201812, "Energy analysis", "QCADesigner-E · Power",
     "An Energy-Aware Model for the Logic Synthesis of Quantum-Dot Cellular Automata",
     {"Frank Sill Torres", "Robert Wille", "Philipp Niemann", "Rolf Drechsler"},
     "IEEE Transactions on Computer-Aided Design of Integrated Circuits and Systems", "Dec.", "2018",
     "10.1109/TCAD.2018.2789782", "SillTorres2018Energy", "37", "12", "3031--3041", {},
     {{"QCADesigner-E", "https://github.com/FSillT/QCADesigner-E/blob/master/QCADesignerE/src/coherence_vector_energy.c"},
      {"iFCN energy analysis", releaseSource + "power/EnergyAnalysis.hpp"}}},
    {Track::QCA, 200201, "Energy dissipation model", "Clock work · Heat",
     "Power gain and dissipation in quantum-dot cellular automata",
     {"John Timler", "Craig S. Lent"}, "Journal of Applied Physics", "Jan.", "2002",
     "10.1063/1.1421217", "Timler2002Dissipation", "91", "2", "823--831", {},
     {{"iFCN energy equations", releaseSource + "power/EnergyAnalysis.hpp#L578-L606"}}},
    {Track::QCA, 202104, "Spars", "MIG synthesis · Logic depth",
     "Spars: A Full Flow Quantum-Dot Cellular Automata Circuit Design Tool",
     {"Fei Peng", "Yongqiang Zhang", "Rui Kuang", "Guangjun Xie"},
     "IEEE Transactions on Circuits and Systems II: Express Briefs", "Apr.", "2021",
     "10.1109/TCSII.2020.3039532", "Peng2021Spars", "68", "4", "1233--1237", {}, {},
     "https://wdzxy.hfut.edu.cn/2022/0828/c11308a282182/page.htm"},
    {Track::QCA, 201912, "Simulation framework", "simon · Simulation",
     "Design of an extensible framework for QCA circuit simulation software",
     {"Zhen-jie Xiao", "Fei Peng", "Dong Xu", "Rui Kuang", "Guang-jun Xie"},
     "Microelectronics & Computer", {}, "2019", {}, "Xiao2019Simulation", "36", "12", "6--10", {},
     {{"Simulation engines", releaseSource + "simulation/Simulation.hpp"},
      {"iFCN energy analysis", releaseSource + "power/EnergyAnalysis.hpp"}},
     "https://mc.spacejournal.cn/article/id/3477bf7b-40db-499a-895c-76c15d43edac"},
    {Track::Molecular, 201912, "SCERPA", "Electrostatics · Propagation",
     "SCERPA: A Self-Consistent Algorithm for the Evaluation of the Information Propagation in Molecular Field-Coupled Nanocomputing",
     {"Yuri Ardesi", "Ruiyu Wang", "Giovanna Turvani", "Gianluca Piccinini", "Mariagrazia Graziano"},
     "IEEE Transactions on Computer-Aided Design of Integrated Circuits and Systems", "Oct.", "2020",
     "10.1109/TCAD.2019.2960360", "Ardesi2020SCERPA", "39", "10", "2749--2760", {},
     {{"SCERPA", "https://github.com/vlsi-nanocomputing/SCERPA"}}},
    {Track::Molecular, 202101, "Clocked SCERPA", "Clocking · Voltage",
     "SCERPA Simulation of Clocked Molecular Field-Coupling Nanocomputing",
     {"Yuri Ardesi", "Giovanna Turvani", "Mariagrazia Graziano", "Gianluca Piccinini"},
     "IEEE Transactions on Very Large Scale Integration (VLSI) Systems", "Mar.", "2021",
     "10.1109/TVLSI.2020.3045198", "Ardesi2021ClockedSCERPA", "29", "3", "558--567", {},
     {{"SCERPA 4", "https://github.com/vlsi-nanocomputing/SCERPA/tree/f2e21800bc2ea3571901d20fae467e22d909a36c"}}},
    {Track::Molecular, 202201, "SCERPA DB17", "DB17 · Zwitterion",
     "Impact of Molecular Electrostatics on Field-Coupled Nanocomputing and Quantum-Dot Cellular Automata Circuits",
     {"Yuri Ardesi", "Giuliana Beretta", "Marco Vacca", "Gianluca Piccinini", "Mariagrazia Graziano"},
     "Electronics", "Jan.", "2022", "10.3390/electronics11020276", "Ardesi2022Electrostatics", "11", "2", "276", {},
     {{"DB17", "https://github.com/vlsi-nanocomputing/SCERPA/tree/f2e21800bc2ea3571901d20fae467e22d909a36c/Database/17.ideal_zwitterionic"}}}
};

QString link(const QString &label, const QString &url)
{
    return QString("<a style='color:%1; text-decoration:none' href='%2' title='%2'>%3</a>")
        .arg(UiScale::color(QColor("#165cb6")).name(), url.toHtmlEscaped(),
             label.toHtmlEscaped());
}

// The list and the compact selector share one model. Keep the full caption
// for accessibility even when a year is only drawn on its first row.
enum TimelineRole { YearRole = Qt::UserRole, MethodRole };

class TimelineDelegate final : public QStyledItemDelegate
{
    static QFont selectedFont(QFont font)
    {
        if (font.pixelSize() > 0) font.setPixelSize(qRound(font.pixelSize() * 1.125));
        else font.setPointSizeF(font.pointSizeF() * 1.125);
        font.setWeight(QFont::Bold);
        return font;
    }

public:
    using QStyledItemDelegate::QStyledItemDelegate;

    QSize sizeHint(const QStyleOptionViewItem &option, const QModelIndex &index) const override
    {
        // Always measure the bold selection so the axis and rows stay still.
        const QFontMetrics metrics(selectedFont(option.font));
        const int height = option.fontMetrics.height();
        return {metrics.horizontalAdvance("0000") + metrics.horizontalAdvance(index.data(MethodRole).toString())
                + height * 4, height * 2 + 4};
    }

    void paint(QPainter *p, const QStyleOptionViewItem &option, const QModelIndex &index) const override
    {
        const auto &r = option.rect;
        const int em = option.fontMetrics.height();
        const auto bold = selectedFont(option.font);
        const int yearWidth = QFontMetrics(bold).horizontalAdvance("0000") + 2;
        const int axis = r.left() + em * 2 + yearWidth;
        const int y = r.center().y();
        const bool selected = option.state & QStyle::State_Selected;
        const bool hover = option.state & QStyle::State_MouseOver;
        const auto rule = UiScale::color(QColor("#b9c3cf"));
        const auto background = UiScale::color(QColor(selected ? "#dbeaff" : hover ? "#e2e7ed" : "#f5f6f8"));
        p->save();
        if (selected || hover) {
            p->setRenderHint(QPainter::Antialiasing);
            p->setPen(Qt::NoPen);
            p->setBrush(background);
            p->drawRoundedRect(r.adjusted(5, 2, -5, -2), 4, 4);
        }
        p->setRenderHint(QPainter::Antialiasing, false);
        p->setPen(rule);
        const bool last = index.row() == index.model()->rowCount() - 1;
        p->drawLine(axis, index.row() ? r.top() : y, axis, last ? y : r.bottom());
        p->setRenderHint(QPainter::Antialiasing);
        const QPointF center(axis + 0.5, y + 0.5);
        if (selected) {
            const QColor marker(UiScale::isDark() ? "#ff787e" : "#d7333f");
            QColor halo = marker;
            halo.setAlpha(42);
            p->setPen(Qt::NoPen);
            p->setBrush(halo);
            p->drawEllipse(center, em * 0.52, em * 0.52);
            p->setBrush(marker);
            p->drawEllipse(center, em * 0.32, em * 0.32);
        } else {
            p->setPen(QPen(UiScale::color(QColor("#8798af")), 1.5));
            p->setBrush(background);
            p->drawEllipse(center, em * 0.18, em * 0.18);
        }
        p->setFont(selected ? bold : option.font);
        const QString year = index.data(YearRole).toString();
        if (index.row() == 0 || index.sibling(index.row() - 1, 0).data(YearRole).toString() != year) {
            p->setPen(UiScale::color(QColor(selected ? "#273342" : "#53667c")));
            p->drawText(QRect(r.left() + em, r.top(), yearWidth, r.height()), Qt::AlignCenter, year);
        }
        p->setPen(selected ? (UiScale::isDark() ? QColor("#ffffff") : QColor("#152a43"))
                           : UiScale::color(QColor("#273342")));
        const auto textRect = r.adjusted(axis - r.left() + em, 0, -em / 2, 0);
        p->drawText(textRect, Qt::AlignVCenter | Qt::AlignLeft,
                    p->fontMetrics().elidedText(index.data(MethodRole).toString(), Qt::ElideRight, textRect.width()));
        p->restore();
    }
};

class CitationStatus final : public QLabel
{
public:
    CitationStatus()
    {
        setAccessibleName(tr("Citation status"));
        setWordWrap(true);
        clearStatus.setSingleShot(true);
        connect(&clearStatus, &QTimer::timeout, this, &QLabel::clear);
    }

    QLabel *links(const QString &html)
    {
        auto *label = new QLabel(html);
        label->setTextFormat(Qt::RichText);
        label->setTextInteractionFlags(Qt::TextBrowserInteraction);
        label->setWordWrap(true);
        connect(label, &QLabel::linkActivated, this, [this](const QString &url) {
            if (!QDesktopServices::openUrl(QUrl(url))) {
                clearStatus.stop();
                setText(tr("Could not open the link. Right-click it to copy the address."));
            }
        });
        return label;
    }

    void copy(const QString &text, const QString &confirmation)
    {
        QApplication::clipboard()->setText(text);
        setText(confirmation);
        clearStatus.start(2500);
    }

private:
    QTimer clearStatus;
};

// Each technology keeps its own selection, scroll position and narrow-window navigator.
class ReferencePage final : public QWidget
{
public:
    ReferencePage(Track track, CitationStatus *status);
    int sidebarWidth() const;
    void applyScale(int scale, int width);

protected:
    void resizeEvent(QResizeEvent *event) override;

private:
    void updateNavigation();
    void jumpTo(int row);
    void selectRow(int row);

    QWidget *sidebar;
    QWidget *compactBar;
    QLabel *jumpLabel;
    QComboBox *navigator;
    QListView *timeline;
    QScrollArea *reader;
    QTimer *reflow;
    QList<QLabel *> headings;
    QList<QBoxLayout *> rows;
    QHBoxLayout *header;
};

ReferencePage::ReferencePage(Track track, CitationStatus *status)
{
    // A hidden tab may still have its wide sidebar until it becomes current.
    setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    auto *outer = new QVBoxLayout(this);
    outer->setContentsMargins(0, 0, 0, 0);
    outer->setSpacing(0);

    compactBar = new QWidget(this);
    auto *compact = new QHBoxLayout(compactBar);
    jumpLabel = new QLabel(tr("Research Timeline"));
    navigator = new QComboBox;
    navigator->setObjectName("referenceNavigator");
    navigator->setAccessibleName(jumpLabel->text());
    navigator->setToolTip(tr("Jump to a method by year and name."));
    navigator->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    navigator->setMinimumContentsLength(12);
    navigator->setItemDelegate(new TimelineDelegate(navigator));
    jumpLabel->setBuddy(navigator);
    compact->addWidget(jumpLabel);
    compact->addWidget(navigator, 1);
    outer->addWidget(compactBar);

    auto *body = new QHBoxLayout;
    body->setSpacing(0);
    outer->addLayout(body, 1);
    sidebar = new QWidget;
    sidebar->setObjectName("referenceSidebar");
    auto *side = new QVBoxLayout(sidebar);
    side->setContentsMargins(0, 0, 0, 0);
    side->setSpacing(0);
    header = new QHBoxLayout;
    auto *title = new QLabel(tr("Research Timeline"));
    title->setObjectName("timelineTitle");
    auto *order = new QLabel(tr("Latest first"));
    order->setToolTip(tr("Sorted by first publication date. Citations use the journal issue date."));
    header->addWidget(title);
    header->addStretch();
    header->addWidget(order);
    side->addLayout(header);
    timeline = new QListView;
    timeline->setObjectName("referenceTimeline");
    timeline->setAccessibleName(tr("Research Timeline"));
    timeline->setAccessibleDescription(order->toolTip());
    timeline->setModel(navigator->model());
    timeline->setItemDelegate(new TimelineDelegate(timeline));
    timeline->setEditTriggers(QAbstractItemView::NoEditTriggers);
    timeline->setMouseTracking(true);
    timeline->viewport()->setCursor(Qt::PointingHandCursor);
    timeline->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    timeline->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    timeline->setFrameShape(QFrame::NoFrame);
    title->setBuddy(timeline);
    side->addWidget(timeline, 1);
    body->addWidget(sidebar);

    reader = new QScrollArea;
    reader->setFrameShape(QFrame::NoFrame);
    reader->setWidgetResizable(true);
    auto *content = new QWidget;
    content->setObjectName("referenceList");
    auto *list = new QVBoxLayout(content);
    reader->setWidget(content);
    body->addWidget(reader, 1);

    // Build the timeline exclusively from published references. Keep the
    // original indices so citation and BibTeX actions stay bound to each paper.
    QVector<int> entries;
    for (int i = 0; i < int(std::size(papers)); ++i)
        if (papers[i].track == track) entries.append(i);
    std::stable_sort(entries.begin(), entries.end(), [](int a, int b) {
        return papers[a].timelineMonth > papers[b].timelineMonth;
    });

    const auto addText = [](QBoxLayout *layout, const QString &text, const QString &role) {
        auto *label = new QLabel(text);
        label->setTextFormat(Qt::PlainText);
        label->setObjectName(role);
        label->setWordWrap(true);
        label->setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard);
        layout->addWidget(label);
        return label;
    };
    for (int index : entries) {
        if (!headings.isEmpty()) {
            auto *line = new QFrame;
            line->setObjectName("divider");
            line->setFixedHeight(1);
            list->addWidget(line);
        }
        const auto &paper = papers[index];
        const QString name = tr(paper.method);
        const int year = paper.timelineMonth / 100;
        const QString caption = QString::number(year) + " · " + name;
        navigator->addItem(caption, year);
        navigator->setItemData(headings.size(), name, MethodRole);
        navigator->setItemData(headings.size(), caption, Qt::ToolTipRole);
        auto *heading = new QBoxLayout(QBoxLayout::LeftToRight);
        rows << heading;
        headings << addText(heading, caption, "method");
        addText(heading, tr(paper.keywords), "keywords")->setAccessibleName(tr("Keywords"));
        heading->setStretch(1, 1);
        list->addLayout(heading);

        addText(list, paper.title, "paperTitle");
        addText(list, paper.authorNames() + " · " + paper.publication(), "bibliography");
        QString article = paper.doi.isEmpty() ? link(tr("Journal article"), paper.url())
                                              : "DOI&nbsp; " + link(paper.doi, paper.url());
        if (!paper.doi.isEmpty() && !paper.articleUrl.isEmpty())
            article += " &nbsp;· " + link(tr("HFUT project history"), paper.articleUrl);
        list->addWidget(status->links(article));

        auto *tools = new QBoxLayout(QBoxLayout::LeftToRight);
        rows << tools;
        QStringList sources;
        for (const auto &source : paper.sources) {
            const auto url = source.path.startsWith("https://") ? source.path : publishedSource + source.path;
            sources << link(tr(source.label), url);
        }
        if (!sources.isEmpty()) {
            auto *code = status->links(tr("Source code").toHtmlEscaped() + "&nbsp;&nbsp; "
                                       + sources.join(" &nbsp;·&nbsp; "));
            code->setObjectName("sourceLinks");
            tools->addWidget(code, 1);
        }
        auto *actions = new QHBoxLayout;
        actions->addStretch();
        tools->addLayout(actions);
        list->addLayout(tools);
        const auto copyButton = [&](const QString &label, const QString &id, const QString &hint,
                                    const QString &text, const QString &confirmation) {
            auto *button = new QPushButton(label);
            button->setObjectName(id + QString::number(index));
            button->setAccessibleName(label + " — " + caption);
            button->setToolTip(hint);
            button->setAutoDefault(false);
            connect(button, &QPushButton::clicked, status, [status, text, confirmation] {
                status->copy(text, confirmation);
            });
            actions->addWidget(button);
        };
        copyButton(tr("Copy citation"), "copyCitation", tr("Copy the formatted reference as plain text."),
                   paper.citation(), tr("Citation copied."));
        copyButton(tr("Copy BibTeX"), "copyBibTeX", tr("Copy this paper's BibTeX entry for a .bib file."),
                   paper.bibTeX(), tr("BibTeX copied."));
    }
    list->addStretch();

    // Wrapping changes all subsequent positions. Wait for the new geometry
    // before restoring the user's place in the list.
    reflow = new QTimer(this);
    reflow->setSingleShot(true);
    connect(reflow, &QTimer::timeout, this, [this] { jumpTo(navigator->currentIndex()); });
    // The scrollbar may clamp its value before the dialog gets resizeEvent.
    connect(reader->verticalScrollBar(), &QScrollBar::rangeChanged, reflow, qOverload<>(&QTimer::start));
    connect(navigator, qOverload<int>(&QComboBox::activated), this, &ReferencePage::jumpTo);
    connect(timeline->selectionModel(), &QItemSelectionModel::currentChanged, this, [this](const QModelIndex &index) {
        if (index.row() != navigator->currentIndex()) jumpTo(index.row());
    });
    connect(reader->verticalScrollBar(), &QScrollBar::valueChanged, this, [this, list](int top) {
        if (reflow->isActive()) return;
        int row = 0;
        while (row + 1 < headings.size() && headings[row + 1]->y() <= top + list->contentsMargins().top())
            ++row;
        if (top && top == reader->verticalScrollBar()->maximum()) row = headings.size() - 1;
        if (row != navigator->currentIndex()) selectRow(row);
    });
    selectRow(0);
}

int ReferencePage::sidebarWidth() const
{
    timeline->ensurePolished();
    return timeline->sizeHintForColumn(0) + timeline->style()->pixelMetric(QStyle::PM_ScrollBarExtent);
}

void ReferencePage::applyScale(int scale, int width)
{
    const auto px = [scale](int n) { return UiScale::px(n, scale); };
    compactBar->layout()->setContentsMargins(px(16), px(9), px(16), px(9));
    header->setContentsMargins(px(16), px(16), px(16), px(12));
    auto *list = reader->widget()->layout();
    list->setContentsMargins(px(24), px(18), px(24), px(18));
    list->setSpacing(px(8));
    sidebar->setFixedWidth(width);
    updateNavigation();
}

void ReferencePage::selectRow(int row)
{
    navigator->setCurrentIndex(row);
    const QModelIndex item = timeline->model()->index(row, 0);
    timeline->setCurrentIndex(item);
    timeline->scrollTo(item);
}

void ReferencePage::jumpTo(int row)
{
    if (auto *heading = headings.value(row)) {
        reader->verticalScrollBar()->setValue(heading->y() - reader->widget()->layout()->contentsMargins().top());
        // Several entries can share the last viewport. Keep the chosen one selected.
        selectRow(row);
    }
}

void ReferencePage::updateNavigation()
{
    reflow->start(0);
    const int em = font().pixelSize();
    const bool wide = width() >= sidebar->width() + 36 * em;
    sidebar->setVisible(wide);
    compactBar->setVisible(!wide);
    jumpLabel->setVisible(width() >= 32 * em);
    const int available = width() - (wide ? sidebar->width() : 0);
    const bool narrow = available < 40 * em;
    for (auto *heading : headings)
        heading->setWordWrap(narrow);
    for (auto *row : rows)
        row->setDirection(narrow ? QBoxLayout::TopToBottom : QBoxLayout::LeftToRight);
}

void ReferencePage::resizeEvent(QResizeEvent *event)
{
    QWidget::resizeEvent(event);
    updateNavigation();
}
} // namespace

AlgorithmReferencesDialog::AlgorithmReferencesDialog(QWidget *parent, Track initialTrack) : QDialog(parent)
{
    setWindowTitle(tr("Research Timeline"));
    setObjectName("algorithmReferencesDialog");
    auto *outer = new QVBoxLayout(this);
    outer->setContentsMargins(0, 0, 0, 0);
    outer->setSpacing(0);
    auto *status = new CitationStatus;
    auto *tracks = new QTabWidget;
    tracks->setObjectName("referenceTracks");
    tracks->setDocumentMode(true);
    tracks->tabBar()->setExpanding(false);
    tracks->tabBar()->setDrawBase(false);
    auto *qca = new ReferencePage(Track::QCA, status);
    auto *molecular = new ReferencePage(Track::Molecular, status);
    tracks->addTab(qca, "QCA");
    tracks->addTab(molecular, tr("Molecular FCN"));
    tracks->setCurrentWidget(initialTrack == Track::Molecular ? molecular : qca);
    outer->addWidget(tracks, 1);

    auto *footer = new QHBoxLayout;
    auto *github = status->links(link(tr("iFCN on GitHub"), repository));
    github->setWordWrap(false);
    footer->addWidget(github);
    footer->addWidget(status, 1, Qt::AlignCenter);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    footer->addWidget(buttons);
    outer->addLayout(footer);
    UiScale::installZoomShortcuts(this);
    UiScale::onChanged(this, [this, qca, molecular, footer] {
        const int scale = parentWidget() ? UiScale::workspacePercent(parentWidget()->window()->size()) : UiScale::percent();
        const auto px = [scale](int n) { return UiScale::px(n, scale); };
        footer->setContentsMargins(px(16), px(9), px(16), px(9));
        setFont(UiScale::uiFont(scale));
        setStyleSheet(UiScale::style(QStringLiteral(
            "QTabBar { font-size: 14px; font-weight: 600; }"
            "QTabBar::tab { padding: 9px 24px; border: none; border-bottom: 2px solid transparent; }"
            "QTabBar::tab:selected { color: @activeInk; background: @tabActive; border-bottom-color: @accent; }"
            "QWidget#referenceList { background: #ffffff; }"
            "QWidget#referenceSidebar { background: #f5f6f8; border-right: 1px solid #e2e7ed; }"
            "QListView#referenceTimeline { background: #f5f6f8; border: none; font-size: 14px; }"
            "QComboBox, QPushButton { font-size: @uiFont; }"
            "QLabel { font-size: @uiFont; background: transparent; color: #53667c; }"
            "QLabel#timelineTitle { color: #202c38; font-size: 16px; font-weight: 600; }"
            "QLabel#method { color: @activeInk; font-size: 14px; font-weight: 600; }"
            "QLabel#keywords, QLabel#sourceLinks { font-size: 12px; }"
            "QLabel#paperTitle { color: #202c38; font-size: 16px; font-weight: 600; }"
            "QLabel#bibliography { color: #34445a; font-size: 14px; }"
            "QFrame#divider { background: #e2e7ed; }"
            "QPushButton { min-height: 21px; padding: 2px 9px; }"), scale));
        const int width = qMax(qca->sidebarWidth(), molecular->sidebarWidth());
        qca->applyScale(scale, width);
        molecular->applyScale(scale, width);
    });
    resize(UiScale::windowSize(this, {1180, 780}));
}
