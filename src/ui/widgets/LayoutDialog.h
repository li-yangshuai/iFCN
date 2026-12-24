#pragma once

#include "layout/LayoutOptions.h"
#include <QDialog>
#include <array>

class QBoxLayout;
class QComboBox;
class QLabel;
class QProcess;
class QPushButton;
class QSpinBox;
class QStackedWidget;

namespace LayoutMethods {
// First publication within each circuit family, as listed in Algorithm
// References. Keep methods without a separate paper after the dated entries.
inline constexpr std::array<LayoutMethod, 5> combinational = {
    LayoutMethod::Heuristic,  // TCAS-I, 2022
    LayoutMethod::Irregular, // iFCN, first published online in 2025
    LayoutMethod::Fixed2DDWave, LayoutMethod::Large2DDWave, LayoutMethod::MultiAgent
};
inline constexpr std::array<LayoutMethod, 2> sequential = {
    LayoutMethod::RegisterCut, LayoutMethod::CyclicFeedback
};
inline constexpr auto all = [] {
    std::array<LayoutMethod, combinational.size() + sequential.size()> methods{};
    std::size_t index = 0;
    for (auto method : combinational) methods[index++] = method;
    for (auto method : sequential) methods[index++] = method;
    return methods;
}();
QString title(LayoutMethod method);
QString description(LayoutMethod method);
QIcon icon(LayoutMethod method);
QPushButton *button(LayoutMethod method, QWidget *parent);
void scaleCard(QWidget *button, LayoutMethod method, int scale);
int arrangeCard(QWidget *button, bool compact);
}

class LayoutDialog : public QDialog
{
    Q_OBJECT
public:
    LayoutDialog(const LayoutOptions &initial, bool hasEditorSource,
                 const QString &editorPath, QWidget *parent = nullptr);
    ~LayoutDialog() override;
    LayoutOptions options() const;
    // An empty path selects the current editor buffer, including unsaved edits.
    QString selectedFile() const;

private:
    void resizeEvent(QResizeEvent *event) override;
    void applyScale(int scale);
    int px(int value) const;
    QWidget *searchOptions();
    QWidget *heuristicOptions(QPushButton *fixedChoice);
    QWidget *fixedClockOptions();
    QWidget *sequentialOptions();
    void selectMethod(LayoutMethod method);
    // Large has no dependency on NormalGraphDraw's diagram libraries.
    struct Backend {
        QLabel *status = nullptr;
        QProcess *probe = nullptr;
        bool ready = false;
    };
    Backend &selectedBackend();
    void checkBackend(Backend &backend);
    void updateRunButton();

    LayoutOptions settings;
    const bool hasEditor;
    QComboBox *source;
    int controlScale = 0;
    QBoxLayout *body = nullptr;
    QList<QPushButton *> methodButtons;
    QLabel *heading;
    QLabel *description;
    QStackedWidget *pages;
    QWidget *searchPage;
    QWidget *fixedPage;
    QList<QWidget *> fixedExports;
    QLabel *largeResultHint;
    QWidget *heuristicPage;
    QWidget *sequentialPage;
    QSpinBox *sequentialSpacing;
    QStackedWidget *sequentialClock;
    QWidget *feedbackOptions;
    QLabel *validationError;
    QPushButton *runButton;
    Backend lgdBackend;
    Backend largeBackend;
};
