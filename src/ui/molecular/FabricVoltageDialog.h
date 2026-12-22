#pragma once

#include <QJsonObject>
#include <QString>

class QWidget;
void showFabricVoltage(QWidget *parent, const QJsonObject &result, const QString &runDir);
void runFabricNand(QWidget *parent);
void openFabricNandReport(QWidget *parent, const QString &file);
