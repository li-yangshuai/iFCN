#pragma once
#include <QString>

class QWidget;
class QNetworkAccessManager;

namespace db17 {
QString cacheRoot();
enum class FetchResult { Ready, Cancelled, Failed };
FetchResult fetchTables(QWidget *parent, const QString &root, QNetworkAccessManager &network);
}
