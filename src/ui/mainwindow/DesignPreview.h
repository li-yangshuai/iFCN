#pragma once

#include <QWidget>

class DesignPreview final : public QWidget
{
public:
    enum class Kind { FCN, MolFCN };
    explicit DesignPreview(Kind kind, QWidget *parent = nullptr);

protected:
    void paintEvent(QPaintEvent *event) override;

private:
    const Kind kind;
};
