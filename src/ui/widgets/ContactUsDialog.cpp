#include "ContactUsDialog.h"
#include "ui/UiScale.h"

#include <QApplication>
#include <QClipboard>
#include <QDesktopServices>
#include <QLabel>
#include <QPushButton>
#include <QUrlQuery>
#include <QVBoxLayout>

namespace {
const QString email = QStringLiteral("2023010123@mail.hfut.edu.cn");
const QString issues = QStringLiteral("https://github.com/li-yangshuai/iFCN/issues");

QUrl draft(const QString &title, const QString &body)
{
    QUrl url(issues + "/new");
    QUrlQuery query;
    query.addQueryItem("title", title);
    query.addQueryItem("body", body + "\n\n---\niFCN " + QCoreApplication::applicationVersion());
    url.setQuery(query);
    return url;
}
}

ContactUsDialog::ContactUsDialog(QWidget *parent) : QDialog(parent)
{
    setWindowTitle(tr("Contact Us"));
    setObjectName("contactUsDialog");
    auto *layout = new QVBoxLayout(this);
    auto *header = new QHBoxLayout;
    auto *logo = new QLabel(this);
    header->addWidget(logo);
    auto *title = new QLabel("iFCN " + QCoreApplication::applicationVersion() + "  ·  " + tr("Contact Us"), this);
    title->setObjectName("contactTitle");
    header->addWidget(title, 1);
    layout->addLayout(header);
    auto *author = new QLabel(tr("Email suggestions to Yangshuai Li"), this);
    author->setWordWrap(true);
    layout->addWidget(author);
    auto *emailRow = new QHBoxLayout;
    auto *writeEmail = new QPushButton(email, this);
    writeEmail->setObjectName("emailFeedback");
    writeEmail->setToolTip(tr("Open a draft in your email application."));
    auto *copyEmail = new QPushButton(tr("Copy email"), this);
    copyEmail->setObjectName("copyEmail");
    emailRow->addWidget(writeEmail, 1);
    emailRow->addWidget(copyEmail);
    layout->addLayout(emailRow);

    auto *notice = new QLabel(tr("Review your draft on GitHub before submitting. Published issues are public. Leave out private designs and logs."), this);
    notice->setWordWrap(true);
    layout->addWidget(notice);

    auto *templates = new QHBoxLayout;
    auto *bug = new QPushButton(tr("Report a Bug"), this);
    bug->setObjectName("reportBug");
    bug->setToolTip(tr("Open a bug report draft on GitHub with fields for steps and results."));
    auto *suggestion = new QPushButton(tr("Suggest a Feature"), this);
    suggestion->setObjectName("suggestFeature");
    suggestion->setToolTip(tr("Open a feature request draft on GitHub."));
    templates->addWidget(bug, 1);
    templates->addWidget(suggestion, 1);
    layout->addLayout(templates);

    auto *status = new QLabel(this);
    status->setWordWrap(true);
    status->hide();
    layout->addWidget(status);
    auto *footer = new QHBoxLayout;
    auto *browse = new QPushButton(tr("Browse Issues"), this);
    browse->setObjectName("browseIssues");
    browse->setToolTip(tr("Check GitHub for existing bug reports and feature requests."));
    auto *copy = new QPushButton(tr("Copy Issues Link"), this);
    copy->setObjectName("copyIssuesLink");
    copy->setToolTip(issues);
    auto *close = new QPushButton(tr("Close"), this);
    footer->addWidget(browse);
    footer->addWidget(copy);
    footer->addStretch();
    footer->addWidget(close);
    layout->addLayout(footer);

    connect(writeEmail, &QPushButton::clicked, this, [status] {
        status->hide();
        QUrl mail;
        mail.setScheme("mailto");
        mail.setPath(email);
        QUrlQuery query;
        query.addQueryItem("subject", tr("iFCN feedback"));
        mail.setQuery(query);
        if (!QDesktopServices::openUrl(mail)) {
            status->setText(tr("Could not open your email application. Copy the address to contact the author."));
            status->show();
        }
    });
    connect(copyEmail, &QPushButton::clicked, this, [status] {
        QApplication::clipboard()->setText(email);
        status->setText(tr("Email address copied."));
        status->show();
    });
    const auto open = [status](const QUrl &url) {
        status->hide();
        if (!QDesktopServices::openUrl(url)) {
            status->setText(tr("Could not open a browser. Select Copy Issues Link and paste the address into your browser."));
            status->show();
        }
    };
    connect(bug, &QPushButton::clicked, this, [open] {
        open(draft("[Bug] ", tr("### Steps to reproduce\n1. \n\n### Expected behavior\n\n### Actual behavior\n\n### Operating system")));
    });
    connect(suggestion, &QPushButton::clicked, this, [open] {
        open(draft("[Suggestion] ", tr("### What would you like to change?\n\n### How would this help?")));
    });
    connect(browse, &QPushButton::clicked, this, [open] { open(QUrl(issues)); });
    connect(copy, &QPushButton::clicked, this, [status] {
        QApplication::clipboard()->setText(issues);
        status->setText(tr("GitHub Issues link copied."));
        status->show();
    });
    connect(close, &QPushButton::clicked, this, &QDialog::reject);

    UiScale::installZoomShortcuts(this);
    UiScale::onChanged(this, [this, layout, logo] {
        const int scale = parentWidget() ? UiScale::workspacePercent(parentWidget()->window()->size()) : UiScale::percent();
        const int margin = UiScale::px(18, scale);
        layout->setContentsMargins(margin, margin, margin, margin);
        layout->setSpacing(UiScale::px(14, scale));
        const int edge = UiScale::px(24, scale);
        logo->setPixmap(QIcon(":/icons/ifcn-small.png").pixmap(edge, edge));
        setFont(UiScale::uiFont(scale));
        setStyleSheet(UiScale::style(QStringLiteral(
            "QLabel, QPushButton { font-size: @uiFont; }"
            "QLabel#contactTitle { font-size: 15px; font-weight: 500; }"
            "QPushButton { padding: 4px 10px; min-height: 20px; }"
            "QPushButton#reportBug, QPushButton#suggestFeature { min-height: 27px; font-weight: 500; }"
            "QPushButton#browseIssues, QPushButton#copyIssuesLink { background: transparent; color: #165cb6; border: none; }"
            "QPushButton#browseIssues:hover, QPushButton#copyIssuesLink:hover { background: #e2e7ed; }"), scale));
        const int width = qMin(UiScale::px(432, scale), UiScale::windowSize(this, {432, 380}).width());
        resize(width, layout->totalHeightForWidth(width));
    });
}
