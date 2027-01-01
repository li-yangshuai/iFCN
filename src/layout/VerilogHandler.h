#ifndef VERILOGHANDLER_H
#define VERILOGHANDLER_H

#include "layout/LayoutOptions.h"
#include <QObject>
#include <QPointer>
#include <QMap>
#include <QString>
#include <map>
#include <memory>
#include <parsing/parse.h>
#include <layout/algorithms/genetic.h>
#include <layout/grid/grid.h>
#include <layout/algorithms/astar.h>
#include <mapping/mapping.h>
#include <parsing/circuitGraph.h>
#include <QSvgGenerator>
#include <QPainter>
#include "ui/items/QCADCellItem.h"

using namespace fcngraph;
namespace ifcn::large2ddwave { class WaveProcess; }
class MainWindow;
class QProcess;
class QTemporaryDir;
class QThread;
namespace fcngraph { struct IrregularLayoutResult; }

class VerilogHandler : public QObject
{
    Q_OBJECT

public:
    explicit VerilogHandler(MainWindow *parent = nullptr);
    
    void runLayout(const QString &filePath, const LayoutOptions &options);
    void runGraphRenderForFile(const QString &filePath);
    static bool configureFixedClockProcess(QProcess &process);
    void generateSVG();

    void selectWaveGoal(const QString &goal, int areaSlack = 0, const QString &device = QStringLiteral("auto"));
    static bool waveDeviceSelectable(const QString &goal)
    {
        return goal == "cross" || goal == "area" || goal == "balance";
    }
    void clearWaveChoices();
    void cancelLarge2DDWave();
    QString waveGoal() const { return wave.current; }
    QString waveDevice() const { return wave.requestedDevice; }
    QString waveDeviceNote() const;
    int waveAreaSlack() const { return wave.areaSlack; }
    int waveReferenceArea() const { return wave.referenceArea; }
    bool hasWaveLayout(const QString &goal, int areaSlack = 0, const QString &device = QStringLiteral("auto")) const;
    QString waveComparison() const;

signals:
    void waveChoicesChanged();
    void layoutInputReady(const QString &path, bool registerCut);
    void operationStarted(const QString &title, const QString &detail);
    void operationProgress(const QString &detail, int value, int maximum);
    void operationFinished(const QString &message);
    void operationFailed(const QString &message);

private:
    void runHeuristicLayoutForFile(const QString &filePath, const LayoutOptions &options);
    void runNormalGraphDrawLayoutForFile(const QString &filePath, const LayoutOptions &options);
    struct WaveResult {
        QString path;
        QByteArray fingerprint;
        int area, crossings;
        QString device, note;
        int gpuCandidates;
        QString runId;
        QByteArray layoutFingerprint;
    };
    struct WaveSession {
        QString source, current;
        QString requestedDevice = QStringLiteral("auto");
        QByteArray fingerprint;
        QMap<QString, WaveResult> results;
        int areaSlack = 0;
        int referenceArea = 0;
    } wave;
    quint64 designRevision = 0;
    void runLarge2DDWave(const QString &filePath, const QString &goal, int areaSlack = 0,
                         const QString &devicePreference = QStringLiteral("auto"), bool reuseSession = false);
    void showWaveResult(WaveSession session, std::shared_ptr<QTemporaryDir> scratch = {});
    void runGraphRender(const QString &filePath, const LayoutOptions &options);

    void finishGraphRender(const QString &filePath, const LayoutOptions &settings,
                           const fcngraph::IrregularLayoutResult &searchResult);
    QThread *graphSearch = nullptr;
    MainWindow *mainWindow;

    bool isOptimizeNOTNode = false;
    bool heuristicLayoutRunning = false;
    bool sequentialLayoutRunning = false;
    bool largeWaveRunning = false;
    QPointer<ifcn::large2ddwave::WaveProcess> waveProcess;
    QPointer<QThread> waveLoader;
    int optimizeNOTNode_time = 1;

    void mappingCellItem(std::map<unsigned int, position>& _node_pos, 
                                    std::map<std::pair<unsigned int, unsigned int>, 
                                    std::vector<position>>& _nodepair_route, 
                                    Parse _parse, std::map<position, int>& _pos_phase);

    position coordtrans(const position& pos, unsigned int scale);

    void putClock(std::map<position, int>& pos_phase);

    void putCellItem(position _cellpos, int _celllayer, CellType _cellType,  std::map<position, int>& _pos_phase, QString _name = "");
    QString saveGateLevelIfcn(const QString &sourceFilePath,
                              Parse &parse,
                              const std::map<unsigned int, position> &nodePositions,
                              const std::map<std::pair<unsigned int, unsigned int>, std::vector<position>> &routes,
                              const std::map<position, int> &posPhase,
                              int phaseCount,
                              int gateNum,
                              int inputNum,
                              int outputNum,
                              int wireNum,
                              int width,
                              int height,
                              double elapsedSeconds,
                              const QString &algorithmLabel,
                              const QString &clockScheme,
                              const QString &outputDirSuffix,
                              const QString &outputFileSuffix,
                              const QMap<QString, QString> &gridMetadata = {},
                              position patternOffset = {});
    void saveGraphRenderLatex(const QString &sourceFilePath,
                              Parse &parse,
                              const std::map<unsigned int, position> &nodePositions,
                              const std::map<std::pair<unsigned int, unsigned int>, std::vector<position>> &routes,
                              const std::map<position, int> &posPhase,
                              int phaseCount,
                              int width,
                              int height,
                              const QString &outputDirSuffix,
                              const QString &outputFileSuffix,
                              bool showNullLabels = true);


};

#endif // VERILOGHANDLER_H
