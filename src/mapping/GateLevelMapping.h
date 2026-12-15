#ifndef GATELEVELMAPPING_H
#define GATELEVELMAPPING_H

#include <QObject>
#include <QString>
#include <QMap>
#include <QPair>
#include <QPoint>
#include <QVector>
#include <QHash>
#include <QStringList>
#include "ui/view/QCADScene.h"
#include <map>
#include <set>
#include <tuple>
#include <vector>
#include <utility>
#include <mapping/mapping.h>
#include <mapping/io/ifcnPrimaryOutputs.h>
using namespace fcngraph;
class MainWindow;  // 前向声明


inline uint qHash(const QPoint &key, uint seed = 0) noexcept
{
    return qHash((static_cast<quint64>(key.x()) << 32) ^ quint64(key.y()), seed);
}

class GateLevelMapping : public QObject
{
    Q_OBJECT

public:
    explicit GateLevelMapping(MainWindow *parent = nullptr);

    struct NodeInfo {
        int index;
        QString name;
        QString type;
        QPoint pos;
    };

    // ======= 数据存储 =======
    QString circuitName;                              // 电路名
    QMap<int, NodeInfo> nodes;                        // 节点信息
    QMap<QPair<int,int>, QVector<QPoint>> routes;     // 节点对 → 路径
    QMap<QPair<int,int>, unsigned int> routeIterationDistances; // 路径 → iteration distance
    QMap<QPair<int,int>, QVector<QPoint>> mappedRouteCells; // 节点对 → 映射后的线路元胞坐标
    QHash<QPoint, int> coordPhaseMap;                 // 坐标 → 相位
    std::map<std::tuple<unsigned int, unsigned int, int>, int> physicalPhaseMap;
    bool hasPhysicalPhaseMap = false;
    bool exactPhysicalPhaseTrace = false;
    QMap<QString, QString> metadata;                  // .ifcn header metadata
    QString currentMappingFilePath;                   // 当前映射文件路径

    MappingMode resolvedMappingMode() const noexcept { return mappingMode; }
    bool hasExplicitMappingMode() const noexcept { return mappingModeExplicit; }
    void resetForCellLayout(const QStringList &layerNames);

public slots:
        bool parseGateLevelMappingFile(const QString &filePath,
                                       bool showDialogs = true); // 直接解析指定文件

signals:
    void mappingLoaded();                             // 解析完成信号

private:
    void swapMappingData(GateLevelMapping &other);
    bool loadCandidate(const QString &filePath, bool showDialogs);
    bool mapCells(QVector<QCADScene::FastCellRecord> &cells);
    void putClock();
    void appendCell(QVector<QCADScene::FastCellRecord> &cells, position cell, int layer,
                    CellType type, const std::map<position, int> &phases, QString name = {});
    void parseMetadataLine(const QString &line);
    QString metadataValue(const QStringList &keys) const;
    QString buildMappingStatusMessage() const;
    void updateMappingMetrics(qulonglong cellCount, qulonglong crossCount);
    void parseNodeLine(const QString &line);
    bool parsePathLine(const QString &line,
                       unsigned int iterationDistance,
                       QPair<int, int> *parsedEdge,
                       QString *errorMessage);
    void parsePhaseLine(const QString &line);
    bool parsePhysicalPhaseLine(const QString &line, QString *errorMessage);
    void parsePhaseCodecLine(const QString &line);
    void applyClockSchemePhaseTemplate();
    QString validateParsedRouteGeometry() const;
    MainWindow *mainWindow;
    int phaseCodecPhaseCount = 4;
    int phaseCodecBlockSize = 4;
    bool phaseCodecDeclared = false;
    bool packedPhasesSeen = false;
    bool legacyEncodedPhaseMap = false;
    MappingMode mappingMode = MappingMode::Combinational;
    bool mappingModeExplicit = false;
    std::set<std::tuple<unsigned int, unsigned int, int>> emittedPhysicalSites;
    fcngraph::IfcnPrimaryOutputMetadata primaryOutputs;
    std::map<position, std::string> primaryOutputCellNames;
};



#endif // GATELEVELMAPPING_H
