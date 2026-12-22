#pragma once

#include <QColor>
#include <QVector>
#include <QWidget>
#include <functional>

class QJsonObject;

class ComparisonPlot final : public QWidget
{
  public:
    explicit ComparisonPlot(QWidget *parent = nullptr);
    void setData(const QJsonObject &result, int column, const QString &readouts = {});
    bool hasOutputWindow() const { return firstOutput > 1 || lastOutput < steps; }
    bool inOutputWindow(int step) const { return step >= firstOutput && step <= lastOutput; }
    void setOutputsOnly(bool enabled);
    void setStep(int oneBased);
    std::function<void(int)> onStep;
    static QColor color(const QString &id);

  protected:
    void paintEvent(QPaintEvent *) override;
    void mousePressEvent(QMouseEvent *event) override;

  private:
    struct Trace {
        QString id;
        QVector<double> values;
    };
    struct Axis {
        QRectF area;
        int first, last;
    };
    QVector<Trace> traces;
    QVector<int> holds;
    QVector<Axis> axes;
    QString holdBits;
    bool outputsOnly = false;
    int firstOutput = 1, lastOutput = 0, period = 0;
    int steps = 0, selected = 1, reference = -1;
};
