#include "ui/widgets/waveformwindow.h"
#include "ui/widgets/WaveformData.h"
#include "ui/UiScale.h"

#include <QAbstractScrollArea>
#include <QAction>
#include <QApplication>
#include <QComboBox>
#include <QDir>
#include <QFile>
#include <QImage>
#include <QKeyEvent>
#include <QLineEdit>
#include <QMouseEvent>
#include <QMenu>
#include <QScrollBar>
#include <QSpinBox>
#include <QTemporaryDir>
#include <QToolBar>
#include <QToolButton>
#include <QTreeWidget>
#include <QXmlStreamReader>
#include <cassert>

namespace {
QByteArray fixture(int samples)
{
    QByteArray data = "[SIMULATION_OUTPUT]\n[SIMULATION_DATA]\nnumber_samples=";
    data += QByteArray::number(samples) + "\nnumber_of_traces=2\n[TRACES]\n";
    const auto trace = [&](const char *name, int role, auto value) {
        data += "[TRACE]\ndata_labels=";
        data += name;
        data += "\ntrace_function=" + QByteArray::number(role) + "\ndrawtrace=TRUE\n[TRACE_DATA]\n";
        for (int i = 0; i < samples; ++i) {
            data += value(i);
            data += (i + 1) % 10 == 0 ? '\n' : ' ';
        }
        data += "\n[#TRACE_DATA]\n[#TRACE]\n";
    };
    trace("a", 1, [](int i) { return (i / 16) % 2 ? "1" : "-1"; });
    trace("result", 2, [](int i) { return i < 26 ? "-0.8" : "0.9"; });
    // Simon counts I/O traces separately from clock traces.
    data += "[#TRACES]\n[CLOCKS]\n";
    trace("Clock 0", 3, [](int i) { return (i / 8) % 2 ? "9.8e-22" : "3.8e-23"; });
    data += "[#CLOCKS]\n[#SIMULATION_DATA]\n[TYPE:BUS_LAYOUT]\n[#TYPE:BUS_LAYOUT]\n[#SIMULATION_OUTPUT]\n";
    return data;
}

QByteArray molecularFixture()
{
    QByteArray data = "[SIMULATION_OUTPUT]\n[SIMULATION_DATA]\nmolecular_model=DB17\n"
                      "steps_per_cycle=28\nhold_step=8\nnumber_samples=4\nnumber_of_traces=4\n[TRACES]\n";
    const auto add = [&](const QByteArray &name, int function, const QByteArray &values) {
        data += "[TRACE]\ndata_labels=" + name + "\ntrace_function=" + QByteArray::number(function)
              + "\n[TRACE_DATA]\n" + values + "\n[#TRACE_DATA]\n[#TRACE]\n";
    };
    add("Clock 0", 1, "-1 1 1 -1"); // A legal molecular port name.
    add("decoded", 2, "0 -1 1 0");
    add("upper", 4, "0.02 -0.46 0.46 0.01");
    add("lower", 4, "-0.01 -0.45 0.44 -0.02");
    return data + "[#TRACES]\n[#SIMULATION_DATA]\n[#SIMULATION_OUTPUT]\n";
}

void writeFile(const QString &path, const QByteArray &data)
{
    QFile file(path);
    assert(file.open(QIODevice::WriteOnly));
    assert(file.write(data) == data.size());
}

void click(QWidget *viewport, const QPoint &position, Qt::KeyboardModifiers modifiers = {})
{
    QMouseEvent down(QEvent::MouseButtonPress, position, Qt::LeftButton, Qt::LeftButton, modifiers);
    QMouseEvent up(QEvent::MouseButtonRelease, position, Qt::LeftButton, Qt::NoButton, modifiers);
    QApplication::sendEvent(viewport, &down);
    QApplication::sendEvent(viewport, &up);
    QApplication::processEvents();
}

void checkWaveformColors(const QImage &selected)
{
    const auto scale = selected.devicePixelRatio();
    const int top = qRound(50 * scale);
    const int left = selected.width() / 3;
    int slate = 0, greenColumns = 0, tallestCursor = 0;
    // Count broad color regions below the ruler, away from labels and icons.
    // A trace spans many columns, while the cursor spans many rows in one column.
    for (int x = left; x < selected.width(); ++x) {
        bool green = false;
        int yellow = 0;
        for (int y = top; y < selected.height(); ++y) {
            const auto pixel = selected.pixel(x, y);
            const int r = qRed(pixel), g = qGreen(pixel), b = qBlue(pixel);
            if (r >= 32 && r <= 56 && g > r && b > g && b <= 80) ++slate;
            if (g > 110 && g > 2*r && g > 2*b) green = true;
            if (r > 160 && g > 150 && b < 100 && qAbs(r-g) < 60) ++yellow;
        }
        if (green) ++greenColumns;
        tallestCursor = qMax(tallestCursor, yellow);
    }
    assert(slate > (selected.width() - left) * (selected.height() - top) / 3);
    assert(greenColumns > (selected.width() - left) / 2);
    assert(tallestCursor > (selected.height() - top) / 3);
}

void checkCanvas(QAbstractScrollArea *canvas)
{
    auto *viewport = canvas->viewport();
    const auto grab = [viewport] {
        return viewport->grab().toImage().convertToFormat(QImage::Format_RGB32);
    };
    const auto selected = grab();
    checkWaveformColors(selected);
    const auto scale = selected.devicePixelRatio();
    const int top = qRound(50 * scale);
    const int left = selected.width() / 3;
    // Moving down clears the first row's highlight and highlights the next row.
    QKeyEvent down(QEvent::KeyPress, Qt::Key_Down, Qt::NoModifier);
    QApplication::sendEvent(canvas, &down);
    QApplication::processEvents();
    const auto moved = grab();
    assert(moved.size() == selected.size());
    const QRect traces(left, top, selected.width() - left, selected.height() - top);
    assert(selected.copy(traces) == moved.copy(traces));
    int oldRow = 0, newRow = 0;
    const int names = selected.width() / 8;
    for (int y = top; y < selected.height(); ++y) {
        for (int x = 0; x < names; ++x) {
            if (selected.pixel(x, y) == moved.pixel(x, y)) continue;
            // Analog rows center a compact highlight on the text, not the full row.
            if (y < 160 * scale) ++oldRow;
            else ++newRow;
        }
    }
    assert(oldRow > names * 8 * scale && newRow > names * 8 * scale);
    click(viewport, {30, 105});
}

void dragRange(QWidget *viewport)
{
    const QPoint from(viewport->width() * 45 / 100, 105);
    const QPoint to(viewport->width() * 72 / 100, 105);
    QMouseEvent down(QEvent::MouseButtonPress, from, Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
    QMouseEvent move(QEvent::MouseMove, to, Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
    QMouseEvent up(QEvent::MouseButtonRelease, to, Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
    QApplication::sendEvent(viewport, &down);
    QApplication::sendEvent(viewport, &move);
    QApplication::sendEvent(viewport, &up);
    QApplication::processEvents();
}
}

int main(int argc, char **argv)
{
    QTemporaryDir dir(QDir::tempPath() + "/ifcn waveform XXXXXX");
    assert(dir.isValid());
    qputenv("IFCN_NONINTERACTIVE", "1");
    qputenv("XDG_CONFIG_HOME", dir.path().toUtf8());
    QApplication app(argc, argv);
    app.setApplicationName("iFCN-waveform-test");

    const auto first = dir.filePath("first run.rst");
    writeFile(first, fixture(128));
    WaveformWindow window(nullptr, first);
    window.resize(1220, 700);
    window.show();
    QApplication::processEvents();
    auto *canvas = window.findChild<QAbstractScrollArea *>("waveCanvas");
    auto *a = window.findChild<QSpinBox *>("cursorA");
    auto *b = window.findChild<QSpinBox *>("cursorB");
    auto *search = window.findChild<QLineEdit *>("waveSearch");
    auto *format = window.findChild<QComboBox *>("waveFormat");
    auto *parameters = window.findChild<QTreeWidget *>("waveParameters");
    auto *toggle = window.findChild<QToolButton *>("waveParametersButton");
    assert(canvas && a && b && search && format);
    assert(parameters && parameters->isVisible() && toggle && toggle->isChecked());
    assert(parameters->topLevelItem(0)->child(0)->text(1) == "128");
    const auto metric = [canvas](const char *name) {
        const auto value = canvas->property(name);
        assert(value.isValid());
        return value.toInt();
    };
    const auto trigger = [&window](const char *name) {
        auto *action = window.findChild<QAction *>(name);
        assert(action && action->isEnabled());
        action->trigger();
        QApplication::processEvents();
    };

    assert(window.traceCount() == 3 && metric("visibleTraceCount") == 3);
    assert(metric("firstSample") == 0 && metric("lastSample") == 127);
    assert(a->minimum() == 0 && a->maximum() == 127);
    auto *viewport = canvas->viewport();
    click(viewport, {viewport->width() * 9 / 10, 105});
    assert(a->value() > 90 && a->value() <= 127);
    checkCanvas(canvas);
    const int cursor = a->value();
    trigger("waveZoomIn");
    assert(metric("lastSample") - metric("firstSample") < 127);
    assert(metric("firstSample") <= cursor && metric("lastSample") >= cursor);
    assert(canvas->horizontalScrollBar()->isVisible());
    const int start = metric("firstSample");
    trigger("wavePanLeft");
    assert(metric("firstSample") < start);
    trigger("wavePanRight");
    assert(metric("firstSample") == start);
    trigger("waveFit");
    assert(metric("firstSample") == 0 && metric("lastSample") == 127);
    assert(!canvas->horizontalScrollBar()->isVisible());
    dragRange(viewport);
    assert(metric("firstSample") > 0 && metric("lastSample") < 127);
    assert(metric("firstSample") < metric("lastSample"));
    assert(canvas->horizontalScrollBar()->isVisible());
    trigger("waveFit");
    click(viewport, {20, 58});
    assert(metric("visibleTraceCount") == 2);
    click(viewport, {20, 58});
    assert(metric("visibleTraceCount") == 3);

    click(viewport, {30, 105});
    format->setCurrentIndex(1);
    assert(format->currentIndex() == 1);
    a->setValue(0);
    trigger("waveNextEdge");
    assert(a->value() == 16);
    trigger("waveNextEdge");
    assert(a->value() == 32);
    trigger("wavePrevEdge");
    assert(a->value() == 16);
    auto *marker = window.findChild<QAction *>("waveMarker");
    assert(marker && marker->isCheckable());
    click(viewport, {viewport->width()*3/4, 105}, Qt::ShiftModifier);
    assert(a->value() == 16 && b->value() > 64);
    assert(marker->isChecked() && b->isEnabled());
    b->setValue(63);
    trigger("waveNextEdge");
    assert(a->value() == 32 && b->value() == 63);
    trigger("waveMarker");
    assert(!marker->isChecked());
    format->setCurrentIndex(0);

    trigger("waveHide");
    assert(metric("visibleTraceCount") == 2 && window.traceCount() == 3);
    trigger("waveShowAll");
    assert(metric("visibleTraceCount") == 3);
    search->setText("result");
    QApplication::processEvents();
    assert(metric("visibleTraceCount") == 1);
    const auto png = dir.filePath("one trace.png");
    assert(window.exportWaveform(png) && !QImage(png).isNull());
    checkWaveformColors(QImage(png));
    search->setText("no_such_trace");
    QApplication::processEvents();
    assert(metric("visibleTraceCount") == 0);
    assert(!window.exportWaveform(dir.filePath("empty.png")));
    search->clear();
    QApplication::processEvents();
    assert(metric("visibleTraceCount") == 3);
    const auto svg = dir.filePath("all traces.svg");
    assert(window.exportWaveform(svg));
    QFile exported(svg);
    assert(exported.open(QIODevice::ReadOnly));
    QXmlStreamReader xml(&exported);
    assert(xml.readNextStartElement() && xml.name() == "svg");
    while (!xml.atEnd()) xml.readNext();
    assert(!xml.hasError());

    const auto next = dir.filePath("next.rst");
    writeFile(next, fixture(40));
    QString error;
    assert(window.loadFile(next, &error));
    assert(parameters->topLevelItem(0)->child(0)->text(1) == "40");
    QMenu recent;
    WaveformWindow::populateRecentFiles(&recent);
    assert(recent.actions().size() == 2 && recent.actions().first()->statusTip() == next);
    assert(window.traceCount() == 3 && metric("visibleTraceCount") == 3);
    assert(metric("firstSample") == 0 && metric("lastSample") == 39);
    assert(a->maximum() == 39 && b->maximum() == 39);
    a->setValue(22);
    trigger("wavePrevEdge");
    assert(a->value() == 16);

    // A truncated trace must fail promptly and leave the current data intact.
    const auto bad = dir.filePath("truncated.rst");
    const auto data = fixture(40);
    writeFile(bad, data.left(data.indexOf("[#TRACE_DATA]")));
    assert(!window.loadFile(bad, &error) && !error.isEmpty());
    auto malformed = data;
    malformed.replace("number_samples=40", "number_samples=41");
    writeFile(bad, malformed);
    assert(!window.loadFile(bad, &error));
    malformed = data;
    malformed.replace("-0.8", "nan");
    writeFile(bad, malformed);
    assert(!window.loadFile(bad, &error));
    assert(window.traceCount() == 3 && metric("lastSample") == 39 && a->value() == 16);
    trigger("waveNextEdge");
    assert(a->value() == 32);
    assert(window.loadFile(first, &error));
    assert(metric("lastSample") == 127 && window.traceCount() == 3);

    // Decoded values use ±1/0, while probe voltages remain analog in Logic
    // mode even when both lanes are below the QCA polarization threshold.
    const auto db17 = dir.filePath("db17.rst");
    writeFile(db17, molecularFixture());
    WaveformData capture;
    assert(capture.load(db17, &error) && capture.molecular && capture.traces.size() == 4);
    assert(capture.traces[0].kind == WaveformTrace::Kind::Input);
    assert(capture.traces[2].kind == WaveformTrace::Kind::Voltage);
    assert(window.loadFile(db17, &error) && format->currentIndex() == 1);
    assert(format->toolTip().contains("DB17") && !format->toolTip().contains("0.5"));
    assert(parameters->topLevelItem(0)->child(0)->text(0) == "Steps");
    assert(parameters->topLevelItem(0)->child(3)->text(1) == "8 / 28");
    assert(a->toolTip().contains("offset 7"));
    auto *cursorRow = parameters->topLevelItem(1)->child(3);
    search->setText("decoded");
    a->setValue(0);
    assert(cursorRow->text(1) == "X");
    a->setValue(1);
    assert(cursorRow->text(1) == "0");
    a->setValue(2);
    assert(cursorRow->text(1) == "1");
    search->setText("upper");
    assert(cursorRow->text(1) == "0.46 V");
    format->setCurrentIndex(0);
    assert(cursorRow->text(1) == "0.46 V");
    format->setCurrentIndex(1);
    click(viewport, {20, 58});
    assert(metric("visibleTraceCount") == 0);
    click(viewport, {20, 58});
    assert(metric("visibleTraceCount") == 1);
    search->clear();
    const auto molecularSvg = dir.filePath("db17.svg");
    assert(window.exportWaveform(molecularSvg));
    QFile molecularImage(molecularSvg);
    assert(molecularImage.open(QIODevice::ReadOnly));
    const auto imageData = molecularImage.readAll();
    assert(imageData.contains("Probe lanes [V]") && imageData.contains("Step (0-based)"));
    assert(imageData.contains("Sampled outputs") && imageData.contains("0.4600"));
    writeFile(bad, molecularFixture().replace("0 -1 1 0", "0 -1 0.46 0"));
    assert(!window.loadFile(bad, &error) && window.traceCount() == 4);
    assert(window.loadFile(first, &error) && format->currentIndex() == 0);
    assert(parameters->topLevelItem(0)->child(0)->text(0) == "Samples");
    assert(parameters->topLevelItem(0)->child(3)->isHidden());
    assert(format->toolTip().contains("0.5"));
    assert(capture.load(first, &error) && !capture.molecular && capture.traces[2].kind == WaveformTrace::Kind::Clock);

    UiScale::initialize();
    // A 640 x 480 desktop leaves 612 x 424 for the result window.
    UiScale::setAppearance("dark", 80);
    window.resize(612, 424);
    QApplication::processEvents();
    auto *toolbar = window.findChild<QToolBar *>("waveToolbar");
    assert(toolbar && search->width() >= search->minimumSizeHint().width());
    for (const auto *name : {"wavePrevEdge", "waveNextEdge", "wavePanLeft", "wavePanRight"}) {
        auto *command = window.findChild<QAction *>(name);
        auto *button = command ? toolbar->widgetForAction(command) : nullptr;
        assert(button && button->isVisible() && toolbar->rect().contains(button->geometry()));
    }
    UiScale::setAppearance("dark", 150);
    QApplication::processEvents();
    for (const QSize size : {QSize(640, 480), QSize(480, 320)}) {
        window.resize(size);
        QApplication::processEvents();
        assert(window.size() == size);
        assert(format->isVisible() && !parameters->isVisible());
    }
    toggle->click();
    assert(parameters->isVisible());
    toggle->click();
    const auto single = dir.filePath("one sample.rst");
    auto sample = fixture(1);
    sample.replace("data_labels=result", "data_labels=a");
    sample.replace("trace_function=2\ndrawtrace=TRUE", "trace_function=2\ndrawtrace=FALSE");
    writeFile(single, sample);
    assert(window.loadFile(single, &error) && window.traceCount() == 3);
    assert(metric("visibleTraceCount") == 2 && metric("lastSample") == 0);
    trigger("waveShowAll");
    assert(metric("visibleTraceCount") == 3 && window.exportWaveform(png));
}
