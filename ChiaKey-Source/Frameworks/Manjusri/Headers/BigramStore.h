// Read-only memory-mapped bigram store (bigrams.ckb).
// Format: Docs/LexiconV2Contract.md.

#ifndef Manjusri_BigramStore_h
#define Manjusri_BigramStore_h

#include <stdint.h>
#include <string.h>

#include <cmath>
#include <string>
#include <vector>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace Manjusri {

class BigramStore {
 public:
  enum {
    c_headerSize = 64,
    c_formatVersion = 1,
    c_pairingIDSize = 16,
    c_maxEntryCount = 1 << 24
  };

  struct Row {
    std::string previous;
    std::string current;
    double score;
  };

  BigramStore()
      : m_data(0),
        m_size(0),
        m_entryCount(0),
        m_rowCount(0),
        m_scoreMin(0),
        m_scoreStep(0),
        m_entryOffsets(0),
        m_strings(0),
        m_stringsLength(0),
        m_rowOffsets(0),
        m_rows(0)
#if defined(_WIN32)
        ,
        m_file(INVALID_HANDLE_VALUE),
        m_mapping(0)
#endif
  {
    memset(m_pairingID, 0, sizeof(m_pairingID));
  }

  ~BigramStore() { close(); }

  // Checks the header and section bounds only, so a load never reads the whole
  // file. lookup() is bounds-safe on its own; verify() is the full check.
  bool open(const std::string& path, std::string* error = 0) {
    close();
    if (!mapFile(path, error)) return false;
    if (!parseHeader(error)) {
      close();
      return false;
    }
    return true;
  }

  void close() {
#if defined(_WIN32)
    if (m_data) UnmapViewOfFile(m_data);
    if (m_mapping) CloseHandle(m_mapping);
    if (m_file != INVALID_HANDLE_VALUE) CloseHandle(m_file);
    m_mapping = 0;
    m_file = INVALID_HANDLE_VALUE;
#else
    if (m_data) munmap(const_cast<uint8_t*>(m_data), m_size);
#endif
    m_data = 0;
    m_size = 0;
    m_entryCount = 0;
    m_rowCount = 0;
  }

  bool isOpen() const { return m_data != 0; }
  size_t entryCount() const { return m_entryCount; }
  size_t rowCount() const { return m_rowCount; }
  std::string pairingID() const {
    return std::string(reinterpret_cast<const char*>(m_pairingID),
                       c_pairingIDSize);
  }

  // Appends every stored pair whose previous entry reads previousReading and
  // whose current entry reads currentReading.
  void lookup(const std::string& previousReading,
              const std::string& currentReading, std::vector<Row>& out) const {
    if (!m_data) return;

    uint32_t previousBegin, previousEnd, currentBegin, currentEnd;
    readingRange(currentReading, currentBegin, currentEnd);
    if (currentBegin == currentEnd) return;
    readingRange(previousReading, previousBegin, previousEnd);

    for (uint32_t p = previousBegin; p < previousEnd; ++p) {
      uint32_t lo = u32(m_rowOffsets, p);
      uint32_t hi = u32(m_rowOffsets, p + 1);
      if (hi > m_rowCount) hi = m_rowCount;
      if (lo >= hi) continue;

      const uint32_t rowEnd = hi;
      const uint32_t key = currentBegin << 8;
      while (lo < hi) {
        const uint32_t mid = lo + (hi - lo) / 2;
        if (u32(m_rows, mid) < key)
          lo = mid + 1;
        else
          hi = mid;
      }

      for (uint32_t r = lo; r < rowEnd; ++r) {
        const uint32_t packed = u32(m_rows, r);
        const uint32_t current = packed >> 8;
        if (current >= currentEnd) break;
        // only reachable in a file that is not sorted, which verify() rejects
        if (current < currentBegin) continue;

        Row row;
        row.previous = entryText(p);
        row.current = entryText(current);
        row.score = m_scoreMin + m_scoreStep * (double)(packed & 0xff);
        out.push_back(row);
      }
    }
  }

  // Full structural check. O(file size): meant for the installer and for
  // tests, not for every engine load.
  bool verify(std::string* error = 0) const {
    if (!m_data) return fail(error, "store is not open");

    uint32_t previousOffset = 0;
    for (uint32_t i = 0; i <= m_entryCount; ++i) {
      const uint32_t offset = u32(m_entryOffsets, i);
      if (offset > m_stringsLength || offset < previousOffset)
        return fail(error, "entry offsets are not monotonic");
      if (i > 0) {
        const uint8_t* entry = m_strings + previousOffset;
        const size_t length = offset - previousOffset;
        size_t zeros = 0;
        for (size_t k = 0; k < length; ++k)
          if (!entry[k]) ++zeros;
        if (zeros != 2 || entry[length - 1])
          return fail(error, "entry is not two NUL-terminated strings");
      }
      if (i > 1) {
        const uint32_t before = u32(m_entryOffsets, i - 2);
        if (compareBytes(m_strings + before, previousOffset - before,
                         m_strings + previousOffset,
                         offset - previousOffset) >= 0)
          return fail(error, "entries are not strictly sorted");
      }
      previousOffset = offset;
    }
    if (u32(m_entryOffsets, 0) != 0 || previousOffset != m_stringsLength)
      return fail(error, "entry offsets do not cover the string section");

    uint32_t previousRowOffset = 0;
    for (uint32_t i = 0; i <= m_entryCount; ++i) {
      const uint32_t offset = u32(m_rowOffsets, i);
      if (offset > m_rowCount || offset < previousRowOffset)
        return fail(error, "row offsets are not monotonic");
      for (uint32_t r = previousRowOffset; i > 0 && r < offset; ++r) {
        const uint32_t current = u32(m_rows, r) >> 8;
        if (current >= m_entryCount)
          return fail(error, "row names an entry that does not exist");
        if (r > previousRowOffset && (u32(m_rows, r - 1) >> 8) >= current)
          return fail(error, "rows are not strictly sorted");
      }
      previousRowOffset = offset;
    }
    if (u32(m_rowOffsets, 0) != 0 || previousRowOffset != m_rowCount)
      return fail(error, "row offsets do not cover the row section");

    return true;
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

  static float f32(const uint8_t* at) {
    float value;
    memcpy(&value, at, 4);
    return value;
  }

  static int compareBytes(const uint8_t* a, size_t aLength, const uint8_t* b,
                          size_t bLength) {
    const size_t common = aLength < bLength ? aLength : bLength;
    const int c = common ? memcmp(a, b, common) : 0;
    if (c) return c;
    return aLength < bLength ? -1 : (aLength > bLength ? 1 : 0);
  }

  static uint64_t align4(uint64_t value) { return (value + 3) & ~(uint64_t)3; }

  bool parseHeader(std::string* error) {
    if (m_size < c_headerSize) return fail(error, "file is too small");
    if (memcmp(m_data, "CKB2", 4)) return fail(error, "bad magic");
    if (u32(m_data, 1) != c_formatVersion)
      return fail(error, "unsupported format version");

    memcpy(m_pairingID, m_data + 8, c_pairingIDSize);
    const uint64_t entryCount = u32(m_data, 6);
    const uint64_t rowCount = u32(m_data, 7);
    const float scoreMin = f32(m_data + 32);
    const float scoreMax = f32(m_data + 36);
    const uint64_t entryOffsetsAt = u32(m_data, 10);
    const uint64_t stringsAt = u32(m_data, 11);
    const uint64_t stringsLength = u32(m_data, 12);
    const uint64_t rowOffsetsAt = u32(m_data, 13);
    const uint64_t rowsAt = u32(m_data, 14);
    const uint64_t fileSize = u32(m_data, 15);

    if (entryCount > c_maxEntryCount) return fail(error, "too many entries");
    if (!std::isfinite(scoreMin) || !std::isfinite(scoreMax) ||
        !(scoreMin < scoreMax))
      return fail(error, "bad score range");

    // Sections sit in one fixed order with no gaps but alignment padding, so
    // there is exactly one valid layout for a given set of counts.
    const uint64_t offsetsLength = (entryCount + 1) * 4;
    if (entryOffsetsAt != c_headerSize ||
        stringsAt != entryOffsetsAt + offsetsLength ||
        rowOffsetsAt != align4(stringsAt + stringsLength) ||
        rowsAt != rowOffsetsAt + offsetsLength ||
        fileSize != rowsAt + rowCount * 4 || fileSize != m_size)
      return fail(error, "section layout does not match the file");
    if (entryCount && (!stringsLength || m_data[stringsAt + stringsLength - 1]))
      return fail(error, "string section is not NUL-terminated");

    m_entryCount = (uint32_t)entryCount;
    m_rowCount = (uint32_t)rowCount;
    m_scoreMin = scoreMin;
    m_scoreStep = ((double)scoreMax - (double)scoreMin) / 255.0;
    m_entryOffsets = m_data + entryOffsetsAt;
    m_strings = m_data + stringsAt;
    m_stringsLength = (uint32_t)stringsLength;
    m_rowOffsets = m_data + rowOffsetsAt;
    m_rows = m_data + rowsAt;
    return true;
  }

  // Start of entry i, clamped so a bad offset still lands on the terminating
  // NUL that parseHeader() checked for.
  const char* entryAt(uint32_t index) const {
    uint32_t offset = u32(m_entryOffsets, index);
    if (offset >= m_stringsLength) offset = m_stringsLength - 1;
    return reinterpret_cast<const char*>(m_strings + offset);
  }

  std::string entryText(uint32_t index) const {
    if (index >= m_entryCount) return std::string();
    const char* reading = entryAt(index);
    const char* text = reading + strlen(reading) + 1;
    const char* end = reinterpret_cast<const char*>(m_strings) + m_stringsLength;
    return text < end ? std::string(text) : std::string();
  }

  // Entries are ordered by reading, so one reading's homophones are a run.
  void readingRange(const std::string& reading, uint32_t& begin,
                    uint32_t& end) const {
    uint32_t lo = 0, hi = m_entryCount;
    while (lo < hi) {
      const uint32_t mid = lo + (hi - lo) / 2;
      if (strcmp(entryAt(mid), reading.c_str()) < 0)
        lo = mid + 1;
      else
        hi = mid;
    }
    begin = lo;
    hi = m_entryCount;
    while (lo < hi) {
      const uint32_t mid = lo + (hi - lo) / 2;
      if (strcmp(entryAt(mid), reading.c_str()) <= 0)
        lo = mid + 1;
      else
        hi = mid;
    }
    end = lo;
  }

#if defined(_WIN32)
  bool mapFile(const std::string& path, std::string* error) {
    const int length =
        MultiByteToWideChar(CP_UTF8, 0, path.c_str(), -1, 0, 0);
    if (length <= 0) return fail(error, "bad path");
    std::vector<wchar_t> wide((size_t)length);
    MultiByteToWideChar(CP_UTF8, 0, path.c_str(), -1, &wide[0], length);

    // FILE_SHARE_DELETE so an installer can retire the package while a host
    // still has it mapped.
    m_file = CreateFileW(&wide[0], GENERIC_READ,
                         FILE_SHARE_READ | FILE_SHARE_DELETE, 0, OPEN_EXISTING,
                         FILE_ATTRIBUTE_NORMAL, 0);
    if (m_file == INVALID_HANDLE_VALUE) return fail(error, "cannot open file");

    LARGE_INTEGER size;
    if (!GetFileSizeEx(m_file, &size) || size.QuadPart <= 0 ||
        size.QuadPart > 0xffffffffLL)
      return closeAfterFailure(error, "bad file size");

    m_mapping = CreateFileMappingW(m_file, 0, PAGE_READONLY, 0, 0, 0);
    if (!m_mapping) return closeAfterFailure(error, "cannot map file");
    m_data = static_cast<const uint8_t*>(
        MapViewOfFile(m_mapping, FILE_MAP_READ, 0, 0, 0));
    if (!m_data) return closeAfterFailure(error, "cannot map file");
    m_size = (size_t)size.QuadPart;
    return true;
  }

  bool closeAfterFailure(std::string* error, const char* message) {
    close();
    return fail(error, message);
  }
#else
  bool mapFile(const std::string& path, std::string* error) {
    const int fd = ::open(path.c_str(), O_RDONLY);
    if (fd < 0) return fail(error, "cannot open file");

    struct stat info;
    if (fstat(fd, &info) || info.st_size <= 0 ||
        (uint64_t)info.st_size > 0xffffffffULL) {
      ::close(fd);
      return fail(error, "bad file size");
    }

    void* mapped =
        mmap(0, (size_t)info.st_size, PROT_READ, MAP_PRIVATE, fd, 0);
    ::close(fd);
    if (mapped == MAP_FAILED) return fail(error, "cannot map file");

    m_data = static_cast<const uint8_t*>(mapped);
    m_size = (size_t)info.st_size;
    return true;
  }
#endif

  const uint8_t* m_data;
  size_t m_size;
  uint32_t m_entryCount;
  uint32_t m_rowCount;
  double m_scoreMin;
  double m_scoreStep;
  const uint8_t* m_entryOffsets;
  const uint8_t* m_strings;
  uint32_t m_stringsLength;
  const uint8_t* m_rowOffsets;
  const uint8_t* m_rows;
  uint8_t m_pairingID[c_pairingIDSize];
#if defined(_WIN32)
  HANDLE m_file;
  HANDLE m_mapping;
#endif

 private:
  BigramStore(const BigramStore&);
  BigramStore& operator=(const BigramStore&);
};

}  // namespace Manjusri

#endif
