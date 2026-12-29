#pragma once

#include <QByteArray>
#include <QtGlobal>

namespace mol::fpga
{

// Steady-state Boolean readout. PIi and POi occupy bit i. Delay controls
// affect which frame arrives at a given cycle, never this static result.
// When supplied, lutOutputs stores each bank's eight results at bits 8*bank..8*bank+7.
quint32 evaluateArray32(const QByteArray &hex, quint32 inputs, quint32 *lutOutputs = nullptr);

// Banks 0..3 end in groups of four logical lanes A0, A1, B and P.
// Bank 4 ends at PO0..31. Bank inputs are PI0..31 in bank 0 and
// previous LUT outputs 0..7 followed by Z constants 8..31 otherwise.
int array32Source(const QByteArray &hex, int bank, int destination);

// Modify the five selectors on the unique butterfly path. Shared selectors
// may also feed other destinations. Tap settings remain untouched.
void routeArray32(QByteArray &hex, int bank, int source, int destination);

// Compare all 96 LUT inputs with the fixed array's matched tap schedule.
int array32DelayMismatches(const QByteArray &hex);
void alignArray32Delays(QByteArray &hex);
// Realign taps whose target changed, leaving unrelated manual tap overrides intact.
void updateRouteDelays(QByteArray &hex, const QByteArray &before);
QByteArray blankArray32();

} // namespace mol::fpga
