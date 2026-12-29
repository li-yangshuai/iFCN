#pragma once

#include <QByteArray>
#include <QVector>
#include <atomic>

namespace mol::fpga
{
// One word per clock cycle, PIi / POi at bit i. Output i is sampled at
// cycle i + array32().latency, including when programmed taps misalign.
// At cycle zero all tile outputs start low. Configuration pins stay fixed,
// and PI words after the last frame are zero. Supply surrounding guard
// frames to test a stream embedded in a longer sequence.
QVector<quint32> replayArray32(const QByteArray &hex, const QVector<quint32> &inputs,
                               const std::atomic_bool *cancel = nullptr);
} // namespace mol::fpga
