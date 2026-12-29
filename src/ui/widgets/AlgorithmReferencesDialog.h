#pragma once

#include <QDialog>

class AlgorithmReferencesDialog final : public QDialog
{
    Q_OBJECT
public:
    enum class Track { QCA, Molecular };
    explicit AlgorithmReferencesDialog(QWidget *parent = nullptr, Track initialTrack = Track::QCA);
};
