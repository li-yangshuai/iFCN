#pragma once

#include <QMainWindow>

class QComboBox;
class QLabel;
class QLineEdit;
class QSpinBox;
class QMenu;
class QToolButton;
class PlotWidget;

class WaveformWindow final : public QMainWindow
{
    Q_OBJECT
public:
    explicit WaveformWindow(QWidget *parent, const QString &filePath);
    bool loadFile(const QString &path, QString *error = nullptr);
    int traceCount() const;
    int visibleTraceCount() const;
    bool exportWaveform(const QString &path) const;

private:
    void createTools();
    void resizeEvent(QResizeEvent *event) override;
    void updateReadouts();
    void populateSignalMenu(QMenu *menu);
    void chooseExport(bool snapshot);

    PlotWidget *plot;
    QLineEdit *search;
    QComboBox *format;
    QSpinBox *cursorA;
    QSpinBox *cursorB;
    QLabel *fileLabel;
    QLabel *delta;
    QLabel *selection;
    QLabel *count;
    QToolButton *picker;
    QAction *panSeparator;
    QAction *marker;
    QAction *hideTrace;
    QAction *showAll;
    QAction *prevEdge;
    QAction *nextEdge;
    QAction *zoomIn;
    QAction *zoomOut;
    QAction *fit;
    QAction *back;
    QAction *forward;
    QString source;
};
