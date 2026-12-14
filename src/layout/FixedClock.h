#pragma once

#include <layout/grid/patterns.h>
#include <QString>
#include <optional>

namespace FixedClock {
inline std::optional<fcngraph::CLOCK_SCHEME> scheme(QString text)
{
    text = text.simplified().remove(' ').toUpper();
    if (text == "USE") return fcngraph::CLOCK_SCHEME::USE;
    if (text == "RES") return fcngraph::CLOCK_SCHEME::RES;
    if (text == "2DDWAVE" || text == "TDDWAVE" || text == "2DD" || text == "TDD")
        return fcngraph::CLOCK_SCHEME::TDD;
    return std::nullopt;
}

inline QString name(fcngraph::CLOCK_SCHEME scheme)
{
    switch (scheme) {
    case fcngraph::CLOCK_SCHEME::USE: return QStringLiteral("USE");
    case fcngraph::CLOCK_SCHEME::RES: return QStringLiteral("RES");
    case fcngraph::CLOCK_SCHEME::TDD: return QStringLiteral("2DDWave");
    default: return {};
    }
}
}
