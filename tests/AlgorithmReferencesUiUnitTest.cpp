#include "ui/mainwindow/TabbedMainWindow.h"

#include <QAbstractButton>
#include <QAction>
#include <QApplication>
#include <QClipboard>
#include <QComboBox>
#include <QDesktopServices>
#include <QDialog>
#include <QLabel>
#include <QLayout>
#include <QListView>
#include <QMenu>
#include <QMenuBar>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QSet>
#include <QTabWidget>
#include <QTemporaryDir>
#include <QTextBlock>
#include <QTextDocument>
#include <QTimer>
#include <QUrl>
#include <QUrlQuery>
#include <cassert>

class LinkReceiver final : public QObject
{
    Q_OBJECT
public:
    QUrl opened;
public slots:
    void capture(const QUrl &url) { opened = url; }
};

namespace {
QSet<QString> checkLinks(QDialog *dialog)
{
    LinkReceiver receiver;
    QDesktopServices::setUrlHandler("https", &receiver, "capture");
    QSet<QString> links;
    for (auto *label : dialog->findChildren<QLabel *>()) {
        if (!label->isVisible() || !label->isEnabled() ||
            !label->textInteractionFlags().testFlag(Qt::LinksAccessibleByMouse)) continue;
        QTextDocument doc;
        doc.setHtml(label->text());
        for (auto block = doc.begin(); block.isValid(); block = block.next()) {
            for (auto it = block.begin(); !it.atEnd(); ++it) {
                const auto href = it.fragment().charFormat().anchorHref();
                if (href.isEmpty()) continue;
                assert(href.startsWith("https://"));
                receiver.opened.clear();
                label->linkActivated(href);
                assert(receiver.opened == QUrl(href));
                links.insert(href);
            }
        }
    }
    QDesktopServices::unsetUrlHandler("https");
    return links;
}

QString copyText(QDialog *dialog, const QString &name)
{
    auto *button = dialog->findChild<QAbstractButton *>(name);
    assert(button && button->isVisible() && button->isEnabled());
    QApplication::clipboard()->clear();
    button->click();
    return QApplication::clipboard()->text().trimmed();
}

struct ExpectedPaper {
    int id;
    QString caption;
    QString doi;
};

QSet<QString> checkTrack(QDialog *dialog, QWidget *page, const QList<ExpectedPaper> &papers)
{
    dialog->resize(1020, 660);
    QApplication::processEvents();
    auto *jump = page->findChild<QComboBox *>("referenceNavigator");
    auto *timeline = page->findChild<QListView *>("referenceTimeline");
    auto *reader = page->findChild<QScrollArea *>();
    assert(jump && jump->count() == papers.size());
    assert(timeline && reader && timeline->model() == jump->model());
    assert(!timeline->accessibleName().isEmpty());
    assert(timeline->isVisible() && !jump->isVisible());
    assert(timeline->currentIndex().row() == 0 && reader->verticalScrollBar()->value() == 0);
    const auto headings = page->findChildren<QLabel *>("method");
    const auto titles = page->findChildren<QLabel *>("paperTitle");
    const auto references = page->findChildren<QLabel *>("bibliography");
    const auto keywords = page->findChildren<QLabel *>("keywords");
    assert(headings.size() == papers.size() && titles.size() == papers.size());
    assert(references.size() == papers.size() && !page->findChild<QLabel *>("authors"));
    assert(keywords.size() == papers.size() && !page->findChild<QLabel *>("contribution"));
    const auto headingY = [&](int row) { return headings[row]->mapTo(reader->widget(), QPoint()).y(); };
    for (int i = 0; i < papers.size(); ++i) {
        assert(jump->itemText(i) == papers[i].caption);
        assert(headings[i]->text() == papers[i].caption);
        if (i) assert(headingY(i) > headingY(i - 1));
        for (auto *label : {titles[i], references[i], keywords[i]})
            assert(label->isVisible() && !label->text().trimmed().isEmpty());
        assert(references[i]->textFormat() == Qt::PlainText);
        assert(!keywords[i]->text().contains('\n') && keywords[i]->text().count(" · ") <= 1);
    }
    const auto checkAnchor = [&](int row) {
        QApplication::processEvents();
        assert(timeline->currentIndex().row() == row && jump->currentIndex() == row);
        const int y = headings[row]->mapTo(reader->viewport(), QPoint()).y();
        assert(y >= 0 && y + headings[row]->height() <= reader->viewport()->height());
        assert(reader->horizontalScrollBar()->maximum() == 0);
    };
    const auto firstRow = timeline->visualRect(timeline->model()->index(0, 0));
    timeline->setCurrentIndex(timeline->model()->index(2, 0));
    checkAnchor(2);
    assert(timeline->visualRect(timeline->model()->index(0, 0)) == firstRow);
    if (papers.size() > 4) {
        reader->verticalScrollBar()->setValue(headingY(4) - reader->widget()->layout()->contentsMargins().top());
        checkAnchor(4);
    }
    dialog->resize(425, 530);
    checkAnchor(papers.size() > 4 ? 4 : 2);
    assert(!timeline->isVisible() && jump->isVisible());
    const int penultimate = papers.size() - 2;
    jump->setCurrentIndex(penultimate);
    jump->activated(penultimate);
    checkAnchor(penultimate);
    // Leave enough content to scroll even in the three-paper molecular track.
    dialog->resize(1020, 460);
    checkAnchor(penultimate);
    assert(reader->verticalScrollBar()->maximum() > 0);
    reader->verticalScrollBar()->setValue(0);
    checkAnchor(0);
    reader->verticalScrollBar()->setValue(reader->verticalScrollBar()->maximum());
    checkAnchor(papers.size() - 1);

    const auto links = checkLinks(dialog);
    for (int row = 0; row < papers.size(); ++row) {
        const auto &paper = papers[row];
        const auto citation = copyText(dialog, QString("copyCitation%1").arg(paper.id));
        const auto bib = copyText(dialog, QString("copyBibTeX%1").arg(paper.id));
        const auto fields = references[row]->text().split(" · ");
        assert(fields.size() == 2 && !fields[0].isEmpty() && !fields[1].isEmpty());
        assert(citation.startsWith(QString("%1, “%2,” %3. ").arg(fields[0], titles[row]->text(), fields[1])));
        assert(bib.startsWith("@article{", Qt::CaseInsensitive) && bib.endsWith('}'));
        assert(bib.contains(titles[row]->text()) && bib.contains("journal") && bib.contains("author"));
        if (paper.doi.isEmpty()) {
            assert(bib.contains("url = {https://mc.spacejournal.cn/") && !bib.contains("doi ="));
            assert(citation.startsWith("Zhen-jie Xiao") && citation.contains("https://mc.spacejournal.cn/"));
        } else {
            assert(links.contains("https://doi.org/" + paper.doi));
            assert(citation.contains(paper.doi) && bib.contains(paper.doi));
        }
        if (paper.id == 1) {
            assert(citation.contains("vol. 73, no. 2, pp. 1196–1208, Feb. 2026"));
            assert(bib.contains("year = {2026}") && bib.contains("volume = {73}"));
            assert(bib.contains("number = {2}") && bib.contains("pages = {1196--1208}"));
            assert(!bib.contains("early access", Qt::CaseInsensitive));
        }
        if (paper.id == 2) assert(fields[0].startsWith("Yangshuai Li, Hao Xiao"));
        if (paper.id == 3) assert(fields[0].startsWith("Xiansheng Tong, Yangshuai Li") && bib.contains("1492--1517"));
        if (paper.id == 4) assert(citation.startsWith("Fei Peng") && bib.contains("1286--1288"));
        if (paper.id == 6) assert(bib.contains("Sill Torres, Frank"));
        if (paper.id == 7) assert(citation.startsWith("John Timler and Craig S. Lent"));
        if (paper.id == 8) assert(citation.contains("Spars") && bib.contains("1233--1237"));
        if (paper.id == 10 || paper.id == 11) {
            assert(bib.contains(paper.id == 10 ? "2749--2760" : "558--567"));
            assert(citation.startsWith("Yuri Ardesi") && citation.contains("SCERPA"));
        }
        if (paper.id == 12) assert(citation.contains("Art. no. 276"));
    }
    return links;
}

void checkReferences(QDialog *dialog)
{
    assert(dialog->windowTitle() == "Research Timeline");
    auto *tracks = dialog->findChild<QTabWidget *>("referenceTracks");
    assert(tracks && tracks->count() == 2 && tracks->currentIndex() == 0);
    assert(tracks->tabText(0) == "QCA" && tracks->tabText(1) == "Molecular FCN");
    auto links = checkTrack(dialog, tracks->currentWidget(), {
        {2, "2026 · Sequential circuits", "10.1002/cta.70724"},
        {3, "2026 · Cell-level mapping", "10.1080/00207217.2026.2630811"},
        {1, "2025 · iFCN", "10.1109/TCSI.2025.3599115"},
        {0, "2022 · Heuristic (GA+A*)", "10.1109/TCSI.2022.3197450"},
        {8, "2021 · Spars", "10.1109/TCSII.2020.3039532"},
        {9, "2019 · Simulation framework", {}},
        {4, "2019 · Simulation object model", "10.1049/el.2019.1861"},
        {6, "2018 · Energy analysis", "10.1109/TCAD.2018.2789782"},
        {5, "2004 · QCA simulation", "10.1109/TNANO.2003.820815"},
        {7, "2002 · Energy dissipation model", "10.1063/1.1421217"},
    });
    assert(!links.contains("https://github.com/vlsi-nanocomputing/SCERPA"));
    tracks->setCurrentIndex(1);
    const auto molecular = checkTrack(dialog, tracks->currentWidget(), {
        {12, "2022 · SCERPA DB17", "10.3390/electronics11020276"},
        {11, "2021 · Clocked SCERPA", "10.1109/TVLSI.2020.3045198"},
        {10, "2019 · SCERPA", "10.1109/TCAD.2019.2960360"},
    });
    assert(molecular.contains("https://github.com/vlsi-nanocomputing/SCERPA"));
    links.unite(molecular);
    // Each timeline keeps its own position after visiting the other technology.
    for (int index : {0, 1}) {
        tracks->setCurrentIndex(index);
        QApplication::processEvents();
        auto *jump = tracks->currentWidget()->findChild<QComboBox *>("referenceNavigator");
        assert(jump->currentIndex() == jump->count() - 1);
    }
    for (const auto *label : dialog->findChildren<QLabel *>()) {
        assert(!label->text().contains("2DDWave-LGD"));
        assert(!label->text().contains("TCAS-I") && !label->text().contains("IJCTA"));
        assert(!label->text().contains("early access", Qt::CaseInsensitive));
    }
    for (const auto &url : links)
        assert(!url.endsWith("/test_normal_graph_draw.py"));
    const QString repo = "https://github.com/li-yangshuai/iFCN";
    assert(links.contains(repo));
    for (const QString file : {"genetic.cpp", "astar.cpp", "irregularLayout.cpp", "GateLevelMapping.cpp",
                               "ifcn_paper_cyclic_pnr.cpp", "globalPhaseSolver.cpp", "mapping.cpp",
                               "Model.hpp", "Simulation.hpp", "AcceleratedBistable.hpp", "AcceleratedCoherence.hpp",
                               "EnergyAnalysis.hpp"}) {
        bool found = false;
        for (const auto &url : links)
            if (url.startsWith(repo + "/blob/") && url.endsWith("/" + file)) found = true;
        assert(found);
    }
}

void checkMolecularDefault(QWidget *page)
{
    auto *action = page->findChild<QAction *>("algorithmReferences");
    assert(action && action->isEnabled());
    bool opened = false;
    QTimer::singleShot(0, [&] {
        auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
        assert(dialog && dialog->objectName() == "algorithmReferencesDialog");
        auto *tracks = dialog->findChild<QTabWidget *>("referenceTracks");
        assert(tracks && tracks->currentIndex() == 1);
        opened = true;
        dialog->reject();
    });
    action->trigger();
    assert(opened);
}

void checkContactUs(QAction *action)
{
    LinkReceiver receiver;
    QDesktopServices::setUrlHandler("https", &receiver, "capture");
    QDesktopServices::setUrlHandler("mailto", &receiver, "capture");
    bool opened = false;
    QTimer::singleShot(0, [&] {
        auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
        assert(dialog && dialog->objectName() == "contactUsDialog" && dialog->isVisible());
        assert(receiver.opened.isEmpty());
        const QString issues = "https://github.com/li-yangshuai/iFCN/issues";
        const auto checkDraft = [&](const QString &name, const QString &prefix) {
            auto *button = dialog->findChild<QPushButton *>(name);
            assert(button && button->isVisible() && button->isEnabled());
            receiver.opened.clear();
            button->click();
            assert(dialog->isVisible());
            assert(receiver.opened.adjusted(QUrl::RemoveQuery) == QUrl(issues + "/new"));
            const QUrlQuery query(receiver.opened);
            assert(query.queryItemValue("title", QUrl::FullyDecoded).startsWith(prefix));
            const auto body = query.queryItemValue("body", QUrl::FullyDecoded);
            assert(body.contains("iFCN") && body.contains(QApplication::applicationVersion()));
        };
        checkDraft("reportBug", "[Bug]");
        checkDraft("suggestFeature", "[Suggestion]");

        auto *browse = dialog->findChild<QAbstractButton *>("browseIssues");
        assert(browse && browse->isVisible() && browse->isEnabled());
        browse->click();
        assert(receiver.opened == QUrl(issues) && dialog->isVisible());
        receiver.opened.clear();
        assert(copyText(dialog, "copyIssuesLink") == issues && receiver.opened.isEmpty());
        const QString email = "2023010123@mail.hfut.edu.cn";
        assert(copyText(dialog, "copyEmail") == email && receiver.opened.isEmpty());
        auto *writeEmail = dialog->findChild<QPushButton *>("emailFeedback");
        assert(writeEmail && writeEmail->isVisible() && writeEmail->isFlat());
        assert(writeEmail->text() == email && !writeEmail->font().bold());
        assert(writeEmail->font().pixelSize() <= dialog->font().pixelSize());
        writeEmail->click();
        assert(receiver.opened.scheme() == "mailto" && receiver.opened.path() == email);
        assert(!QUrlQuery(receiver.opened).hasQueryItem("body"));
        opened = true;
        dialog->reject();
    });
    action->trigger();
    QDesktopServices::unsetUrlHandler("https");
    QDesktopServices::unsetUrlHandler("mailto");
    assert(opened);
}
}

int main(int argc, char **argv)
{
    QTemporaryDir dir;
    assert(dir.isValid());
    qputenv("IFCN_NONINTERACTIVE", "1");
    qputenv("XDG_CONFIG_HOME", dir.path().toUtf8());
    QApplication app(argc, argv);
    app.setApplicationName("iFCN-references-test");
    app.setApplicationVersion("9.8.7-test");
    TabbedMainWindow window(TabbedMainWindow::InitialPage::FCN);
    window.show();
    QApplication::processEvents();
    auto *pages = qobject_cast<QStackedWidget *>(window.centralWidget());
    auto *editor = pages->currentWidget();
    auto *help = editor->findChild<QMenu *>("helpMenu");
    auto *action = editor->findChild<QAction *>("algorithmReferences");
    assert(help && help->title().remove('&') == "Help");
    assert(window.menuBar()->actions().contains(help->menuAction()));
    assert(action && help->actions().contains(action) && action->isEnabled() && action->isVisible());
    assert(action->text() == "Research Timeline…");
    bool opened = false;
    QTimer::singleShot(0, [&] {
        auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
        assert(dialog && dialog->objectName() == "algorithmReferencesDialog");
        checkReferences(dialog);
        opened = true;
        dialog->reject();
    });
    action->trigger();
    assert(opened);
    auto *contact = editor->findChild<QAction *>("contactUs");
    assert(contact && help->actions().contains(contact) && contact->text() == "Contact Us…");
    assert(contact->isVisible() && contact->isEnabled());
    checkContactUs(contact);
    window.openMolecularTab();
    checkMolecularDefault(pages->currentWidget());
    window.openArray32Tab();
    checkMolecularDefault(pages->currentWidget());
}

#include "AlgorithmReferencesUiUnitTest.moc"
