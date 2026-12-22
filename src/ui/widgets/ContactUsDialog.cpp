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

    auto *links = new QHBoxLayout;
    auto *browse = new QPushButton(tr("Browse Issues"), this);
    browse->setObjectName("browseIssues");
    browse->setToolTip(tr("Check GitHub for existing bug reports and feature requests."));
    auto *copy = new QPushButton(tr("Copy Issues Link"), this);
    copy->setObjectName("copyIssuesLink");
    copy->setToolTip(issues);
    links->addWidget(browse, 1);
    links->addWidget(copy, 1);
    layout->addLayout(links);

    auto *status = new QLabel(this);
    status->setWordWrap(true);
    status->hide();
    layout->addWidget(status);
    auto *footer = new QHBoxLayout;
    auto *writeEmail = new QPushButton(email, this);
    writeEmail->setObjectName("emailFeedback");
    writeEmail->setToolTip(tr("Open a draft in your email application."));
    writeEmail->setAccessibleDescription(writeEmail->toolTip());
    auto *copyEmail = new QPushButton(tr("Copy email"), this);
    copyEmail->setObjectName("copyEmail");
    copyEmail->setToolTip(email);
    for (auto *link : {browse, copy, writeEmail, copyEmail}) {
        link->setAutoDefault(false);
        link->setFlat(true);
        link->setCursor(Qt::PointingHandCursor);
    }
    auto *close = new QPushButton(tr("Close"), this);
    footer->addWidget(writeEmail);
    footer->addWidget(copyEmail);
    footer->addStretch();
    footer->addWidget(close);
    layout->addLayout(footer);

    // Let the dialog grow for wrapped notices instead of clipping the first line.
    const auto showStatus = [this, layout, status](const QString &message) {
        status->setText(message);
        status->setVisible(!message.isEmpty());
        layout->activate();
        resize(width(), layout->totalHeightForWidth(width()));
    };
    connect(writeEmail, &QPushButton::clicked, this, [showStatus] {
        QUrl mail;
        mail.setScheme("mailto");
        mail.setPath(email);
        QUrlQuery query;
        query.addQueryItem("subject", tr("iFCN feedback"));
        mail.setQuery(query);
        showStatus(QDesktopServices::openUrl(mail) ? QString()
                       : tr("Could not open your email application. Use Copy email instead."));
    });
    connect(copyEmail, &QPushButton::clicked, this, [showStatus] {
        QApplication::clipboard()->setText(email);
        showStatus(tr("Email address copied."));
    });
    const auto open = [showStatus](const QUrl &url) {
        showStatus(QDesktopServices::openUrl(url) ? QString()
                       : tr("Could not open a browser. Select Copy Issues Link and paste the address into your browser."));
    };
    connect(bug, &QPushButton::clicked, this, [open] {
        open(draft("[Bug] ", tr("### Steps to reproduce\n1. \n\n### Expected behavior\n\n### Actual behavior\n\n### Operating system")));
    });
    connect(suggestion, &QPushButton::clicked, this, [open] {
        open(draft("[Suggestion] ", tr("### What would you like to change?\n\n### How would this help?")));
    });
    connect(browse, &QPushButton::clicked, this, [open] { open(QUrl(issues)); });
    connect(copy, &QPushButton::clicked, this, [showStatus] {
        QApplication::clipboard()->setText(issues);
        showStatus(tr("GitHub Issues link copied."));
    });
    connect(close, &QPushButton::clicked, this, &QDialog::reject);

    UiScale::installZoomShortcuts(this);
    UiScale::onChanged(this, [this, layout] {
        const int scale = parentWidget() ? UiScale::workspacePercent(parentWidget()->window()->size()) : UiScale::percent();
        const int margin = UiScale::px(16, scale);
        layout->setContentsMargins(margin, margin, margin, margin);
        layout->setSpacing(UiScale::px(8, scale));
        setFont(UiScale::uiFont(scale));
        setStyleSheet(UiScale::style(QStringLiteral(
            "QLabel, QPushButton { font-size: @uiFont; }"
            "QPushButton { padding: 4px 10px; min-height: 20px; }"
            "QPushButton#reportBug, QPushButton#suggestFeature { min-height: 27px; font-weight: 500; }"
            "QPushButton[flat=true] { background: transparent; color: #165cb6; border: 1px solid transparent; padding: 2px 4px; }"
            "QPushButton#emailFeedback, QPushButton#copyEmail { font-size: 12px; color: #53667c; }"
            "QPushButton[flat=true]:hover { background: #e2e7ed; }"
            "QPushButton[flat=true]:focus { border-color: @accent; }"), scale));
        const int width = qMin(UiScale::px(432, scale), UiScale::windowSize(this, {432, 380}).width());
        resize(width, layout->totalHeightForWidth(width));
    });
}
