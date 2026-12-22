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

void checkReferences(QDialog *dialog)
{
    assert(dialog->windowTitle() == "Research Timeline");
    const auto links = checkLinks(dialog);
    for (const auto *label : dialog->findChildren<QLabel *>())
        assert(!label->text().contains("2DDWave-LGD"));
    for (const auto &url : links)
        assert(!url.endsWith("/test_normal_graph_draw.py"));
    const QStringList dois = {"10.1109/TCSI.2022.3197450", "10.1109/TCSI.2025.3599115", "10.1002/cta.70724",
                              "10.1080/00207217.2026.2630811", "10.1049/el.2019.1861",
                              "10.1109/TNANO.2003.820815", "10.1109/TCAD.2018.2789782", "10.1063/1.1421217",
                              "10.1109/TCSII.2020.3039532"};
    auto *jump = dialog->findChild<QComboBox *>("referenceNavigator");
    const QStringList methods = {"2026 · Sequential circuits", "2026 · Cell-level mapping",
        "2025 · iFCN", "2022 · Heuristic (GA+A*)", "2022 · SCERPA DB17", "2021 · Spars",
        "2021 · Clocked SCERPA", "2019 · Simulation framework", "2019 · SCERPA",
        "2019 · Simulation object model", "2018 · Energy analysis",
        "2004 · QCA simulation", "2002 · Energy dissipation model"};
    assert(jump && jump->count() == methods.size());
    auto *timeline = dialog->findChild<QListView *>("referenceTimeline");
    auto *reader = dialog->findChild<QScrollArea *>();
    assert(timeline && reader && timeline->model() == jump->model());
    assert(timeline->accessibleName() == dialog->windowTitle());
    const auto headings = dialog->findChildren<QLabel *>("method");
    assert(headings.size() == methods.size());
    for (int i = 0; i < methods.size(); ++i) {
        assert(jump->itemText(i) == methods[i]);
        assert(headings[i]->text() == jump->itemText(i));
        if (i) assert(headings[i]->y() > headings[i-1]->y());
    }
    dialog->resize(1020, 660);
    QApplication::processEvents();
    assert(timeline->isVisible() && !jump->isVisible());
    assert(timeline->currentIndex().row() == 0 && reader->verticalScrollBar()->value() == 0);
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
    reader->verticalScrollBar()->setValue(headings[6]->y() - reader->widget()->layout()->contentsMargins().top());
    checkAnchor(6);
    dialog->resize(425, 530);
    checkAnchor(6);
    assert(!timeline->isVisible() && jump->isVisible());
    const int penultimate = methods.size() - 2;
    jump->setCurrentIndex(penultimate);
    jump->activated(penultimate);
    checkAnchor(penultimate);
    dialog->resize(1020, 660);
    checkAnchor(penultimate);
    reader->verticalScrollBar()->setValue(0);
    checkAnchor(0);
    reader->verticalScrollBar()->setValue(reader->verticalScrollBar()->maximum());
    checkAnchor(methods.size() - 1);
    reader->verticalScrollBar()->setValue(0);
    checkAnchor(0);
    assert(dialog->findChildren<QLabel *>("keywords").size() == methods.size());
    const auto contributions = dialog->findChildren<QLabel *>("contribution");
    const auto authors = dialog->findChildren<QLabel *>("authors");
    assert(contributions.size() == methods.size());
    assert(authors.size() == methods.size());
    assert(authors[0]->text().startsWith("Yangshuai Li, Hao Xiao"));
    assert(authors[1]->text().startsWith("Xiansheng Tong, Yangshuai Li"));
    assert(authors[0]->y() > headings[0]->y() && authors[0]->y() < contributions[0]->y());
    for (const auto *label : dialog->findChildren<QLabel *>())
        assert(!label->text().contains("TCAS-I") && !label->text().contains("IJCTA"));
    for (int i = 0; i < dois.size(); ++i) {
        assert(links.contains("https://doi.org/" + dois[i]));
        const auto citation = copyText(dialog, QString("copyCitation%1").arg(i));
        assert(citation.contains(dois[i]) && !citation.startsWith('@'));
        const auto bib = copyText(dialog, QString("copyBibTeX%1").arg(i));
        assert(bib.startsWith("@article{", Qt::CaseInsensitive) && bib.endsWith('}'));
        assert(bib.contains(dois[i]) && bib.contains("title") && bib.contains("journal"));
        if (i == 1) {
            assert(citation.contains("vol. 73, no. 2, pp. 1196–1208, Feb. 2026"));
            assert(bib.contains("year = {2026}") && bib.contains("volume = {73}"));
            assert(bib.contains("number = {2}") && bib.contains("pages = {1196--1208}"));
            assert(!bib.contains("early access", Qt::CaseInsensitive));
        }
        if (i == 3) assert(citation.startsWith("Xiansheng Tong") && bib.contains("1492--1517"));
        if (i == 4) assert(citation.startsWith("Fei Peng") && bib.contains("1286--1288"));
        if (i == 6) assert(bib.contains("Sill Torres, Frank"));
        if (i == 7) assert(citation.startsWith("John Timler and Craig S. Lent"));
        if (i == 8) assert(citation.contains("Spars") && bib.contains("1233--1237"));
    }
    assert(links.contains("https://github.com/vlsi-nanocomputing/SCERPA"));
    for (int n : {10, 11}) {
        const QString doi = n == 10 ? "10.1109/TCAD.2019.2960360" : "10.1109/TVLSI.2020.3045198";
        assert(links.contains("https://doi.org/" + doi));
        const auto bib = copyText(dialog, QString("copyBibTeX%1").arg(n));
        assert(bib.contains(doi) && bib.contains(n == 10 ? "2749--2760" : "558--567"));
        const auto citation = copyText(dialog, QString("copyCitation%1").arg(n));
        assert(citation.startsWith("Yuri Ardesi") && citation.contains("SCERPA") && citation.contains(doi));
    }
    assert(links.contains("https://doi.org/10.3390/electronics11020276"));
    assert(copyText(dialog, "copyBibTeX12").contains("10.3390/electronics11020276"));
    assert(copyText(dialog, "copyCitation12").contains("Art. no. 276"));
    const auto article = copyText(dialog, "copyBibTeX9");
    assert(article.contains("url = {https://mc.spacejournal.cn/") && !article.contains("doi ="));
    assert(copyText(dialog, "copyCitation9").startsWith("Zhen-jie Xiao"));
    for (const auto *label : dialog->findChildren<QLabel *>())
        assert(!label->text().contains("early access", Qt::CaseInsensitive));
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
    auto *editor = qobject_cast<QStackedWidget *>(window.centralWidget())->currentWidget();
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
}

#include "AlgorithmReferencesUiUnitTest.moc"
