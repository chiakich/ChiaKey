// Writes chars.ckc and trigrams.ckt. Tools and tests only: the engine never
// writes a store.

#ifndef Manjusri_ContextStoreWriter_h
#define Manjusri_ContextStoreWriter_h

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <algorithm>
#include <cmath>
#include <map>
#include <string>
#include <utility>
#include <vector>

#include "ContextStores.h"

namespace Manjusri {

class ContextStoreWriterBase {
 public:
  // Rounded to float as the header stores them, so writer and reader quantize
  // against the same endpoints.
  ContextStoreWriterBase(double scoreMin, double scoreMax)
      : m_scoreMin((float)scoreMin), m_scoreMax((float)scoreMax) {}

 protected:
  static bool fail(std::string* error, const char* message) {
    if (error) *error = message;
    return false;
  }

  static void put(std::vector<uint8_t>& buffer, size_t at, uint32_t value) {
    memcpy(&buffer[at], &value, 4);
  }

  bool usableRange(std::string* error) const {
    if (!std::isfinite(m_scoreMin) || !std::isfinite(m_scoreMax) ||
        !(m_scoreMin < m_scoreMax))
      return fail(error, "bad score range");
    return true;
  }

  std::vector<uint8_t> header(const char* magic, const std::string& pairingID,
                              size_t scoreMinAt) const {
    std::vector<uint8_t> bytes(ContextStoreBase::c_headerSize, 0);
    memcpy(&bytes[0], magic, 4);
    put(bytes, 4, ContextStoreBase::c_formatVersion);
    memcpy(&bytes[8], pairingID.data(), ContextStoreBase::c_pairingIDSize);
    const float scoreMin = (float)m_scoreMin, scoreMax = (float)m_scoreMax;
    memcpy(&bytes[scoreMinAt], &scoreMin, 4);
    memcpy(&bytes[scoreMinAt + 4], &scoreMax, 4);
    return bytes;
  }

  // Scores outside the range are clamped.
  uint8_t quantize(double score) const {
    if (!(score > m_scoreMin)) return 0;
    if (score >= m_scoreMax) return 255;
    return (uint8_t)std::floor(
        (score - m_scoreMin) / (m_scoreMax - m_scoreMin) * 255.0 + 0.5);
  }

  static bool writeFile(const std::string& path,
                        const std::vector<std::pair<const void*, size_t> >& parts,
                        std::string* error) {
    FILE* file = fopen(path.c_str(), "wb");
    if (!file) return fail(error, "cannot create file");
    bool ok = true;
    for (size_t i = 0; i < parts.size() && ok; ++i)
      ok = !parts[i].second ||
           fwrite(parts[i].first, 1, parts[i].second, file) == parts[i].second;
    ok = (fclose(file) == 0) && ok;
    return ok ? true : fail(error, "write failed");
  }

  double m_scoreMin;
  double m_scoreMax;
};

class CharPairStoreWriter : public ContextStoreWriterBase {
 public:
  CharPairStoreWriter(double scoreMin = -3.0, double scoreMax = 3.0)
      : ContextStoreWriterBase(scoreMin, scoreMax) {}

  // False unless both sides are one character. A repeated pair keeps the last.
  bool add(const std::string& first, const std::string& second, double score) {
    if (!ContextScoring::IsOneCharacter(first) ||
        !ContextScoring::IsOneCharacter(second))
      return false;
    m_pairs[CharPairStore::Key(ContextScoring::FirstCodePoint(first),
                               ContextScoring::FirstCodePoint(second))] =
        quantize(score);
    return true;
  }

  size_t pairCount() const { return m_pairs.size(); }

  bool write(const std::string& path, const std::string& pairingID,
             std::string* error = 0) const {
    if (pairingID.size() != (size_t)ContextStoreBase::c_pairingIDSize)
      return fail(error, "pairing id must be 16 bytes");
    if (!usableRange(error)) return false;
    const uint64_t fileSize =
        ContextStoreBase::c_headerSize + (uint64_t)m_pairs.size() * 9;
    if (fileSize > 0xffffffffULL) return fail(error, "store is too large");

    std::vector<uint64_t> keys;
    std::vector<uint8_t> scores;
    for (std::map<uint64_t, uint8_t>::const_iterator it = m_pairs.begin();
         it != m_pairs.end(); ++it) {
      keys.push_back(it->first);
      scores.push_back(it->second);
    }
    std::vector<uint8_t> head = header("CKC1", pairingID, 28);
    put(head, 24, (uint32_t)keys.size());
    put(head, 36, (uint32_t)fileSize);

    std::vector<std::pair<const void*, size_t> > parts;
    parts.push_back(std::make_pair((const void*)&head[0], head.size()));
    parts.push_back(std::make_pair(
        (const void*)(keys.empty() ? 0 : &keys[0]), keys.size() * 8));
    parts.push_back(std::make_pair(
        (const void*)(scores.empty() ? 0 : &scores[0]), scores.size()));
    return writeFile(path, parts, error);
  }

 private:
  std::map<uint64_t, uint8_t> m_pairs;
};

class TrigramStoreWriter : public ContextStoreWriterBase {
 public:
  TrigramStoreWriter(double scoreMin = -2.0, double scoreMax = 2.0)
      : ContextStoreWriterBase(scoreMin, scoreMax) {}

  // False when a word is empty or holds a NUL. A repeated triple keeps the last.
  bool add(const std::string& q, const std::string& p, const std::string& t,
           double score) {
    if (!usable(q) || !usable(p) || !usable(t)) return false;
    m_triples[Triple(q, p, t)] = quantize(score);
    return true;
  }

  size_t rowCount() const { return m_triples.size(); }

  bool write(const std::string& path, const std::string& pairingID,
             std::string* error = 0) const {
    if (pairingID.size() != (size_t)ContextStoreBase::c_pairingIDSize)
      return fail(error, "pairing id must be 16 bytes");
    if (!usableRange(error)) return false;

    // std::map orders words bytewise, which is the store's order.
    std::map<std::string, uint32_t> ids;
    for (TripleMap::const_iterator it = m_triples.begin();
         it != m_triples.end(); ++it) {
      ids[it->first.q] = 0;
      ids[it->first.p] = 0;
      ids[it->first.t] = 0;
    }
    if (ids.size() > (size_t)TrigramStore::c_maxWordCount)
      return fail(error, "too many words");
    std::string strings;
    std::vector<uint32_t> wordOffsets;
    uint32_t next = 0;
    for (std::map<std::string, uint32_t>::iterator it = ids.begin();
         it != ids.end(); ++it) {
      it->second = next++;
      wordOffsets.push_back((uint32_t)strings.size());
      strings += it->first;
      strings.push_back('\0');
    }
    wordOffsets.push_back((uint32_t)strings.size());

    std::vector<std::pair<uint64_t, uint32_t> > rows;  // (q << 24 | p), t << 8 | score
    for (TripleMap::const_iterator it = m_triples.begin();
         it != m_triples.end(); ++it)
      rows.push_back(std::make_pair(
          ((uint64_t)ids[it->first.q] << 24) | ids[it->first.p],
          (ids[it->first.t] << 8) | it->second));
    std::sort(rows.begin(), rows.end());

    std::vector<uint32_t> prefixStarts(ids.size() + 1, 0);
    std::vector<uint32_t> prefixWords;
    std::vector<uint32_t> rowStarts;
    std::vector<uint32_t> packed;
    for (size_t i = 0; i < rows.size(); ++i) {
      if (!i || rows[i].first != rows[i - 1].first) {
        ++prefixStarts[(rows[i].first >> 24) + 1];
        prefixWords.push_back((uint32_t)(rows[i].first & 0xffffff));
        rowStarts.push_back((uint32_t)packed.size());
      }
      packed.push_back(rows[i].second);
    }
    rowStarts.push_back((uint32_t)packed.size());
    for (size_t i = 1; i < prefixStarts.size(); ++i)
      prefixStarts[i] += prefixStarts[i - 1];

    const uint64_t stringsAt =
        ContextStoreBase::c_headerSize + (uint64_t)wordOffsets.size() * 4;
    const uint64_t padding = ((stringsAt + strings.size() + 3) & ~(uint64_t)3) -
                             (stringsAt + strings.size());
    const uint64_t fileSize = stringsAt + strings.size() + padding +
                              (uint64_t)prefixStarts.size() * 4 +
                              (uint64_t)prefixWords.size() * 4 +
                              (uint64_t)rowStarts.size() * 4 +
                              (uint64_t)packed.size() * 4;
    if (fileSize > 0xffffffffULL) return fail(error, "store is too large");

    std::vector<uint8_t> head = header("CKT1", pairingID, 36);
    put(head, 24, (uint32_t)ids.size());
    put(head, 28, (uint32_t)prefixWords.size());
    put(head, 32, (uint32_t)packed.size());
    put(head, 44, (uint32_t)strings.size());
    put(head, 48, (uint32_t)fileSize);

    static const char zeros[4] = {0, 0, 0, 0};
    std::vector<std::pair<const void*, size_t> > parts;
    parts.push_back(std::make_pair((const void*)&head[0], head.size()));
    appendSection(parts, wordOffsets);
    parts.push_back(std::make_pair((const void*)strings.data(), strings.size()));
    parts.push_back(std::make_pair((const void*)zeros, (size_t)padding));
    appendSection(parts, prefixStarts);
    appendSection(parts, prefixWords);
    appendSection(parts, rowStarts);
    appendSection(parts, packed);
    return writeFile(path, parts, error);
  }

 private:
  struct Triple {
    std::string q, p, t;
    Triple(const std::string& q_, const std::string& p_, const std::string& t_)
        : q(q_), p(p_), t(t_) {}
    bool operator<(const Triple& other) const {
      if (q != other.q) return q < other.q;
      if (p != other.p) return p < other.p;
      return t < other.t;
    }
  };
  typedef std::map<Triple, uint8_t> TripleMap;

  static bool usable(const std::string& word) {
    return !word.empty() && word.find('\0') == std::string::npos;
  }

  static void appendSection(std::vector<std::pair<const void*, size_t> >& parts,
                  const std::vector<uint32_t>& values) {
    parts.push_back(std::make_pair(
        (const void*)(values.empty() ? 0 : &values[0]), values.size() * 4));
  }

  TripleMap m_triples;
};

}  // namespace Manjusri

#endif
