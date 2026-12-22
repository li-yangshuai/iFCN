#include "WaveformData.h"

#include <QFile>
#include <QFileInfo>
#include <QObject>
#include <algorithm>
#include <cctype>
#include <cmath>
#include <utility>

namespace {
using Kind = WaveformTrace::Kind;

Kind traceKind(int function, const QString &name, bool inClocks, bool molecular)
{
    // A DB17 port may have a name such as "Clock 0". The function,
    // not its label, distinguishes decoded outputs and raw probe lanes.
    if (molecular && function == 4) return Kind::Voltage;
    // Some older captures put Clock 0 through Clock 3 in the output group.
    if (inClocks || function == 3 ||
        (!molecular && name.size() == 7 && name.startsWith("Clock ") && QStringLiteral("0123").contains(name.back())))
        return Kind::Clock;
    if (function == 1) return Kind::Input;
    if (function == 2) return Kind::Output;
    return Kind::Other;
}

bool appendValues(WaveformTrace &trace, const QByteArray &line, int samples)
{
    // A simulator can put the entire trace on one line. Avoid allocating a list
    // of strings for all its samples or using the process locale for decimals.
    const char *data = line.constData();
    int pos = 0;
    while (pos < line.size()) {
        while (pos < line.size() && std::isspace(static_cast<unsigned char>(data[pos]))) ++pos;
        if (pos == line.size()) break;
        if (trace.values.size() >= samples) return false;
        const int start = pos;
        while (pos < line.size() && !std::isspace(static_cast<unsigned char>(data[pos]))) ++pos;
        bool ok = false;
        const double value = line.mid(start, pos - start).toDouble(&ok);
        if (!ok || !std::isfinite(value)) return false;
        if (trace.values.isEmpty()) trace.minimum = trace.maximum = value;
        trace.minimum = std::min(trace.minimum, value);
        trace.maximum = std::max(trace.maximum, value);
        trace.values.append(value);
    }
    return true;
}
}

QString WaveformTrace::unitSuffix() const
{
    if (kind == Kind::Clock) return QStringLiteral(" J");
    if (kind == Kind::Voltage) return QStringLiteral(" V");
    return {};
}

QString WaveformTrace::measurement(double value, int precision, bool decoded) const
{
    if (decoded && (kind == Kind::Input || kind == Kind::Output))
        return value > 0. ? QStringLiteral("1") : value < 0. ? QStringLiteral("0") : QStringLiteral("X");
    return QString::number(value, 'g', precision) + unitSuffix();
}

QString WaveformData::groupName(Kind kind) const
{
    switch (kind) {
    case Kind::Input: return QObject::tr("Inputs");
    case Kind::Output: return molecular ? QObject::tr("Sampled outputs") : QObject::tr("Outputs");
    case Kind::Clock: return QObject::tr("Clocks [J]");
    case Kind::Voltage: return QObject::tr("Probe lanes [V]");
    default: return QObject::tr("Other");
    }
}

bool WaveformData::load(const QString &path, QString *error)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        if (error) *error = QObject::tr("Cannot open %1. %2").arg(path, file.errorString());
        return false;
    }
    int lineNumber = 0;
    const auto fail = [&](const QString &message) {
        if (error) *error = QObject::tr("%1, line %2. %3")
                                .arg(QFileInfo(path).fileName()).arg(lineNumber).arg(message);
        return false;
    };

    WaveformData capture;
    WaveformTrace trace;
    enum class State { Outside, Header, Data, EndTrace };
    State state = State::Outside;
    QVector<QByteArray> sections;
    int declaredTraces = -1;
    int signalCount = 0;
    int function = 0;
    while (!file.atEnd()) {
        const auto raw = file.readLine();
        if (raw.isNull()) return fail(file.errorString());
        ++lineNumber;
        auto line = raw.trimmed();
        if (lineNumber == 1 && line.startsWith("\xef\xbb\xbf")) line.remove(0, 3);
        if (line.isEmpty()) continue;
        if (line.contains('\0')) return fail(QObject::tr("Invalid waveform text."));

        if (state == State::Data) {
            if (line == "[#TRACE_DATA]") {
                if (trace.values.size() != capture.samples)
                    return fail(QObject::tr("%1 has %2 samples. Expected %3.")
                                    .arg(trace.name).arg(trace.values.size()).arg(capture.samples));
                state = State::EndTrace;
            } else if (!appendValues(trace, line, capture.samples)) {
                return fail(QObject::tr("Invalid or excess sample %1 in %2.")
                                .arg(trace.values.size() + 1).arg(trace.name));
            }
            continue;
        }
        if (state == State::EndTrace) {
            if (line != "[#TRACE]") return fail(QObject::tr("Missing trace terminator."));
            trace.kind = traceKind(function, trace.name, sections.contains("CLOCKS"), capture.molecular);
            if (capture.molecular && (trace.kind == Kind::Input || trace.kind == Kind::Output)) {
                for (double bit : qAsConst(trace.values))
                    if (bit != 1. && bit != -1. && !(bit == 0. && trace.kind == Kind::Output))
                        return fail(QObject::tr("Invalid DB17 logic sample in %1.").arg(trace.name));
            }
            if (trace.kind != Kind::Clock) ++signalCount;
            capture.traces.append(std::move(trace));
            state = State::Outside;
            continue;
        }
        if (line == "[TRACE]") {
            if (state != State::Outside || capture.samples <= 0)
                return fail(QObject::tr("Unexpected trace or missing sample count."));
            trace = WaveformTrace{};
            function = 0;
            state = State::Header;
            continue;
        }
        if (line == "[TRACE_DATA]") {
            if (state != State::Header) return fail(QObject::tr("Unexpected sample data."));
            if (trace.name.isEmpty()) trace.name = QObject::tr("Trace %1").arg(capture.traces.size() + 1);
            // Never allocate an unbounded array based on an unverified header.
            trace.values.reserve(std::min(capture.samples, 65536));
            state = State::Data;
            continue;
        }
        if (line.startsWith('[')) {
            if (state != State::Outside || !line.endsWith(']'))
                return fail(QObject::tr("Unexpected waveform section."));
            if (line.startsWith("[#")) {
                if (sections.isEmpty() || sections.takeLast() != line.mid(2, line.size() - 3))
                    return fail(QObject::tr("Unmatched waveform section terminator."));
            } else {
                sections.append(line.mid(1, line.size() - 2));
            }
            continue;
        }

        const int separator = line.indexOf('=');
        if (separator < 0) return fail(QObject::tr("Expected waveform metadata."));
        const auto key = line.left(separator).trimmed();
        const auto value = line.mid(separator + 1).trimmed();
        bool ok = false;
        if (key == "molecular_model") {
            if (state != State::Outside || !capture.traces.isEmpty() || capture.molecular || value != "DB17")
                return fail(QObject::tr("Invalid or unsupported molecular waveform model."));
            capture.molecular = true;
        } else if (capture.molecular && key == "hold_step") {
            capture.holdStep = value.toInt(&ok);
            if (!ok || capture.holdStep < 1 || capture.holdStep > 28)
                return fail(QObject::tr("Invalid DB17 hold step."));
        } else if (key == "number_samples") {
            if (state != State::Outside || capture.samples != 0)
                return fail(QObject::tr("Unexpected sample count."));
            capture.samples = value.toInt(&ok);
            if (!ok || capture.samples <= 0) return fail(QObject::tr("Invalid sample count."));
        } else if (key == "number_of_traces") {
            declaredTraces = value.toInt(&ok);
            if (!ok || declaredTraces < 0) return fail(QObject::tr("Invalid trace count."));
        } else if (state == State::Header) {
            if (key == "data_labels") trace.name = QString::fromUtf8(value);
            else if (key == "trace_function") {
                function = value.toInt(&ok);
                if (!ok) return fail(QObject::tr("Invalid trace function."));
            } else if (key == "drawtrace") {
                const auto flag = value.toUpper();
                if (flag == "TRUE" || flag == "1") trace.visible = true;
                else if (flag == "FALSE" || flag == "0") trace.visible = false;
                else return fail(QObject::tr("Invalid trace visibility."));
            }
        }
    }
    if (file.error() != QFileDevice::NoError) return fail(file.errorString());
    if (state != State::Outside || !sections.isEmpty()) return fail(QObject::tr("Incomplete waveform file."));
    if (capture.traces.isEmpty()) return fail(QObject::tr("No waveform traces found."));
    // Simon counts I/O traces separately from the four clocks.
    if (declaredTraces >= 0 && declaredTraces != signalCount && declaredTraces != capture.traces.size())
        return fail(QObject::tr("Trace count does not match the waveform header."));
    *this = std::move(capture);
    if (error) error->clear();
    return true;
}
