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
// copy restored with looser permissions is tightened again. Refuses anything
// but a plain file, so a planted symlink or FIFO is never followed or waited on.
inline bool PrepareTypingLogFile(const std::string& path) {
  int fd = open(path.c_str(),
                O_WRONLY | O_CREAT | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK,
                S_IRUSR | S_IWUSR);
  if (fd < 0) return false;
  struct stat info;
  const bool plain = fstat(fd, &info) == 0 && S_ISREG(info.st_mode) &&
                     fchmod(fd, S_IRUSR | S_IWUSR) == 0;
  close(fd);
  if (!plain) return false;
  // the sticky exclusion `tmutil addexclusion` writes: a binary plist of
  // the string "com.apple.backupd"
  static const unsigned char exclusion[] = {
      0x62, 0x70, 0x6c, 0x69, 0x73, 0x74, 0x30, 0x30, 0x5f, 0x10, 0x11, 0x63,
      0x6f, 0x6d, 0x2e, 0x61, 0x70, 0x70, 0x6c, 0x65, 0x2e, 0x62, 0x61, 0x63,
      0x6b, 0x75, 0x70, 0x64, 0x08, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01,
      0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00,
      0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
      0x1c};
  return setxattr(path.c_str(),
                  "com.apple.metadata:com_apple_backup_excludeItem", exclusion,
                  sizeof(exclusion), 0, XATTR_NOFOLLOW) == 0;
}

// No journal or VACUUM copy written beside it or to $TMPDIR, and freed pages
// zeroed; the sentence log also VACUUMs after expiring rows.
inline bool ConfigureTypingLogDatabase(OVSQLiteConnection* db) {
  // journal_mode reports the mode it ended up in rather than failing
  OVSQLiteStatementRef journal = db->prepare("PRAGMA journal_mode = MEMORY");
  if (!journal || journal->step() != SQLITE_ROW ||
      journal->textOfColumn(0) != std::string("memory"))
    return false;
  while (journal->step() == SQLITE_ROW);
  return db->execute("PRAGMA temp_store = MEMORY") == SQLITE_OK &&
         db->execute("PRAGMA secure_delete = ON") == SQLITE_OK;
}

}  // namespace OpenVanilla

#endif
