// Read-only memory-mapped context stores of a format 3 package: character pair
// scores (chars.ckc) and word trigram bonuses (trigrams.ckt).
// Format: Docs/LexiconV2Contract.md.

#ifndef Manjusri_ContextStores_h
#define Manjusri_ContextStores_h

#include <stdint.h>
#include <string.h>

#include <cmath>
#include <string>

#include "MappedFile.h"

namespace Manjusri {

class ContextStoreBase {
 public:
  enum { c_headerSize = 64, c_formatVersion = 1, c_pairingIDSize = 16 };

  ContextStoreBase() : m_data(0), m_size(0), m_scoreMin(0), m_scoreStep(0) {
    memset(m_pairingID, 0, sizeof(m_pairingID));
  }

  bool isOpen() const { return m_data != 0; }
  std::string pairingID() const {
    return std::string(reinterpret_cast<const char*>(m_pairingID),
                       c_pairingIDSize);
  }

 protected:
  static bool fail(std::string* error, const char* message) {
    if (error) *error = message;
    return false;
  }

  // memcpy, not a pointer cast: the mapping is only byte-aligned as far as the
  // language is concerned. Every supported target is little-endian.
  static uint32_t u32(const uint8_t* base, size_t index) {
    uint32_t value;
    memcpy(&value, base + index * 4, 4);
    return value;
  }

  static uint64_t u64(const uint8_t* base, size_t index) {
    uint64_t value;
    memcpy(&value, base + index * 8, 8);
    return value;
  }

  static float f32(const uint8_t* at) {
    float value;
    memcpy(&value, at, 4);
    return value;
  }

  static uint64_t align4(uint64_t value) { return (value + 3) & ~(uint64_t)3; }

  bool mapAndCheckHeader(const std::string& path, const char* magic,
                         size_t scoreMinAt, std::string* error) {
    if (!m_file.open(path, error)) return false;
    m_data = m_file.data();
    m_size = m_file.size();
    if (m_size < c_headerSize) return fail(error, "file is too small");
    if (memcmp(m_data, magic, 4)) return fail(error, "bad magic");
    if (u32(m_data, 1) != c_formatVersion)
      return fail(error, "unsupported format version");
    memcpy(m_pairingID, m_data + 8, c_pairingIDSize);

    const float scoreMin = f32(m_data + scoreMinAt);
    const float scoreMax = f32(m_data + scoreMinAt + 4);
    if (!std::isfinite(scoreMin) || !std::isfinite(scoreMax) ||
        !(scoreMin < scoreMax))
      return fail(error, "bad score range");
    m_scoreMin = scoreMin;
    m_scoreStep = ((double)scoreMax - (double)scoreMin) / 255.0;
    return true;
  }

  void unmap() {
    m_file.close();
    m_data = 0;
    m_size = 0;
  }

  double score(uint8_t quantized) const {
    return m_scoreMin + m_scoreStep * (double)quantized;
  }

  const uint8_t* m_data;
  size_t m_size;
  double m_scoreMin;
  double m_scoreStep;
  uint8_t m_pairingID[c_pairingIDSize];
  MappedFile m_file;

 private:
  ContextStoreBase(const ContextStoreBase&);
  ContextStoreBase& operator=(const ContextStoreBase&);
};

// How well the last character of one word goes with the first of the next.
class CharPairStore : public ContextStoreBase {
 public:
  CharPairStore() : m_pairCount(0), m_keys(0), m_scores(0) {}
  ~CharPairStore() { close(); }

  // Header and size only; verify() is the full check.
  bool open(const std::string& path, std::string* error = 0) {
    close();
    if (!mapAndCheckHeader(path, "CKC1", 28, error) || !parseLayout(error)) {
      close();
      return false;
    }
    return true;
  }

  void close() {
    unmap();
    m_pairCount = 0;
  }

  size_t pairCount() const { return m_pairCount; }

  static uint64_t Key(uint32_t first, uint32_t second) {
    return ((uint64_t)first << 32) | second;
  }

  bool lookup(uint32_t first, uint32_t second, double& out) const {
    if (!m_data) return false;
    const uint64_t key = Key(first, second);
    uint32_t lo = 0, hi = m_pairCount;
    while (lo < hi) {
      const uint32_t mid = lo + (hi - lo) / 2;
      if (u64(m_keys, mid) < key)
        lo = mid + 1;
      else
        hi = mid;
    }
    if (lo >= m_pairCount || u64(m_keys, lo) != key) return false;
    out = score(m_scores[lo]);
    return true;
  }

  bool verify(std::string* error = 0) const {
    if (!m_data) return fail(error, "store is not open");
    for (uint32_t i = 0; i < m_pairCount; ++i) {
      const uint64_t key = u64(m_keys, i);
      if ((key >> 32) > 0x10ffff || (key & 0xffffffff) > 0x10ffff)
        return fail(error, "pair is not two code points");
      if (i && u64(m_keys, i - 1) >= key)
        return fail(error, "pairs are not strictly sorted");
    }
    return true;
  }

 private:
  bool parseLayout(std::string* error) {
    const uint64_t pairCount = u32(m_data, 6);
    const uint64_t fileSize = u32(m_data, 9);
    if (fileSize != c_headerSize + pairCount * 9 || fileSize != m_size)
      return fail(error, "section layout does not match the file");
    m_pairCount = (uint32_t)pairCount;
    m_keys = m_data + c_headerSize;
    m_scores = m_keys + pairCount * 8;
    return true;
  }

  uint32_t m_pairCount;
  const uint8_t* m_keys;
  const uint8_t* m_scores;
};

// log10 P(t | q p) - log10 P(t | p) for well-counted word triples.
class TrigramStore : public ContextStoreBase {
 public:
  enum { c_maxWordCount = 1 << 24 };
  static const uint32_t c_none = 0xffffffff;

  TrigramStore()
      : m_wordCount(0),
        m_prefixCount(0),
        m_rowCount(0),
        m_wordOffsets(0),
        m_strings(0),
        m_stringsLength(0),
        m_prefixStarts(0),
        m_prefixWords(0),
        m_rowStarts(0),
        m_rows(0) {}
  ~TrigramStore() { close(); }

  bool open(const std::string& path, std::string* error = 0) {
    close();
    if (!mapAndCheckHeader(path, "CKT1", 36, error) || !parseLayout(error)) {
      close();
      return false;
    }
    return true;
  }

  void close() {
    unmap();
    m_wordCount = m_prefixCount = m_rowCount = 0;
  }

  size_t wordCount() const { return m_wordCount; }
  size_t prefixCount() const { return m_prefixCount; }
  size_t rowCount() const { return m_rowCount; }

  uint32_t wordID(const std::string& word) const {
    if (!m_data || word.empty()) return c_none;
    uint32_t lo = 0, hi = m_wordCount;
    while (lo < hi) {
      const uint32_t mid = lo + (hi - lo) / 2;
      const int c = strcmp(wordAt(mid), word.c_str());
      if (!c) return mid;
      if (c < 0)
        lo = mid + 1;
      else
        hi = mid;
    }
    return c_none;
  }

  // Index of the (q, p) prefix, or c_none when no triple starts with it.
  uint32_t prefix(uint32_t q, uint32_t p) const {
    if (q >= m_wordCount || p >= m_wordCount) return c_none;
    uint32_t lo = u32(m_prefixStarts, q);
    uint32_t hi = u32(m_prefixStarts, q + 1);
    if (hi > m_prefixCount) hi = m_prefixCount;
    while (lo < hi) {
      const uint32_t mid = lo + (hi - lo) / 2;
      const uint32_t word = u32(m_prefixWords, mid);
      if (word == p) return mid;
      if (word < p)
        lo = mid + 1;
      else
        hi = mid;
    }
    return c_none;
  }

  bool lookup(uint32_t prefixIndex, uint32_t t, double& out) const {
    if (prefixIndex >= m_prefixCount || t >= m_wordCount) return false;
    uint32_t lo = u32(m_rowStarts, prefixIndex);
    uint32_t hi = u32(m_rowStarts, prefixIndex + 1);
    if (hi > m_rowCount) hi = m_rowCount;
    while (lo < hi) {
      const uint32_t mid = lo + (hi - lo) / 2;
      const uint32_t packed = u32(m_rows, mid);
      const uint32_t word = packed >> 8;
      if (word == t) {
        out = score((uint8_t)(packed & 0xff));
        return true;
      }
      if (word < t)
        lo = mid + 1;
      else
        hi = mid;
    }
    return false;
  }

  bool verify(std::string* error = 0) const {
    if (!m_data) return fail(error, "store is not open");

    uint32_t previous = 0;
    for (uint32_t i = 0; i <= m_wordCount; ++i) {
      const uint32_t offset = u32(m_wordOffsets, i);
      if (offset > m_stringsLength || offset < previous)
        return fail(error, "word offsets are not monotonic");
      if (i > 0) {
        if (offset == previous || memchr(m_strings + previous, 0,
                                         offset - previous) !=
                                      m_strings + offset - 1)
          return fail(error, "word is not one non-empty NUL-terminated string");
        if (offset - previous == 1)
          return fail(error, "word is empty");
      }
      if (i > 1 && strcmp(wordAt(i - 2), wordAt(i - 1)) >= 0)
        return fail(error, "words are not strictly sorted");
      previous = offset;
    }
    if (u32(m_wordOffsets, 0) != 0 || previous != m_stringsLength)
      return fail(error, "word offsets do not cover the string section");

    if (!checkRuns(m_prefixStarts, m_wordCount, m_prefixWords, m_prefixCount,
                   0, error))
      return false;
    return checkRuns(m_rowStarts, m_prefixCount, m_rows, m_rowCount, 8, error);
  }

 private:
  // Each run of `items` must hold word ids below the word count, strictly
  // increasing; `shift` drops the score byte of a packed row.
  bool checkRuns(const uint8_t* starts, uint32_t runCount, const uint8_t* items,
                 uint32_t itemCount, int shift, std::string* error) const {
    uint32_t previous = 0;
    for (uint32_t i = 0; i <= runCount; ++i) {
      const uint32_t offset = u32(starts, i);
      if (offset > itemCount || offset < previous)
        return fail(error, "run offsets are not monotonic");
      for (uint32_t k = previous; i > 0 && k < offset; ++k) {
        const uint32_t word = u32(items, k) >> shift;
        if (word >= m_wordCount)
          return fail(error, "run names a word that does not exist");
        if (k > previous && (u32(items, k - 1) >> shift) >= word)
          return fail(error, "run is not strictly sorted");
      }
      previous = offset;
    }
    if (u32(starts, 0) != 0 || previous != itemCount)
      return fail(error, "run offsets do not cover their section");
    return true;
  }

  bool parseLayout(std::string* error) {
    const uint64_t wordCount = u32(m_data, 6);
    const uint64_t prefixCount = u32(m_data, 7);
    const uint64_t rowCount = u32(m_data, 8);
    const uint64_t stringsLength = u32(m_data, 11);
    const uint64_t fileSize = u32(m_data, 12);
    if (wordCount > c_maxWordCount) return fail(error, "too many words");

    // One fixed order with no gaps but alignment after the strings, so the
    // counts alone give the layout.
    const uint64_t wordOffsetsAt = c_headerSize;
    const uint64_t stringsAt = wordOffsetsAt + (wordCount + 1) * 4;
    const uint64_t prefixStartsAt = align4(stringsAt + stringsLength);
    const uint64_t prefixWordsAt = prefixStartsAt + (wordCount + 1) * 4;
    const uint64_t rowStartsAt = prefixWordsAt + prefixCount * 4;
    const uint64_t rowsAt = rowStartsAt + (prefixCount + 1) * 4;
    if (fileSize != rowsAt + rowCount * 4 || fileSize != m_size)
      return fail(error, "section layout does not match the file");
    if (wordCount && (!stringsLength || m_data[stringsAt + stringsLength - 1]))
      return fail(error, "string section is not NUL-terminated");

    m_wordCount = (uint32_t)wordCount;
    m_prefixCount = (uint32_t)prefixCount;
    m_rowCount = (uint32_t)rowCount;
    m_wordOffsets = m_data + wordOffsetsAt;
    m_strings = m_data + stringsAt;
    m_stringsLength = (uint32_t)stringsLength;
    m_prefixStarts = m_data + prefixStartsAt;
    m_prefixWords = m_data + prefixWordsAt;
    m_rowStarts = m_data + rowStartsAt;
    m_rows = m_data + rowsAt;
    return true;
  }

  // Clamped so a bad offset still lands on the NUL parseLayout() checked for.
  const char* wordAt(uint32_t index) const {
    uint32_t offset = u32(m_wordOffsets, index);
    if (offset >= m_stringsLength) offset = m_stringsLength - 1;
    return reinterpret_cast<const char*>(m_strings + offset);
  }

  uint32_t m_wordCount;
  uint32_t m_prefixCount;
  uint32_t m_rowCount;
  const uint8_t* m_wordOffsets;
  const uint8_t* m_strings;
  uint32_t m_stringsLength;
  const uint8_t* m_prefixStarts;
  const uint8_t* m_prefixWords;
  const uint8_t* m_rowStarts;
  const uint8_t* m_rows;
};

// What a walk adds on top of unigram and bigram scores. Off when a store is
// missing or its weight is 0, which leaves the walk as it was without them.
struct ContextScoring {
  const CharPairStore* chars;
  double charWeight;
  // the score of a pair the store does not have
  double charUnseen;
  const TrigramStore* trigrams;
  double trigramWeight;

  ContextScoring()
      : chars(0), charWeight(0), charUnseen(0), trigrams(0), trigramWeight(0) {}

  bool charsOn() const { return chars && chars->isOpen() && charWeight != 0; }
  bool trigramsOn() const {
    return trigrams && trigrams->isOpen() && trigramWeight != 0;
  }

  // Between the last character of previous and the first of current.
  double charScore(const std::string& previous,
                   const std::string& current) const {
    if (previous.empty() || current.empty()) return 0;
    double score;
    if (!chars->lookup(LastCodePoint(previous), FirstCodePoint(current), score))
      score = charUnseen;
    return charWeight * score;
  }

  static const uint32_t c_invalid = 0xffffffff;

  static uint32_t FirstCodePoint(const std::string& text) {
    return Decode(text, 0);
  }

  static uint32_t LastCodePoint(const std::string& text) {
    size_t i = text.size() - 1;
    while (i > 0 && (((unsigned char)text[i]) & 0xc0) == 0x80) --i;
    size_t length = 0;
    const uint32_t value = Decode(text, i, &length);
    return i + length == text.size() ? value : c_invalid;
  }

  // Strict, so a malformed sequence is c_invalid, which no store key holds,
  // rather than an overlong spelling of some real character.
  static uint32_t Decode(const std::string& text, size_t at,
                         size_t* length = 0) {
    if (at >= text.size()) return c_invalid;
    const unsigned char lead = (unsigned char)text[at];
    size_t size;
    uint32_t value, minimum;
    if (lead < 0x80) {
      size = 1, value = lead, minimum = 0;
    } else if (lead >= 0xc2 && lead < 0xe0) {
      size = 2, value = lead & 0x1f, minimum = 0x80;
    } else if (lead >= 0xe0 && lead < 0xf0) {
      size = 3, value = lead & 0x0f, minimum = 0x800;
    } else if (lead >= 0xf0 && lead < 0xf5) {
      size = 4, value = lead & 0x07, minimum = 0x10000;
    } else {
      return c_invalid;
    }
    if (at + size > text.size()) return c_invalid;
    for (size_t k = 1; k < size; ++k) {
      const unsigned char next = (unsigned char)text[at + k];
      if ((next & 0xc0) != 0x80) return c_invalid;
      value = (value << 6) | (next & 0x3f);
    }
    if (value < minimum || value > 0x10ffff ||
        (value >= 0xd800 && value <= 0xdfff))
      return c_invalid;
    if (length) *length = size;
    return value;
  }

  // Exactly one well-formed character.
  static bool IsOneCharacter(const std::string& text) {
    size_t length = 0;
    return Decode(text, 0, &length) != c_invalid && length == text.size();
  }
};

}  // namespace Manjusri

#endif
