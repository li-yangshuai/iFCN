#pragma once

#include <mapping/io/ifcnGeometry.h>
#include <istream>
#include <regex>

namespace fcngraph {

// Match the Qt reader's trimming before testing section and algorithm tags.
// An indented header must not bypass the Large netlist and clock checks.
inline bool readIfcnLine(std::istream &input, std::string &line)
{
    while (std::getline(input, line)) {
        const auto begin = line.find_first_not_of(" \t\r\n");
        if (begin == std::string::npos) continue;
        if (begin) line.erase(0, begin);
        line.resize(line.find_last_not_of(" \t\r\n") + 1);
        return true;
    }
    return false;
}

// The metrics and energy tools must interpret the same tile map. A periodic
// layout can be checked in constant space when only metrics are requested.
class IfcnTilePhases
{
public:
    explicit IfcnTilePhases(std::map<position, int> &values) : phases(values) {}

    bool readHeader(const std::string &line)
    {
        if (line.empty() || line.front() != '#') return false;
        std::smatch metadataMatch;
        static const std::regex codecKeyPattern(R"(^\s*#\s*phase\s+codec\b.*$)", std::regex::icase);
        static const std::regex codecPhaseCountPattern(R"(phase_count\s*=\s*(\d+))");
        static const std::regex codecBlockSizePattern(R"(block_size\s*=\s*(\d+))");
        static const std::regex codecEncodingPattern(R"(encoding\s*=\s*([A-Za-z0-9_]+))");
        static const std::regex legacyCountPattern(R"(^\s*#phase count:\s*([34])\s*$)");
        static const std::regex legacyBlockPattern(R"(^\s*#block size:\s*(3|4)x\1\s*$)");
        static const std::regex legacyOriginPattern(R"(^\s*#absolute bbox:\s*\((\d+),(\d+)\).*$)");
        if (line.rfind("#phase count:", 0) == 0) {
            if (!std::regex_match(line, metadataMatch, legacyCountPattern) || declaredPhaseCount)
                throw std::runtime_error("invalid or duplicate IFCN phase count");
            declaredPhaseCount = std::stoi(metadataMatch[1]);
        }
        if (std::regex_match(line, metadataMatch, legacyBlockPattern))
            legacyBlockSize = std::stoi(metadataMatch[1]);
        else if (line.rfind("#block size:", 0) == 0)
            throw std::runtime_error("invalid legacy phase block size");
        if (std::regex_match(line, metadataMatch, legacyOriginPattern)) {
            const auto x = std::stoull(metadataMatch[1]), y = std::stoull(metadataMatch[2]);
            if (x > std::numeric_limits<unsigned int>::max() || y > std::numeric_limits<unsigned int>::max())
                throw std::runtime_error("legacy phase origin is out of range");
            legacyOriginX = static_cast<unsigned int>(x);
            legacyOriginY = static_cast<unsigned int>(y);
        }

        if (std::regex_match(line, codecKeyPattern)) {
            if (phaseCodecSeen || packedPhasesSeen || !phases.empty()) {
                throw std::runtime_error("duplicate or late phase codec declaration");
            }
            if (!std::regex_search(line, metadataMatch, codecPhaseCountPattern)) {
                throw std::runtime_error("phase codec requires phase_count");
            }
            codecPhaseCount = std::stoi(metadataMatch[1].str());
            if (!std::regex_search(line, metadataMatch, codecBlockSizePattern)) {
                throw std::runtime_error("phase codec requires block_size");
            }
            codecBlockSize = std::stoi(metadataMatch[1].str());
            if ((codecPhaseCount != 3 && codecPhaseCount != 4) ||
                (codecBlockSize != 3 && codecBlockSize != 4)) {
                throw std::runtime_error("phase codec phase_count and block_size must be 3 or 4");
            }
            if (!std::regex_search(line, metadataMatch, codecEncodingPattern)) {
                throw std::runtime_error("unsupported phase codec encoding");
            }
            periodic = metadataMatch[1].str() == "periodic_hex_2bit_row_major";
            if (periodic) {
                if (codecBlockSize != codecPhaseCount)
                    throw std::runtime_error("periodic phase block_size must equal phase_count");
            } else if (metadataMatch[1].str() != "packed_hex_2bit_row_major") {
                throw std::runtime_error("unsupported phase codec encoding");
            }
            phaseCodecSeen = true;
            packedPhasesSeen = true;
            return true;
        }
        return false;
    }

    static bool readTrace(const std::string &line, bool &exact)
    {
        if (line.front() != '#') return false;
        static const std::regex physicalPhaseTracePattern(
            R"(^\s*#\s*physical\s+phase\s+trace\s*:\s*layer_aware_xyz\s*$)",
            std::regex::icase);
        static const std::regex physicalPhaseTraceKeyPattern(
            R"(^\s*#\s*physical\s+phase\s+trace\b.*$)", std::regex::icase);
        if (std::regex_match(line, physicalPhaseTracePattern)) {
            if (exact) {
                throw std::runtime_error(
                    "duplicate IFCN physical phase trace declaration");
            }
            exact = true;
            return true;
        }
        if (std::regex_match(line, physicalPhaseTraceKeyPattern)) {
            throw std::runtime_error(
                "malformed or unsupported IFCN physical phase trace declaration");
        }
        return false;
    }

    bool readPhysical(const std::string &line, std::string &section, IfcnLargeWaveMetadata &wave,
                      std::map<std::tuple<unsigned, unsigned, int>, int> &values)
    {
        if (section != "physical_phase" && line.front() != '#') return false;
        std::smatch metadataMatch;
        static const std::regex physicalPhaseSectionPattern(
            R"(^\s*#\s*physical\s+phase\s+map\s*$)", std::regex::icase);
        static const std::regex physicalPhaseSectionKeyPattern(
            R"(^\s*#\s*physical\s+phase\s+map\b.*$)", std::regex::icase);
        static const std::regex physicalPhasePattern(
            R"(^\s*\((\d+)\s*,\s*(\d+)\s*,\s*(\d+)\)\s*:\s*(\d+)\s*;\s*$)");
        if (std::regex_match(line, physicalPhaseSectionPattern)) {
            if (section == "physical_phase") {
                if (physicalPhaseEntryCount == 0) {
                    throw std::runtime_error(
                        "IFCN physical phase map section contains no entries");
                }
                section.clear();
            } else {
                if (!section.empty()) {
                    throw std::runtime_error(
                        "IFCN physical phase map starts before the current section is closed");
                }
                if (physicalPhaseSectionSeen) {
                    throw std::runtime_error(
                        "duplicate IFCN physical phase map section");
                }
                physicalPhaseSectionSeen = true;
                section = "physical_phase";
            }
            return true;
        }
        if (std::regex_match(line, physicalPhaseSectionKeyPattern)) {
            throw std::runtime_error("malformed IFCN physical phase map section marker");
        }
        if (section == "physical_phase") {
            if (line.front() == '#') {
                std::string lowered = line;
                std::transform(lowered.begin(), lowered.end(), lowered.begin(),
                               [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
                if (lowered.rfind("#nodes info", 0) == 0 ||
                    lowered.rfind("#paths info", 0) == 0 ||
                    lowered.rfind("#phase map", 0) == 0 ||
                    lowered.rfind("#encoded phase map", 0) == 0 ||
                    lowered.rfind("#phase codec", 0) == 0 ||
                    lowered.rfind("#physical phase trace", 0) == 0 ||
                    lowered.rfind("#phase granularity", 0) == 0 ||
                    lowered.rfind("#mapping mode", 0) == 0 ||
                    lowered.rfind("#iteration_distance", 0) == 0 ||
                    lowered.rfind("#iteration distance", 0) == 0) {
                    throw std::runtime_error(
                        "IFCN physical phase map section is not closed");
                }
                return true;
            }

            if (!std::regex_match(line, metadataMatch, physicalPhasePattern)) {
                throw std::runtime_error(
                    "malformed IFCN physical phase map entry: " + line);
            }
            const unsigned long long x = std::stoull(metadataMatch[1].str());
            const unsigned long long y = std::stoull(metadataMatch[2].str());
            const unsigned long long layer = std::stoull(metadataMatch[3].str());
            const unsigned long long phase = std::stoull(metadataMatch[4].str());
            if (x > std::numeric_limits<unsigned int>::max() ||
                y > std::numeric_limits<unsigned int>::max()) {
                throw std::runtime_error(
                    "IFCN physical phase map coordinate is out of range");
            }
            if (layer > 2) {
                throw std::runtime_error(
                    "IFCN physical phase map layer is out of range (expected 0..2)");
            }
            if (phase > 3) {
                throw std::runtime_error(
                    "IFCN physical phase is out of range (expected 0..3)");
            }
            wave.observePhysical(static_cast<unsigned>(x), static_cast<unsigned>(y), static_cast<int>(phase));
            const auto key = std::make_tuple(static_cast<unsigned>(x), static_cast<unsigned>(y),
                                             static_cast<int>(layer));
            const auto [entry, inserted] = values.emplace(key, static_cast<int>(phase));
            if (!inserted && entry->second != static_cast<int>(phase))
                throw std::runtime_error("conflicting duplicate IFCN physical phase map entry");
            ++physicalPhaseEntryCount;
            return true;
        }
        return false;
    }

    bool toggle(const std::string &line, std::string &section)
    {
        if (line.rfind("#phase map", 0) == 0 ||
            line.rfind("#encoded phase map", 0) == 0) {
            const bool encoded = line.rfind("#encoded phase map", 0) == 0;
            if (phaseMapSeen && (section != "phase" || encoded != legacyEncodedPhaseMap))
                throw std::runtime_error("duplicate or mismatched IFCN phase map section");
            phaseMapSeen = true;
            legacyEncodedPhaseMap = encoded;
            section = (section == "phase") ? "" : "phase";
            return true;
        }
        return false;
    }

    void readLine(const std::string &line, const IfcnLargeWaveMetadata &wave)
    {
        static const std::regex packedTilePattern(
            R"((?:(tile)\s*)?\(\s*(\d+)\s*,\s*(\d+)\s*\)\s*:\s*(?:0[xX])?([0-9a-fA-F]+)\s*;)",
            std::regex::icase);
        static const std::regex packedTileKeyPattern(R"(^\s*tile\b.*$)", std::regex::icase);
        if (std::regex_match(line, packedTileKeyPattern) ||
            (line.find('#') == std::string::npos &&
             (line.find("0x") != std::string::npos || line.find("0X") != std::string::npos))) {
            std::size_t end = 0;
            bool any = false;
            const auto blank = [](const std::string &value) {
                return std::all_of(value.begin(), value.end(), [](unsigned char c) { return std::isspace(c); });
            };
            for (auto it = std::sregex_iterator(line.begin(), line.end(), packedTilePattern);
                 it != std::sregex_iterator(); ++it) {
                const auto &tile = *it;
                if (!blank(line.substr(end, tile.position() - end)))
                    throw std::runtime_error("malformed packed phase tile: " + line);
                end = tile.position() + tile.length();
                any = true;
                const bool legacy = tile[1].str().empty();
                if (legacy && (!legacyEncodedPhaseMap || phaseCodecSeen))
                    throw std::runtime_error("packed phase entry requires a tile(x,y) prefix");
                const int count = legacy ? declaredPhaseCount.value_or(4) : codecPhaseCount;
                const int size = legacy ? (legacyBlockSize ? legacyBlockSize : count) : codecBlockSize;
                if (size != 3 && size != 4) throw std::runtime_error("invalid phase block size");
                // Large may declare its absolute origin before the algorithm tag.
                const auto originX = legacy ? (wave.enabled ? wave.originX : legacyOriginX) : 0U;
                const auto originY = legacy ? (wave.enabled ? wave.originY : legacyOriginY) : 0U;
                const auto tileX = std::stoull(tile[2].str()), tileY = std::stoull(tile[3].str());
                if (periodic) {
                    if (tileX != 0 || tileY != 0 || !phasePeriod.empty())
                        throw std::runtime_error("periodic phase map requires exactly one tile(0,0)");
                    if (tile[4].length() != 2 * size)
                        throw std::runtime_error("periodic phase matrix requires one byte per row");
                    phasePeriod = phase_codec::decodePackedHexToMatrix(tile[4].str(), count, size);
                    continue;
                }
                const auto maximum = std::numeric_limits<unsigned int>::max();
                if (originX > maximum - size + 1ULL || originY > maximum - size + 1ULL ||
                    tileX > (maximum - originX - size + 1ULL) / size ||
                    tileY > (maximum - originY - size + 1ULL) / size)
                    throw std::runtime_error("packed phase tile coordinate is out of range");
                const auto matrix = phase_codec::decodePackedHexToMatrix(tile[4].str(), count, size);
                for (int row = 0; row < size; ++row) {
                    for (int column = 0; column < size; ++column) {
                        const position coordinate{
                            static_cast<unsigned int>(tileX * size + column + originX),
                            static_cast<unsigned int>(tileY * size + row + originY)};
                        if (!phases.emplace(coordinate, matrix[row][column]).second)
                            throw std::runtime_error("duplicate or overlapping packed phase tile");
                    }
                }
            }
            if (!any || !blank(line.substr(end))) throw std::runtime_error("malformed packed phase tile: " + line);
            packedPhasesSeen = true;
            return;
        }
        if (packedPhasesSeen || legacyEncodedPhaseMap)
            throw std::runtime_error("mixed or malformed packed phase map entry");
        IfcnGeometryLine(line).expandedPhases(
            declaredPhaseCount.value_or(4), [&](position pos, int phase) {
                if (!phases.emplace(pos, phase).second)
                    throw std::runtime_error("duplicate phase entry");
            });
    }

    void finish(const std::string &section, const IfcnLargeWaveMetadata &wave)
    {
        if (section == "physical_phase") {
            throw std::runtime_error("IFCN physical phase map section is not closed");
        }
        if (wave.enabled && wave.phaseMarkers && !phaseMapSeen)
            throw std::runtime_error("Invalid 2DDWave phase map section");
        if (wave.enabled && !phaseMapSeen && !phaseCodecSeen) {
            phasePeriod = wave.implicitPeriod();
            periodic = true;
        }
        wave.validateClock(codecPhaseCount, periodic ? &phasePeriod : nullptr);
        if (section == "phase") throw std::runtime_error("IFCN phase map section is not closed");
        if (phaseCodecSeen && declaredPhaseCount && *declaredPhaseCount != codecPhaseCount)
            throw std::runtime_error("phase codec conflicts with IFCN phase count");
        if (periodic && phasePeriod.empty())
            throw std::runtime_error("periodic phase map is missing tile(0,0)");
    }

    void validate(const std::map<int, IfcnObservationNode> &nodes,
                  const std::map<std::pair<int, int>, std::vector<position>> &routes,
                  const IfcnLargeWaveMetadata &wave, bool requireExplicit,
                  bool materializePeriod = true)
    {
        // Older combinational IFCNs may omit the entire phase section. An
        // explicitly supplied map must cover every occupied tile.
        if (periodic || packedPhasesSeen || legacyEncodedPhaseMap ||
            (phaseMapSeen && (wave.enabled || requireExplicit))) {
            if (periodic && !materializePeriod) return;
            auto clock = wave.physicalClock;
            const auto requirePhase = [&](const position &tile) {
                // The period is already anchored to the file's origin. Only
                // materialize occupied tiles, including every ordered route step.
                if (periodic) {
                    const auto &row = phasePeriod[tile.second % codecBlockSize];
                    phases.emplace(tile, row[tile.first % codecBlockSize]);
                    return;
                }
                const auto entry = phases.find(tile);
                if (entry == phases.end()) {
                    throw std::runtime_error("IFCN phase map is missing occupied tile (" +
                                             std::to_string(tile.first) + "," +
                                             std::to_string(tile.second) + ")");
                }
                if (wave.enabled && !clock.matches(tile.first, tile.second, entry->second))
                    throw std::runtime_error("Invalid 2DDWave clock template at (" +
                                             std::to_string(tile.first) + "," +
                                             std::to_string(tile.second) + ")");
            };
            for (const auto &[index, node] : nodes) {
                (void)index;
                requirePhase(node.pos);
            }
            for (const auto &[edge, path] : routes) {
                (void)edge;
                for (const position &tile : path) requirePhase(tile);
            }
        }
    }

private:
    std::map<position, int> &phases;
    int codecPhaseCount = 4;
    int codecBlockSize = 4;
    bool physicalPhaseSectionSeen = false;
    std::size_t physicalPhaseEntryCount = 0;
    bool phaseMapSeen = false;
    bool packedPhasesSeen = false;
    bool phaseCodecSeen = false;
    bool periodic = false;
    phase_codec::PhaseMatrix phasePeriod;
    bool legacyEncodedPhaseMap = false;
    std::optional<int> declaredPhaseCount;
    int legacyBlockSize = 0;
    unsigned int legacyOriginX = 0, legacyOriginY = 0;
};

} // namespace fcngraph
