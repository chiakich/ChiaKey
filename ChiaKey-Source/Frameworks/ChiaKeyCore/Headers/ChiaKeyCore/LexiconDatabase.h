//
// LexiconDatabase.h
//
// Opens and checks a package's lexicon.db for the macOS loader, ChiaKeyCore and
// the phrase editors, so all of them refuse the same files. ChiaKeyCore checks
// through this, then opens and protects the connection it keeps itself.
// Header-only because the macOS app does not compile ChiaKeyCore.cpp.
//

#ifndef ChiaKeyCore_LexiconDatabase_h
#define ChiaKeyCore_LexiconDatabase_h

#include <memory>
#include <string>

#if defined(__APPLE__)
#include <OpenVanilla/OVSQLiteDatabaseService.h>
#else
#include "OVSQLiteDatabaseService.h"
#endif

#include "LexiconPairing.h"

namespace ChiaKey {

enum class LexiconAccess {
  ReadOnly,
  // For an engine that ATTACHes its learning database, which would inherit a
  // read-only flag: writes to the lexicon itself are denied instead. The file
  // has to exist, or SQLite creates an empty one.
  WriteProtected,
};

enum class LexiconChecks {
  All,
  // only for a lexicon whose bigram pairing the caller has already checked
  TablesOnly,
};

struct LexiconOpenFailure {
  enum Reason { None, CannotOpen, MissingTable, UnusableBigramStore };
  Reason reason = None;
  // the missing table's name, or what is wrong with bigrams.ckb
  std::string detail;
};

// Null, with the reason in failure, unless the file passes every check. Takes
// no package lock: a caller reading an installed package holds its
// ActivePackage for as long as the connection.
inline std::unique_ptr<OpenVanilla::OVSQLiteConnection> OpenLexiconDatabase(
    const std::string& path, LexiconAccess access,
    LexiconOpenFailure* failure = nullptr,
    LexiconChecks checks = LexiconChecks::All) {
  using OpenVanilla::OVSQLiteConnection;
  LexiconOpenFailure ignored;
  LexiconOpenFailure& why = failure ? *failure : ignored;
  why = LexiconOpenFailure();

  std::unique_ptr<OVSQLiteConnection> connection(
      access == LexiconAccess::ReadOnly ? OVSQLiteConnection::OpenReadOnly(path)
                                        : OVSQLiteConnection::Open(path));
  if (!connection) {
    why.reason = LexiconOpenFailure::CannotOpen;
    return nullptr;
  }
  if (!OpenVanilla::ValidateChiaKeyPackageDatabase(connection.get(),
                                                   &why.detail)) {
    why.reason = LexiconOpenFailure::MissingTable;
    return nullptr;
  }
  if (checks == LexiconChecks::All &&
      !Senshu::CheckPairedBigramStore(connection->connection(), path,
                                      &why.detail)) {
    why.reason = LexiconOpenFailure::UnusableBigramStore;
    return nullptr;
  }
  if (access == LexiconAccess::WriteProtected)
    Senshu::ProtectLexiconFromWrites(connection->connection());
  return connection;
}

}  // namespace ChiaKey

#endif
