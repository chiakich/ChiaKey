// Which lexicon a phrase editor ends up reading: an installed package when it
// is usable, the bundled package otherwise, never a V1 database, and never a
// write into the package. Also the shared OpenLexiconDatabase() underneath.
//
//   EditorLexiconTests <scratch directory>
#include <sqlite3.h>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>
#endif

#include <filesystem>
#include <iostream>
#include <map>

#include "ChiaKeyCore/EditorLexicon.h"
#include "LexiconPackageFixture.h"
#include "UserPhrasePrior.h"

namespace fs = std::filesystem;
using ChiaKey::EditorLexicon;
using LexiconPackageFixture::ReadAll;
using LexiconPackageFixture::WriteAll;
using std::string;
using std::vector;

static int failures = 0;
#define CHECK(condition) do { if (!(condition)) { \
  std::cerr << "FAIL " << __LINE__ << ": " << #condition << std::endl; \
  ++failures; } } while (0)

static void WriteDatabase(const string& path, const string& sql) {
  sqlite3* db = 0;
  CHECK(sqlite3_open(path.c_str(), &db) == SQLITE_OK);
  CHECK(sqlite3_exec(db, sql.c_str(), 0, 0, 0) == SQLITE_OK);
  sqlite3_close(db);
}

static string TextOf(sqlite3* db, const string& reading) {
  string text;
  sqlite3_stmt* select = 0;
  if (sqlite3_prepare_v2(db, "SELECT current FROM unigrams WHERE qstring = ?",
                         -1, &select, 0) == SQLITE_OK) {
    sqlite3_bind_text(select, 1, reading.c_str(), -1, SQLITE_TRANSIENT);
    if (sqlite3_step(select) == SQLITE_ROW)
      text = (const char*)sqlite3_column_text(select, 0);
  }
  sqlite3_finalize(select);
  return text;
}

// every file under a directory, by relative path
static std::map<string, string> Snapshot(const fs::path& directory) {
  std::map<string, string> files;
  for (fs::recursive_directory_iterator it(directory), end; it != end; ++it)
    if (it->is_regular_file())
      files[fs::relative(it->path(), directory).u8string()] =
          ReadAll(it->path().u8string());
  return files;
}

// Whether a cleanup could take the package now.
static bool InUse(const fs::path& package) {
#if defined(_WIN32)
  // The lock is an open handle; cleanup opens it unshared, which fails with a
  // sharing violation while any holder has it open.
  HANDLE file = CreateFileW((package / "in-use.lock").c_str(), GENERIC_READ, 0,
                            nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
  if (file == INVALID_HANDLE_VALUE)
    return GetLastError() == ERROR_SHARING_VIOLATION;
  CloseHandle(file);
  return false;
#else
  const int fd = open((package / "in-use.lock").c_str(), O_RDONLY);
  if (fd < 0) return false;
  const bool held = flock(fd, LOCK_EX | LOCK_NB) != 0;
  if (!held) flock(fd, LOCK_UN);
  close(fd);
  return held;
#endif
}

static bool Executes(sqlite3* db, const string& sql) {
  return sqlite3_exec(db, sql.c_str(), 0, 0, 0) == SQLITE_OK;
}

// The function the macOS loader, the core and the editors open a lexicon with.
static void TestOpenLexiconDatabase(const fs::path& base) {
  using ChiaKey::LexiconAccess;
  using ChiaKey::LexiconChecks;
  using ChiaKey::LexiconOpenFailure;
  using ChiaKey::OpenLexiconDatabase;

  string error;
  const string lexicon = LexiconPackageFixture::Install(
      (base / "Shared").u8string(),
      "INSERT INTO unigrams VALUES ('a', 'shared', -2.0, 0.0);", &error);
  CHECK(!lexicon.empty());
  if (lexicon.empty()) return;
  const fs::path package = fs::u8path(lexicon).parent_path();
  const string store = (package / "bigrams.ckb").u8string();
  // so a refused write is the open mode's doing, not the file system's
  LexiconPackageFixture::MakeWritable(lexicon);
  LexiconPackageFixture::MakeWritable(store);
  const string goodStore = ReadAll(store);
  const string goodDatabase = ReadAll(lexicon);
  const LexiconAccess modes[] = {LexiconAccess::ReadOnly,
                                 LexiconAccess::WriteProtected};

  LexiconOpenFailure failure;
  for (LexiconAccess access : modes) {
    failure.reason = LexiconOpenFailure::MissingTable;
    failure.detail = "stale";
    auto connection = OpenLexiconDatabase(lexicon, access, &failure);
    CHECK(connection && failure.reason == LexiconOpenFailure::None &&
          failure.detail.empty());
    if (!connection) continue;
    sqlite3* db = connection->connection();
    CHECK(TextOf(db, "a") == "shared");
    CHECK(!Executes(db, "DELETE FROM unigrams"));
    CHECK(!Executes(db, "CREATE TABLE extra (key)"));
  }
  // the learning database attached to an engine's lexicon stays writable
  {
    const string learning = (base / "learning.db").u8string();
    WriteDatabase(learning, "CREATE TABLE learned (key);");
    auto connection =
        OpenLexiconDatabase(lexicon, LexiconAccess::WriteProtected);
    CHECK(connection);
    if (connection) {
      sqlite3* db = connection->connection();
      CHECK(Executes(db, "ATTACH '" + learning + "' AS userdb"));
      CHECK(Executes(db, "INSERT INTO userdb.learned VALUES ('x')"));
      CHECK(!Executes(db, "INSERT INTO main.unigrams VALUES ('b','c',0,0)"));
      CHECK(Executes(db, "DETACH userdb"));
    }
  }

  // byte 8 starts the pairing id
  string foreign = goodStore;
  foreign[8] ^= 0x01;
  CHECK(WriteAll(store, foreign));
  for (LexiconAccess access : modes) {
    CHECK(!OpenLexiconDatabase(lexicon, access, &failure));
    CHECK(failure.reason == LexiconOpenFailure::UnusableBigramStore);
    CHECK(failure.detail == "bigrams.ckb does not belong to this lexicon");
    CHECK(!OpenLexiconDatabase(lexicon, access));
  }
  CHECK(OpenLexiconDatabase(lexicon, LexiconAccess::ReadOnly, &failure,
                            LexiconChecks::TablesOnly));

  fs::remove(fs::u8path(store));
  for (LexiconAccess access : modes) {
    CHECK(!OpenLexiconDatabase(lexicon, access, &failure));
    CHECK(failure.reason == LexiconOpenFailure::UnusableBigramStore);
    CHECK(!failure.detail.empty());
  }
  CHECK(WriteAll(store, goodStore));

  // a lexicon.db without a table the engine requires, with either set of checks
  WriteDatabase(lexicon, "DROP TABLE parameters;");
  for (LexiconAccess access : modes) {
    for (LexiconChecks checks : {LexiconChecks::All, LexiconChecks::TablesOnly}) {
      CHECK(!OpenLexiconDatabase(lexicon, access, &failure, checks));
      CHECK(failure.reason == LexiconOpenFailure::MissingTable);
      CHECK(failure.detail == "parameters");
    }
  }

  // not a database at all: SQLite only notices on the first query
  const string garbage(4096, 'x');
  CHECK(WriteAll(lexicon, garbage));
  for (LexiconAccess access : modes) {
    CHECK(!OpenLexiconDatabase(lexicon, access, &failure));
    CHECK(failure.reason == LexiconOpenFailure::MissingTable);
  }
  CHECK(ReadAll(lexicon) == garbage);
  CHECK(WriteAll(lexicon, goodDatabase));
  CHECK(OpenLexiconDatabase(lexicon, LexiconAccess::ReadOnly));

  const string absent = (base / "absent-lexicon.db").u8string();
  CHECK(!OpenLexiconDatabase(absent, LexiconAccess::ReadOnly, &failure));
  CHECK(failure.reason == LexiconOpenFailure::CannotOpen);
  CHECK(!fs::exists(fs::u8path(absent)));
}

int main(int argc, char** argv) {
  if (argc < 2) {
    std::cerr << "usage: EditorLexiconTests <scratch directory>" << std::endl;
    return 2;
  }
  const fs::path base = fs::path(argv[1]) / "editor-lexicon";
  LexiconPackageFixture::RemoveAll(base);
  fs::create_directories(base);
  const string root = (base / "LexiconV2").u8string();
  const string missing = (base / "absent.db").u8string();

  string error;
  // the package an app ships, installed elsewhere only to get its files
  const string bundled = LexiconPackageFixture::Install(
      (base / "Bundled").u8string(),
      "INSERT INTO unigrams VALUES ('a', 'bundled', -2.0, 0.0);", &error);
  if (bundled.empty()) {
    std::cerr << "FAIL: bundled fixture package: " << error << std::endl;
    return 1;
  }

  TestOpenLexiconDatabase(base);

  CHECK(!EditorLexicon::Open(root, ""));
  CHECK(!EditorLexicon::Open(root, missing));
  {
    std::unique_ptr<EditorLexicon> lexicon = EditorLexicon::Open(root, bundled);
    CHECK(lexicon && !lexicon->isPackage() && lexicon->path() == bundled);
    CHECK(lexicon && TextOf(lexicon->connection(), "a") == "bundled");
  }

  // A V1 lexicon is refused, as the engine refuses it.
  {
    const string v1 = (base / "ChiaKeySource.db").u8string();
    WriteDatabase(v1,
                  "CREATE TABLE unigrams (qstring, current, probability, backoff);"
                  "INSERT INTO unigrams VALUES ('a', 'v1', -2.0, 0.0);");
    CHECK(!EditorLexicon::Open(root, v1));
  }

  const string packaged = LexiconPackageFixture::Install(
      root, "INSERT INTO unigrams VALUES ('a', 'v2', -4.0, -0.5);", &error);
  if (packaged.empty()) {
    std::cerr << "FAIL: fixture package: " << error << std::endl;
    return 1;
  }
  const fs::path package = fs::u8path(packaged).parent_path();
  const string store = (package / "bigrams.ckb").u8string();
  const std::map<string, string> before = Snapshot(root);

  {
    std::unique_ptr<EditorLexicon> lexicon = EditorLexicon::Open(root, bundled);
    CHECK(lexicon && lexicon->isPackage() && lexicon->path() == packaged);
    CHECK(lexicon && TextOf(lexicon->connection(), "a") == "v2");
    // what every writer stores while a package is in use
    CHECK(lexicon && Senshu::UserPhrasePriorProbability(
                         lexicon->connection(), "unigrams") == -1.0);
    CHECK(lexicon && sqlite3_exec(lexicon->connection(),
                                  "DELETE FROM unigrams", 0, 0, 0) != SQLITE_OK);
    CHECK(InUse(package));
  }
  CHECK(!InUse(package));
  CHECK(Snapshot(root) == before);

  // an empty root is "no package", not an error
  {
    std::unique_ptr<EditorLexicon> lexicon = EditorLexicon::Open("", bundled);
    CHECK(lexicon && lexicon->path() == bundled);
  }

  const string goodStore = ReadAll(store);
  LexiconPackageFixture::MakeWritable(packaged);
  LexiconPackageFixture::MakeWritable(store);
  // byte 8 starts the pairing id: the store no longer belongs to the lexicon
  {
    string damaged = goodStore;
    damaged[8] ^= 0x01;
    CHECK(WriteAll(store, damaged));
    std::unique_ptr<EditorLexicon> lexicon = EditorLexicon::Open(root, bundled);
    CHECK(lexicon && !lexicon->isPackage() && lexicon->path() == bundled);
    CHECK(!InUse(package));
    CHECK(!EditorLexicon::Open(root, missing));
  }
  {
    fs::remove(fs::u8path(store));
    std::unique_ptr<EditorLexicon> lexicon = EditorLexicon::Open(root, bundled);
    CHECK(lexicon && !lexicon->isPackage() && lexicon->path() == bundled);
  }
  {
    CHECK(WriteAll(store, goodStore));
    std::unique_ptr<EditorLexicon> lexicon = EditorLexicon::Open(root, bundled);
    CHECK(lexicon && lexicon->isPackage());
  }
  // a lexicon.db that lost a table the engine requires
  {
    const string goodDatabase = ReadAll(packaged);
    sqlite3* db = 0;
    CHECK(sqlite3_open(packaged.c_str(), &db) == SQLITE_OK);
    CHECK(sqlite3_exec(db, "DROP TABLE parameters", 0, 0, 0) == SQLITE_OK);
    sqlite3_close(db);
    {
      std::unique_ptr<EditorLexicon> lexicon = EditorLexicon::Open(root, bundled);
      CHECK(lexicon && !lexicon->isPackage() && lexicon->path() == bundled);
    }
    CHECK(WriteAll(packaged, goodDatabase));
  }
  CHECK(Snapshot(root) == before);

  if (failures) {
    std::cerr << failures << " check(s) failed" << std::endl;
    return 1;
  }
  std::cout << "EditorLexiconTests: OK" << std::endl;
  return 0;
}
