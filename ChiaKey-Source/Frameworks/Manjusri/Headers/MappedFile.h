// A read-only memory mapping of a whole file, for the package's stores.

#ifndef Manjusri_MappedFile_h
#define Manjusri_MappedFile_h

#include <stdint.h>
#include <string.h>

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

class MappedFile {
 public:
  // the error when the file is not there or cannot be read at all
  static constexpr const char* c_cannotOpen = "cannot open file";

  MappedFile()
      : m_data(0),
        m_size(0)
#if defined(_WIN32)
        ,
        m_file(INVALID_HANDLE_VALUE),
        m_mapping(0)
#endif
  {
  }

  ~MappedFile() { close(); }

  // Files of 4 GB and more are refused: every store addresses itself in u32.
  bool open(const std::string& path, std::string* error = 0) {
    close();
#if defined(_WIN32)
    const int length = MultiByteToWideChar(CP_UTF8, 0, path.c_str(), -1, 0, 0);
    if (length <= 0) return fail(error, "bad path");
    std::vector<wchar_t> wide((size_t)length);
    MultiByteToWideChar(CP_UTF8, 0, path.c_str(), -1, &wide[0], length);

    // FILE_SHARE_DELETE so an installer can retire the package while a host
    // still has it mapped.
    m_file = CreateFileW(&wide[0], GENERIC_READ,
                         FILE_SHARE_READ | FILE_SHARE_DELETE, 0, OPEN_EXISTING,
                         FILE_ATTRIBUTE_NORMAL, 0);
    if (m_file == INVALID_HANDLE_VALUE) return fail(error, c_cannotOpen);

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
#else
    const int fd = ::open(path.c_str(), O_RDONLY);
    if (fd < 0) return fail(error, c_cannotOpen);

    struct stat info;
    if (fstat(fd, &info) || info.st_size <= 0 ||
        (uint64_t)info.st_size > 0xffffffffULL) {
      ::close(fd);
      return fail(error, "bad file size");
    }

    void* mapped = mmap(0, (size_t)info.st_size, PROT_READ, MAP_PRIVATE, fd, 0);
    ::close(fd);
    if (mapped == MAP_FAILED) return fail(error, "cannot map file");

    m_data = static_cast<const uint8_t*>(mapped);
    m_size = (size_t)info.st_size;
    return true;
#endif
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
  }

  const uint8_t* data() const { return m_data; }
  size_t size() const { return m_size; }

 private:
  static bool fail(std::string* error, const char* message) {
    if (error) *error = message;
    return false;
  }

  bool closeAfterFailure(std::string* error, const char* message) {
    close();
    return fail(error, message);
  }

  const uint8_t* m_data;
  size_t m_size;
#if defined(_WIN32)
  HANDLE m_file;
  HANDLE m_mapping;
#endif

  MappedFile(const MappedFile&);
  MappedFile& operator=(const MappedFile&);
};

}  // namespace Manjusri

#endif
