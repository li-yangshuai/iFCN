#pragma once

#include <QString>

class MolecularPage;

namespace chatfcn {
// Plain text for the local preview and, on request, the same model attachment.
QString molecularReport(const MolecularPage *page);
}
