#pragma once

#include <QString>

enum class LayoutMethod {
    Irregular, Fixed2DDWave, Heuristic, MultiAgent, RegisterCut, CyclicFeedback,
    MaxCompaction2DDWave
};

struct LayoutOptions {
    LayoutMethod method = LayoutMethod::Irregular;

    // Both irregular-clock strategies use the same search limits.
    int phaseCount = 4;
    int maxAttempts = 200;
    double timeBudgetSeconds = 120.0;

    QString clockScheme = QStringLiteral("USE");
    bool automaticGrid = true;
    int gridBudgetSeconds = 60;
    bool firstFeasible = false;
    int width = 20;
    int height = 20;
    int generations = 100;
    int population = 100;

    // Both sequential solvers use four phases and take D:Q state boundaries.
    QString statePairs;
    QString iiCandidates = QStringLiteral("4,8,12,16");
    int maxSamePhase = 4;
    int cutSpacing = 5;
    int feedbackSpacing = 2;
    bool useFixedClock = false;
    bool alignStateOutputs = false;
    bool feedbackPlacementSeeds = false;

    bool generateVisualizations = false;
    bool generateLatex = false;
    bool generateStageSnapshots = false;
};
