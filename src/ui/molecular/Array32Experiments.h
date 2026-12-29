#pragma once

#include <QByteArray>
#include <QStringList>

class QWidget;

// The editor stays untouched. Current design refers to a snapshot at open time.
void showArray32Experiments(QWidget *parent, const QByteArray &bits,
                            const QStringList &inputs, const QStringList &outputs);
