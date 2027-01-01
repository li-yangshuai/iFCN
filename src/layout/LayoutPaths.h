#pragma once

#include <QDir>
#include <QFileInfo>

// Keep generated layouts and editor copies out of the bundled input suites.
QDir layoutOutputBase(const QFileInfo &source);

// On read-only media, use a per-input directory in local application data.
bool ensureLayoutDirectory(QDir &directory, const QFileInfo &source);
