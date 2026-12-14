#pragma once

#include <QDir>
#include <QFileInfo>

// Keep generated layouts and editor copies out of the bundled input suites.
QDir layoutOutputBase(const QFileInfo &source);
