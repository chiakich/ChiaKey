// Writes bigrams.ckb. Tools and tests only: the engine never writes a store,
// and release stores come from the lexicon builder.

#ifndef Manjusri_BigramStoreWriter_h
#define Manjusri_BigramStoreWriter_h

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <algorithm>
#include <cmath>
#include <map>
#include <string>
#include <utility>
#include <vector>

#include "BigramStore.h"

namespace Manjusri {

class BigramStoreWriter {
 public:
  typedef std::pair<std::string, std::string> Entry;  // reading, text

  BigramStoreWriter(double scoreMin = -12.0, double scoreMax = 0.0)
      : m_scoreMin(scoreMin), m_scoreMax(scoreMax) {}

  // Add every entry before the first row: ids depend on the full entry set.
  void addEntry(const std::string& reading, const std::string& text) {
    m_ids[encode(reading, text)] = 0;
  }

  // False when either side is not an entry. Scores outside the range are
  // clamped; a repeated pair keeps its highest score.
  bool addRow(const std::string& previousReading,
              const std::string& previousText,
              const std::string& currentReading, const std::string& currentText,
              double score) {
    assignIDs();
    std::map<std::string, uint32_t>::const_iterator previous =
        m_ids.find(encode(previousReading, previousText));
    std::map<std::string, uint32_t>::const_iterator current =
        m_ids.find(encode(currentReading, currentText));
    if (previous == m_ids.end() || current == m_ids.end()) return false;

    const uint64_t key =
        ((uint64_t)previous->second << 24) | (uint64_t)current->second;
    m_rows.push_back(std::make_pair(key, quantize(score)));
    return true;
  }

  size_t entryCount() const { return m_ids.size(); }
  size_t rowCount() const { return m_rows.size(); }

  bool write(const std::string& path, const std::string& pairingID,
             std::string* error = 0) {
    assignIDs();
    if (m_ids.size() > (size_t)BigramStore::c_maxEntryCount)
      return fail(error, "too many entries");
    if (pairingID.size() != (size_t)BigramStore::c_pairingIDSize)
      return fail(error, "pairing id must be 16 bytes");

    std::sort(m_rows.begin(), m_rows.end());
    std::vector<uint32_t> rows;
    std::vector<uint32_t> rowOffsets(m_ids.size() + 1, 0);
    for (size_t i = 0; i < m_rows.size(); ++i) {
      // sorted ascending, so the last of a run of equal keys is the highest
      if (i + 1 < m_rows.size() && m_rows[i + 1].first == m_rows[i].first)
        continue;
      const uint32_t previous = (uint32_t)(m_rows[i].first >> 24);
      const uint32_t current = (uint32_t)(m_rows[i].first & 0xffffff);
      rows.push_back((current << BigramStore::c_scoreBits) | m_rows[i].second);
      ++rowOffsets[previous + 1];
    }
    for (size_t i = 1; i < rowOffsets.size(); ++i)
      rowOffsets[i] += rowOffsets[i - 1];

    std::string strings;
    std::vector<uint32_t> entryOffsets;
    for (std::map<std::string, uint32_t>::const_iterator it = m_ids.begin();
         it != m_ids.end(); ++it) {
      entryOffsets.push_back((uint32_t)strings.size());
      strings += it->first;
    }
    entryOffsets.push_back((uint32_t)strings.size());

    const uint64_t offsetsLength = (uint64_t)entryOffsets.size() * 4;
    const uint64_t entryOffsetsAt = BigramStore::c_headerSize;
    const uint64_t stringsAt = entryOffsetsAt + offsetsLength;
    const uint64_t rowOffsetsAt = (stringsAt + strings.size() + 3) & ~(uint64_t)3;
    const uint64_t rowsAt = rowOffsetsAt + offsetsLength;
    const uint64_t fileSize = rowsAt + (uint64_t)rows.size() * 4;
    if (fileSize > 0xffffffffULL) return fail(error, "store is too large");

    std::vector<uint8_t> header(BigramStore::c_headerSize, 0);
    memcpy(&header[0], "CKB2", 4);
    put(header, 4, BigramStore::c_formatVersion);
    memcpy(&header[8], pairingID.data(), BigramStore::c_pairingIDSize);
    put(header, 24, (uint32_t)m_ids.size());
    put(header, 28, (uint32_t)rows.size());
    const float scoreMin = (float)m_scoreMin, scoreMax = (float)m_scoreMax;
    memcpy(&header[32], &scoreMin, 4);
    memcpy(&header[36], &scoreMax, 4);
    put(header, 40, (uint32_t)entryOffsetsAt);
    put(header, 44, (uint32_t)stringsAt);
    put(header, 48, (uint32_t)strings.size());
    put(header, 52, (uint32_t)rowOffsetsAt);
    put(header, 56, (uint32_t)rowsAt);
    put(header, 60, (uint32_t)fileSize);

    FILE* file = fopen(path.c_str(), "wb");
    if (!file) return fail(error, "cannot create file");
    static const char padding[4] = {0, 0, 0, 0};
    bool ok = writeAll(file, &header[0], header.size()) &&
              writeAll(file, &entryOffsets[0], entryOffsets.size() * 4) &&
              writeAll(file, strings.data(), strings.size()) &&
              writeAll(file, padding,
                       (size_t)(rowOffsetsAt - stringsAt - strings.size())) &&
              writeAll(file, &rowOffsets[0], rowOffsets.size() * 4) &&
              writeAll(file, rows.empty() ? 0 : &rows[0], rows.size() * 4);
    ok = (fclose(file) == 0) && ok;
    return ok ? true : fail(error, "write failed");
  }

 protected:
  static bool fail(std::string* error, const char* message) {
    if (error) *error = message;
    return false;
  }

  static std::string encode(const std::string& reading,
                            const std::string& text) {
    std::string entry = reading;
    entry.push_back('\0');
    entry += text;
    entry.push_back('\0');
    return entry;
  }

  static void put(std::vector<uint8_t>& buffer, size_t at, uint32_t value) {
    memcpy(&buffer[at], &value, 4);
  }

  static bool writeAll(FILE* file, const void* data, size_t length) {
    return !length || fwrite(data, 1, length, file) == length;
  }

  uint16_t quantize(double score) const {
    const double levels = (double)((1u << BigramStore::c_scoreBits) - 1);
    if (!(score > m_scoreMin)) return 0;
    if (score >= m_scoreMax) return (uint16_t)levels;
    return (uint16_t)std::floor(
        (score - m_scoreMin) / (m_scoreMax - m_scoreMin) * levels + 0.5);
  }

  // std::map orders the encoded entries bytewise, which is the store's order.
  void assignIDs() {
    if (m_assigned == m_ids.size()) return;
    uint32_t id = 0;
    for (std::map<std::string, uint32_t>::iterator it = m_ids.begin();
         it != m_ids.end(); ++it)
      it->second = id++;
    m_assigned = m_ids.size();
    m_rows.clear();
  }

  double m_scoreMin;
  double m_scoreMax;
  std::map<std::string, uint32_t> m_ids;
  size_t m_assigned = (size_t)-1;
  std::vector<std::pair<uint64_t, uint16_t> > m_rows;
};

}  // namespace Manjusri

#endif
