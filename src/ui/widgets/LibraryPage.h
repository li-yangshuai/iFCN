#pragma once

#include <QGridLayout>
#include <QScrollArea>
#include <QToolButton>

class LibraryTile final : public QToolButton
{
public:
    explicit LibraryTile(const QString &label)
    {
        setText(label);
        setAccessibleName(label);
        setToolTip(label);
        setCheckable(true);
        setToolButtonStyle(Qt::ToolButtonTextUnderIcon);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    }

    QSize minimumSizeHint() const override { return sizeHint(); }
    QSize sizeHint() const override
    {
        // Tool buttons normally reserve extra space on both sides of text.
        // Share that space between neighbours via the palette layout instead.
        return {qMax(iconSize().width(), fontMetrics().horizontalAdvance(text())) + 4,
                iconSize().height() + fontMetrics().height() + 10};
    }
};

inline QScrollArea *libraryPage(const QList<QWidget *> &tiles, const QList<int> &dividerAfterRows = {})
{
    auto *contents = new QWidget;
    auto *grid = new QGridLayout(contents);
    grid->setContentsMargins(2, 4, 2, 4);
    grid->setHorizontalSpacing(2);
    grid->setVerticalSpacing(4);
    grid->setColumnStretch(0, 1);
    grid->setColumnStretch(1, 1);
    int row = 0;
    for (int i = 0; i < tiles.size(); i += 2) {
        grid->addWidget(tiles.at(i), row, 0);
        if (i + 1 < tiles.size())
            grid->addWidget(tiles.at(i + 1), row, 1);
        ++row;
        if (dividerAfterRows.contains(i / 2 + 1)) {
            auto *divider = new QFrame;
            divider->setObjectName("tileDivider");
            divider->setFixedHeight(1);
            grid->addWidget(divider, row++, 0, 1, 2);
        }
    }
    grid->setRowStretch(row, 1);

    auto *page = new QScrollArea;
    page->setFrameShape(QFrame::NoFrame);
    page->setWidgetResizable(true);
    page->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    page->setWidget(contents);
    return page;
}
