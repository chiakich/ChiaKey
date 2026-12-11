// Which lexicon a phrase editor ends up reading: an installed package when it
// is usable, a V1 database otherwise, and never a write into the package.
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
#include "MJSRUserPhrasePrior.h"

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

int main(int argc, char** argv) {
  if (argc < 2) {
    std::cerr << "usage: EditorLexiconTests <scratch directory>" << std::endl;
    return 2;
  }
  const fs::path base = fs::path(argv[1]) / "editor-lexicon";
  LexiconPackageFixture::RemoveAll(base);
  fs::create_directories(base);
  const string root = (base / "LexiconV2").u8string();
  const string v1 = (base / "ChiaKeySource.db").u8string();
  const string missing = (base / "absent.db").u8string();
  const vector<string> chain = {missing, v1};

  CHECK(!EditorLexicon::Open(root, chain));

  // as loose as the editors' own fixtures: unigrams and nothing else
  WriteDatabase(v1,
                "CREATE TABLE unigrams (qstring, current, probability, backoff);"
                "INSERT INTO unigrams VALUES ('a', 'v1', -2.0, 0.0);"
                "INSERT INTO unigrams VALUES ('b', 'v1b', -3.0, 0.0);");
  {
    std::unique_ptr<EditorLexicon> lexicon = EditorLexicon::Open(root, chain);
    CHECK(lexicon && !lexicon->isPackage() && lexicon->path() == v1);
    CHECK(lexicon && TextOf(lexicon->connection(), "a") == "v1");
    // V1 keeps its own scale: the 99th percentile, here the best word
    CHECK(lexicon && Manjusri::UserPhrasePriorProbability(
                         lexicon->connection(), "unigrams") == -2.0);
  }

  string error;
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
    std::unique_ptr<EditorLexicon> lexicon = EditorLexicon::Open(root, chain);
    CHECK(lexicon && lexicon->isPackage() && lexicon->path() == packaged);
    CHECK(lexicon && TextOf(lexicon->connection(), "a") == "v2");
    // what every writer stores while a package is in use
    CHECK(lexicon && Manjusri::UserPhrasePriorProbability(
                         lexicon->connection(), "unigrams") == -1.0);
    CHECK(lexicon && sqlite3_exec(lexicon->connection(),
                                  "DELETE FROM unigrams", 0, 0, 0) != SQLITE_OK);
    CHECK(InUse(package));
  }
  CHECK(!InUse(package));
  CHECK(Snapshot(root) == before);

  // an empty root is "no package", not an error
  {
    std::unique_ptr<EditorLexicon> lexicon = EditorLexicon::Open("", chain);
    CHECK(lexicon && lexicon->path() == v1);
  }

  // The engine refuses a V2 lexicon.db met on the V1 chain, so the editor
  // must not read from one either.
  {
    const string stray = (base / "stray.db").u8string();
    CHECK(WriteAll(stray, ReadAll(packaged)));
    CHECK(!EditorLexicon::Open("", vector<string>(1, stray)));
    std::unique_ptr<EditorLexicon> lexicon =
        EditorLexicon::Open("", vector<string>{stray, v1});
    CHECK(lexicon && lexicon->path() == v1);
  }

  const string goodStore = ReadAll(store);
  LexiconPackageFixture::MakeWritable(packaged);
  LexiconPackageFixture::MakeWritable(store);
  // byte 8 starts the pairing id: the store no longer belongs to the lexicon
  {
    string damaged = goodStore;
    damaged[8] ^= 0x01;
    CHECK(WriteAll(store, damaged));
    std::unique_ptr<EditorLexicon> lexicon = EditorLexicon::Open(root, chain);
    CHECK(lexicon && !lexicon->isPackage() && lexicon->path() == v1);
    CHECK(!InUse(package));
    CHECK(!EditorLexicon::Open(root, vector<string>(1, missing)));
  }
  {
    fs::remove(fs::u8path(store));
    std::unique_ptr<EditorLexicon> lexicon = EditorLexicon::Open(root, chain);
    CHECK(lexicon && !lexicon->isPackage() && lexicon->path() == v1);
  }
  {
    CHECK(WriteAll(store, goodStore));
    std::unique_ptr<EditorLexicon> lexicon = EditorLexicon::Open(root, chain);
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
      std::unique_ptr<EditorLexicon> lexicon = EditorLexicon::Open(root, chain);
      CHECK(lexicon && !lexicon->isPackage() && lexicon->path() == v1);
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
