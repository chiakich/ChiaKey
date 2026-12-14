// File hardening shared by the dev-only typing logs (macOS only).

#ifndef OVIMMandarinTypingLogFile_h
#define OVIMMandarinTypingLogFile_h

#ifndef OV_USE_SQLITE
#define OV_USE_SQLITE
#endif

#include <OpenVanilla/OpenVanilla.h>

#include <fcntl.h>
#include <sys/stat.h>
#include <sys/xattr.h>
#include <unistd.h>

#include <string>

namespace OpenVanilla {

// Owner-only and out of Time Machine before SQLite opens it, every time, so a
// copy restored with looser permissions is tightened again.
inline void PrepareTypingLogFile(const std::string& path) {
  int fd = open(path.c_str(), O_WRONLY | O_CREAT | O_CLOEXEC, S_IRUSR | S_IWUSR);
  if (fd >= 0) {
    fchmod(fd, S_IRUSR | S_IWUSR);
    close(fd);
  }
  // the sticky exclusion `tmutil addexclusion` writes: a binary plist of
  // the string "com.apple.backupd"
  static const unsigned char exclusion[] = {
      0x62, 0x70, 0x6c, 0x69, 0x73, 0x74, 0x30, 0x30, 0x5f, 0x10, 0x11, 0x63,
      0x6f, 0x6d, 0x2e, 0x61, 0x70, 0x70, 0x6c, 0x65, 0x2e, 0x62, 0x61, 0x63,
      0x6b, 0x75, 0x70, 0x64, 0x08, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01,
      0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00,
      0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
      0x1c};
  setxattr(path.c_str(), "com.apple.metadata:com_apple_backup_excludeItem",
           exclusion, sizeof(exclusion), 0, 0);
}

// No journal file left beside it, and freed pages zeroed where SQLite has
// secure_delete (3.6.23+; older ones ignore the pragma, so callers VACUUM).
inline void ConfigureTypingLogDatabase(OVSQLiteConnection* db) {
  db->execute("PRAGMA journal_mode = MEMORY");
  db->execute("PRAGMA secure_delete = ON");
}

}  // namespace OpenVanilla

#endif
