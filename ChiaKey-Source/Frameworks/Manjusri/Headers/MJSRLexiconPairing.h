//
// MJSRLexiconPairing.h
//
// Copyright (c) 2026 ChiaKey contributors.
//

#ifndef MJSRLexiconPairing_h
#define MJSRLexiconPairing_h

// What ties a V2 lexicon.db to the bigrams.ckb built with it, and what keeps
// the engine from writing into an installed package. On plain sqlite3 so a
// loader can check a package before handing it to the engine.

#include <sqlite3.h>
#include <string.h>

#include <string>

#include "BigramStore.h"

namespace Manjusri {

// A file of the package that sits beside its lexicon.db.
inline std::string PackageSiblingPath(const std::string& lexiconPath,
                                      const char* name) {
  const size_t slash = lexiconPath.find_last_of("/\\");
  return (slash == std::string::npos ? std::string()
                                     : lexiconPath.substr(0, slash + 1)) +
         name;
}

inline std::string PairedBigramStorePath(const std::string& lexiconPath) {
  return PackageSiblingPath(lexiconPath, "bigrams.ckb");
}

inline std::string PairedCharPairStorePath(const std::string& lexiconPath) {
  return PackageSiblingPath(lexiconPath, "chars.ckc");
}

inline std::string PairedTrigramStorePath(const std::string& lexiconPath) {
  return PackageSiblingPath(lexiconPath, "trigrams.ckt");
}

inline std::string LexiconPairingHex(sqlite3* db) {
  std::string expected;
  sqlite3_stmt* select = NULL;
  if (sqlite3_prepare_v2(
          db, "SELECT value FROM chiaki_db_metadata WHERE key = 'pairing_id'",
          -1, &select, NULL) == SQLITE_OK &&
      sqlite3_step(select) == SQLITE_ROW) {
    const unsigned char* value = sqlite3_column_text(select, 0);
    if (value) expected = reinterpret_cast<const char*>(value);
  }
  sqlite3_finalize(select);
  return expected;
}

inline std::string PairingHex(const std::string& raw) {
  static const char digits[] = "0123456789abcdef";
  std::string hex;
  for (size_t i = 0; i < raw.size(); ++i) {
    hex += digits[((unsigned char)raw[i]) >> 4];
    hex += digits[((unsigned char)raw[i]) & 15];
  }
  return hex;
}

// Works for any store with pairingID(): bigrams.ckb, chars.ckc, trigrams.ckt.
template <typename Store>
inline bool StoreBelongsToLexicon(sqlite3* db, const Store& store) {
  const std::string expected = LexiconPairingHex(db);
  return !expected.empty() && expected == PairingHex(store.pairingID());
}

inline bool BigramStoreBelongsToLexicon(sqlite3* db, const BigramStore& store) {
  return StoreBelongsToLexicon(db, store);
}

// For a loader deciding whether a V2 lexicon is usable at all.
inline bool CheckPairedBigramStore(sqlite3* db, const std::string& lexiconPath,
                                   std::string* error = 0) {
  BigramStore store;
  if (!store.open(PairedBigramStorePath(lexiconPath), error)) return false;
  if (BigramStoreBelongsToLexicon(db, store)) return true;
  if (error) *error = "bigrams.ckb does not belong to this lexicon";
  return false;
}

inline int DenyLexiconWrite(void*, int action, const char*, const char*,
                            const char* database, const char*) {
  switch (action) {
    case SQLITE_INSERT:
    case SQLITE_UPDATE:
    case SQLITE_DELETE:
    case SQLITE_CREATE_INDEX:
    case SQLITE_CREATE_TABLE:
    case SQLITE_CREATE_TRIGGER:
    case SQLITE_CREATE_VIEW:
    case SQLITE_DROP_INDEX:
    case SQLITE_DROP_TABLE:
    case SQLITE_DROP_TRIGGER:
    case SQLITE_DROP_VIEW:
    case SQLITE_ALTER_TABLE:
      return database && strcmp(database, "main") == 0 ? SQLITE_DENY
                                                         : SQLITE_OK;
    default:
      return SQLITE_OK;
  }
}

// The connection cannot be opened read-only, because the learning database
// attached to it would inherit that. Refusing writes to the main schema keeps
// an installed package byte-for-byte what was verified.
inline void ProtectLexiconFromWrites(sqlite3* db) {
  if (db) sqlite3_set_authorizer(db, DenyLexiconWrite, NULL);
}

}  // namespace Manjusri

#endif
