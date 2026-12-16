// A read-only memory mapping of a whole file, for the package's stores.

#ifndef Manjusri_MappedFile_h
#define Manjusri_MappedFile_h

#include <stdint.h>
#include <string.h>

#include <atomic>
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

  // Asks the system to read a whole file into its cache, so the first
  // keystrokes after a cold start do not each wait on the disk. A piece at a
  // time: a keystroke's own read then waits behind one piece, not the whole
  // file, and a 32-bit host needs no large free stretch of address space.
  // The pause between pieces lets those reads in while typing starts. It
  // stops between pieces once stop is set.
  static void Prefetch(const std::string& path,
                       const std::atomic<bool>* stop = 0,
                       size_t piece = c_prefetchPiece,
                       unsigned pauseMs = c_prefetchPauseMs) {
#if defined(_WIN32)
    const int length = MultiByteToWideChar(CP_UTF8, 0, path.c_str(), -1, 0, 0);
    if (length <= 0) return;
    std::vector<wchar_t> wide((size_t)length);
    MultiByteToWideChar(CP_UTF8, 0, path.c_str(), -1, &wide[0], length);
    HANDLE file = CreateFileW(&wide[0], GENERIC_READ,
                              FILE_SHARE_READ | FILE_SHARE_DELETE, 0,
                              OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, 0);
    if (file == INVALID_HANDLE_VALUE) return;
    LARGE_INTEGER size;
    HANDLE mapping = 0;
    if (GetFileSizeEx(file, &size) && size.QuadPart > 0)
      mapping = CreateFileMappingW(file, 0, PAGE_READONLY, 0, 0, 0);
    if (mapping) {
      // a view starts on the allocation granularity, 64 KB
      piece = piece < 0x10000 ? 0x10000 : piece & ~(size_t)0xffff;
      const uint64_t total = (uint64_t)size.QuadPart;
      for (uint64_t offset = 0; offset < total && !Stopped(stop);
           offset += piece) {
        const size_t count = (size_t)(total - offset < piece ? total - offset : piece);
        void* view = MapViewOfFile(mapping, FILE_MAP_READ, (DWORD)(offset >> 32),
                                   (DWORD)offset, count);
        if (!view) break;
        PrefetchView(view, count);
        UnmapViewOfFile(view);
        if (pauseMs && !Stopped(stop)) Sleep(pauseMs);
      }
      CloseHandle(mapping);
    }
    CloseHandle(file);
#else
    const int fd = ::open(path.c_str(), O_RDONLY);
    if (fd < 0) return;
    struct stat info;
    if (!fstat(fd, &info) && info.st_size > 0) {
      if (piece == 0) piece = c_prefetchPiece;
      const uint64_t total = (uint64_t)info.st_size;
      for (uint64_t offset = 0; offset < total && !Stopped(stop);
           offset += piece) {
        ReadAhead(fd, offset,
                  (size_t)(total - offset < piece ? total - offset : piece));
        if (pauseMs && !Stopped(stop)) usleep(pauseMs * 1000);
      }
    }
    ::close(fd);
#endif
  }

  static constexpr size_t c_prefetchPiece = 16 * 1024 * 1024;
  static constexpr unsigned c_prefetchPauseMs = 2;

  const uint8_t* data() const { return m_data; }
  size_t size() const { return m_size; }

 private:
  static bool Stopped(const std::atomic<bool>* stop) {
    return stop && stop->load(std::memory_order_relaxed);
  }

#if defined(_WIN32)
  // PrefetchVirtualMemory is Windows 8 and later, so it is looked up rather
  // than linked; the pages go to the standby list, not the working set.
  static void PrefetchView(const void* data, size_t size) {
    typedef struct {
      PVOID VirtualAddress;
      SIZE_T NumberOfBytes;
    } Range;
    typedef BOOL(WINAPI * PrefetchFn)(HANDLE, ULONG_PTR, Range*, ULONG);
    static const PrefetchFn prefetch = reinterpret_cast<PrefetchFn>(
        reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(L"kernel32.dll"),
                                               "PrefetchVirtualMemory")));
    if (!prefetch) return;
    Range range = {const_cast<void*>(data), size};
    prefetch(GetCurrentProcess(), 1, &range, 0);
  }
#else
  static void ReadAhead(int fd, uint64_t offset, size_t size) {
#if defined(__APPLE__)
    // queues the reads without waiting for them
    struct radvisory advice;
    advice.ra_offset = (off_t)offset;
    advice.ra_count = size > 0x7fffffff ? 0x7fffffff : (int)size;
    fcntl(fd, F_RDADVISE, &advice);
#elif defined(POSIX_FADV_WILLNEED)
    posix_fadvise(fd, (off_t)offset, (off_t)size, POSIX_FADV_WILLNEED);
#else
    (void)fd;
    (void)offset;
    (void)size;
#endif
  }
#endif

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
