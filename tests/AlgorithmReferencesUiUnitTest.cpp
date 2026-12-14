#include "ui/mainwindow/TabbedMainWindow.h"

#include <QAbstractButton>
#include <QAction>
#include <QApplication>
#include <QClipboard>
#include <QDesktopServices>
#include <QDialog>
#include <QLabel>
#include <QMenu>
#include <QSet>
#include <QTemporaryDir>
#include <QTextBlock>
#include <QTextDocument>
#include <QTimer>
#include <QUrl>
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
    const auto links = checkLinks(dialog);
    bool hasLgdGuide = false;
    for (const auto *label : dialog->findChildren<QLabel *>())
        if (label->text().contains("2DDWave-LGD Max") && label->text().contains("Input sync"))
            hasLgdGuide = true;
    assert(hasLgdGuide);
    const QStringList dois = {"10.1109/TCSI.2022.3197450", "10.1109/TCSI.2025.3599115", "10.1002/cta.70724"};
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
    }
    for (const auto *label : dialog->findChildren<QLabel *>())
        assert(!label->text().contains("early access", Qt::CaseInsensitive));
    const QString repo = "https://github.com/li-yangshuai/iFCN";
    assert(links.contains(repo));
    for (const QString file : {"genetic.cpp", "astar.cpp", "irregularLayout.cpp", "GateLevelMapping.cpp",
                               "ifcn_paper_cyclic_pnr.cpp", "globalPhaseSolver.cpp"}) {
        bool found = false;
        for (const auto &url : links)
            if (url.startsWith(repo + "/blob/") && url.endsWith("/" + file)) found = true;
        assert(found);
    }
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
    TabbedMainWindow window;
    window.show();
    QApplication::processEvents();
    auto *editor = window.findChild<QTabWidget *>()->currentWidget();
    auto *help = editor->findChild<QMenu *>("helpMenu");
    auto *action = editor->findChild<QAction *>("algorithmReferences");
    assert(help && help->title().remove('&') == "Help");
    assert(action && help->actions().contains(action) && action->isEnabled() && action->isVisible());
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
}

#include "AlgorithmReferencesUiUnitTest.moc"
