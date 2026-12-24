// Feeds the same MJSR files to the three importers and exporters -- the CLI's
// BPMFUserPhraseHelper, the macOS editor's PEUserPhraseStore and the Windows
// editor's UserPhraseStore -- and pins what each one makes of them.
//
// Runs against a temporary home (CFFIXED_USER_HOME); main() refuses to run if
// that did not take effect.

#import <Foundation/Foundation.h>

#include <sqlite3.h>
#include <sys/stat.h>
#include <unistd.h>

#include <fstream>
#include <iostream>
#include <iterator>
#include <memory>
#include <string>
#include <vector>

#include "BPMFUserPhraseHelper.h"
#include "ChiaKeyCore/UserPhraseStore.h"
#import "PEUserPhraseStore.h"

using std::string;

static int failures = 0;
static string g_home;
static string g_root;

#define CHECK(cond)                                                   \
  do {                                                                \
    if (!(cond)) {                                                    \
      std::cerr << "FAIL " << __LINE__ << ": " << #cond << std::endl; \
      failures++;                                                     \
    }                                                                 \
  } while (0)

// Without this the store finds the lexicon of an IME installed on the machine.
@interface PEParityStore : PEUserPhraseStore
@end
@implementation PEParityStore
- (NSString *)_bundledLexiconPath {
  return nil;
}
@end

enum Implementation { kCLI, kMac, kWindows, kImplementationCount };
static const char* const kNames[] = {"cli", "mac", "windows"};

// ---------------------------------------------------------------- fixtures

static void WriteBytes(const string& path, const string& bytes) {
  std::ofstream stream(path.c_str(), std::ios::binary);
  stream << bytes;
}

static string ReadBytes(const string& path) {
  std::ifstream stream(path.c_str(), std::ios::binary);
  return string((std::istreambuf_iterator<char>(stream)),
                std::istreambuf_iterator<char>());
}

static bool Execute(sqlite3* db, const string& sql) {
  char* message = NULL;
  const bool ok =
      sqlite3_exec(db, sql.c_str(), NULL, NULL, &message) == SQLITE_OK;
  if (!ok) std::cerr << "sql: " << (message ? message : "?") << std::endl;
  sqlite3_free(message);
  return ok;
}

// Every row as "a|b;c|d", NULL spelled out.
static string Rows(sqlite3* db, const string& sql) {
  sqlite3_stmt* st = NULL;
  if (sqlite3_prepare_v2(db, sql.c_str(), -1, &st, NULL) != SQLITE_OK)
    return "missing";
  string result;
  while (sqlite3_step(st) == SQLITE_ROW) {
    if (!result.empty()) result += ";";
    for (int i = 0; i < sqlite3_column_count(st); ++i) {
      const char* text = (const char*)sqlite3_column_text(st, i);
      if (i) result += "|";
      result += text ? text : "NULL";
    }
  }
  sqlite3_finalize(st);
  return result;
}

// One implementation on a database of its own.
class Subject {
 public:
  Subject(Implementation which, const string& name) : m_which(which) {
    NSFileManager* files = [NSFileManager defaultManager];
    m_dir = which == kMac ? g_home + "/Library/Application Support/ChiaKey"
                          : g_root + "/" + kNames[which] + "-" + name;
    [files removeItemAtPath:@(m_dir.c_str()) error:NULL];
    [files createDirectoryAtPath:@(m_dir.c_str())
        withIntermediateDirectories:YES
                         attributes:nil
                              error:NULL];
    const string path = m_dir + "/SmartMandarinUserData.db";
    if (which == kMac) {
      m_mac = [[PEParityStore alloc] init];
    } else {
      // The CLI's caller makes these tables; the Windows store makes its own.
      m_windows = ChiaKey::UserPhraseStore::Open(m_dir, "", "");
      if (which == kCLI) {
        m_windows.reset();
        m_cli.reset(OpenVanilla::OVSQLiteConnection::Open(path));
      }
    }
    sqlite3_open(path.c_str(), &m_db);
    sqlite3_busy_timeout(m_db, 3000);
  }

  ~Subject() {
    sqlite3_close(m_db);
    [m_mac release];
  }

  sqlite3* db() const { return m_db; }

  // The CLI reports lost learning data as a plain failure.
  string import(const string& path) {
    if (m_which == kCLI)
      return Senshu::BPMFUserPhraseHelper::Import(m_cli.get(), path)
                 ? "ok"
                 : "false";
    if (m_which == kMac) {
      BOOL learning = NO;
      if (![m_mac importUserPhraseDBFromFile:@(path.c_str())
                        learningDataRestored:&learning])
        return "false";
      return learning ? "ok" : "ok, learning lost";
    }
    bool learning = false;
    if (!m_windows->importFrom(path, &learning)) return "false";
    return learning ? "ok" : "ok, learning lost";
  }

  bool exportTo(const string& path) {
    if (m_which == kCLI)
      return Senshu::BPMFUserPhraseHelper::Export(m_cli.get(), path);
    if (m_which == kMac)
      return [m_mac exportUserPhraseDBToFile:@(path.c_str())];
    return m_windows->exportTo(path);
  }

 private:
  Implementation m_which;
  string m_dir;
  sqlite3* m_db = NULL;
  std::unique_ptr<OpenVanilla::OVSQLiteConnection> m_cli;
  std::unique_ptr<ChiaKey::UserPhraseStore> m_windows;
  PEParityStore* m_mac = nil;
};

static string Hex(const string& bytes) {
  static const char digits[] = "0123456789abcdef";
  string result;
  for (size_t i = 0; i < bytes.size(); ++i) {
    if (!(i % 30)) result += "\n";
    result += digits[(unsigned char)bytes[i] >> 4];
    result += digits[(unsigned char)bytes[i] & 15];
  }
  return result;
}

// A <database> section holding exactly the given schema and rows.
static string Block(const string& sql) {
  const string path = g_root + "/block.db";
  unlink(path.c_str());
  sqlite3* db = NULL;
  sqlite3_open(path.c_str(), &db);
  Execute(db, sql);
  sqlite3_close(db);
  return "<database>" + Hex(ReadBytes(path)) + "\n</database>\n";
}

static const char kBigramBlock[] =
    "CREATE TABLE user_bigram_cache (qstring, previous, current, probability);"
    "INSERT INTO user_bigram_cache VALUES ('new', 'a', 'imported', '-1.0');";

static string Replace(string text, const string& from, const string& to) {
  for (size_t at = 0; (at = text.find(from, at)) != string::npos;
       at += to.size())
    text.replace(at, from.size(), to);
  return text;
}

// ----------------------------------------------------------------- imports

// The outcome, the phrases with their weights, and the bigram cache, which
// starts with one row called "kept".
static string ImportOutcome(Implementation which, const string& name,
                            const string& path) {
  Subject subject(which, name);
  Execute(subject.db(),
          "INSERT INTO user_bigram_cache VALUES ('old', 'a', 'kept', '-2.0')");
  string result = subject.import(path);
  result += " / " + Rows(subject.db(),
                         "SELECT current, length(qstring) / 2, probability, "
                         "backoff FROM user_unigrams ORDER BY rowid");
  result += " / " + Rows(subject.db(), "SELECT current FROM user_bigram_cache");
  return result;
}

static void ExpectPath(const string& name, const string& path,
                       const string& cli, const string& mac,
                       const string& windows) {
  const string expected[] = {cli, mac, windows};
  for (int i = 0; i < kImplementationCount; ++i) {
    const string actual = ImportOutcome((Implementation)i, name, path);
    if (actual == expected[i]) continue;
    std::cerr << "FAIL import " << name << " [" << kNames[i]
              << "]\n  expected: " << expected[i] << "\n  actual:   " << actual
              << std::endl;
    failures++;
  }
}

static void Expect(const string& name, const string& contents,
                   const string& cli, const string& mac,
                   const string& windows) {
  const string path = g_root + "/" + name + ".txt";
  WriteBytes(path, contents);
  ExpectPath(name, path, cli, mac, windows);
}

static void Expect(const string& name, const string& contents,
                   const string& all) {
  Expect(name, contents, all, all, all);
}

#include "TestUserPhraseArchiveParityCases.inc"

// ----------------------------------------------------------------- exports

static void FillForExport(sqlite3* db) {
  // 測試, with a reading the exporter can spell.
  const string reading =
      Senshu::BPMFUserPhraseHelper::QString("ㄘㄜˋ,ㄕˋ").first;
  const string three =
      Senshu::BPMFUserPhraseHelper::QString("ㄅ,ㄘㄜˋ,ㄕˋ").first;
  char* sql = sqlite3_mprintf(
      "INSERT INTO user_unigrams VALUES (%Q, '測試', '-3.0', '0.5');"
      "INSERT INTO user_unigrams VALUES (%Q, '側室', NULL, NULL);"
      "INSERT INTO user_unigrams VALUES (NULL, '無音', '-3.0', '0.0');"
      "INSERT INTO user_unigrams VALUES (%Q, NULL, '-3.0', '0.0');"
      "INSERT INTO user_unigrams VALUES ('_punctuation_x', '，', -1, 0);"
      "INSERT INTO user_unigrams VALUES ('_passthru_x', 'x', -1, 0);"
      "INSERT INTO user_unigrams VALUES (%Q, '#測試', -1.5, 0.0);"
      "INSERT INTO user_unigrams VALUES (%Q, '測 試', -1.5, 0.0);"
      "INSERT INTO user_unigrams VALUES (%Q, '測\u3000試', -1.5, 0.0);"
      "INSERT INTO user_unigrams VALUES (%Q, '測\U000E0100試', -1.5, 0.0);",
      reading.c_str(), reading.c_str(), reading.c_str(), three.c_str(),
      three.c_str(), three.c_str(), reading.c_str());
  Execute(db, sql);
  sqlite3_free(sql);
  Execute(db,
          "INSERT INTO user_bigram_cache VALUES ('k', 'p', 'c', -1.25);"
          "INSERT INTO user_candidate_override_cache VALUES ('k', 'c');"
          "INSERT INTO user_context_override_cache VALUES ('k', 'c');"
          "INSERT INTO user_learning_stats VALUES ('bigram', 'k', 3, 99);");
}

static const char kLearningRows[] =
    "SELECT * FROM (SELECT 'b', qstring, current, probability FROM "
    "user_bigram_cache UNION ALL SELECT 'o', qstring, current, 0 FROM "
    "user_candidate_override_cache UNION ALL SELECT 'c', qstring, current, 0 "
    "FROM user_context_override_cache UNION ALL SELECT 's', qstring, "
    "selection_count, last_used FROM user_learning_stats)";

static void TestExports() {
  string files[kImplementationCount];
  for (int i = 0; i < kImplementationCount; ++i) {
    Subject subject((Implementation)i, "export");
    FillForExport(subject.db());
    files[i] = g_root + "/export-" + kNames[i] + ".txt";
    CHECK(subject.exportTo(files[i]));
    const string text = ReadBytes(files[i]);
    const string phrases = text.substr(0, text.find("<database>"));
    if (phrases != kExpectedExport[i]) {
      std::cerr << "FAIL export [" << kNames[i] << "]\n" << phrases;
      failures++;
    }
    CHECK(text.substr(text.size() - 13) == "\n</database>\n");
  }

  // Whatever wrote the file, every importer has to read it back.
  for (int from = 0; from < kImplementationCount; ++from) {
    for (int to = 0; to < kImplementationCount; ++to) {
      Subject subject((Implementation)to, "cross");
      CHECK(subject.import(files[from]) == "ok");
      const string phrases = Rows(
          subject.db(), "SELECT current FROM user_unigrams ORDER BY rowid");
      if (phrases != kExpectedCrossImport[to]) {
        std::cerr << "FAIL " << kNames[from] << " -> " << kNames[to] << ": "
                  << phrases << std::endl;
        failures++;
      }
      CHECK(Rows(subject.db(), kLearningRows) ==
            "b|k|c|-1.25;o|k|c|0;c|k|c|0;s|k|3|99");
    }
  }
}

// A database predating one of the learning tables.
static void TestExportWithoutLearningTable() {
  for (int i = 0; i < kImplementationCount; ++i) {
    Subject subject((Implementation)i, "missing-table");
    Execute(subject.db(),
            "INSERT INTO user_bigram_cache VALUES ('k', 'p', 'c', -1.25);"
            "DROP TABLE user_context_override_cache");
    const string path = g_root + "/missing-table.txt";
    CHECK(subject.exportTo(path));
    CHECK(ReadBytes(path).find("</database>") != string::npos);
  }
}

// One phrase that is not UTF-8 must not make the whole backup unreadable.
static void TestExportOfDamagedRow() {
  for (int from = 0; from < kImplementationCount; ++from) {
    const string path = g_root + "/damaged-row.txt";
    {
      Subject subject((Implementation)from, "damaged");
      FillForExport(subject.db());
      Execute(subject.db(),
              "DELETE FROM user_unigrams WHERE rowid > 1;"
              "INSERT INTO user_unigrams SELECT qstring, "
              "CAST(x'B4FAB8D5' AS TEXT), -1.5, 0.0 FROM user_unigrams");
      CHECK(subject.exportTo(path));
    }
    for (int to = 0; to < kImplementationCount; ++to) {
      Subject subject((Implementation)to, "damaged-import");
      const string outcome =
          subject.import(path) + " / " +
          Rows(subject.db(), "SELECT current FROM user_unigrams");
      if (outcome != kExpectedDamagedRow[from][to]) {
        std::cerr << "FAIL damaged row " << kNames[from] << " -> "
                  << kNames[to] << ": " << outcome << std::endl;
        failures++;
      }
    }
  }
}

// Another process holds the write lock for as long as the import runs.
static void TestImportIntoLockedDatabase() {
  const string path = g_root + "/locked.txt";
  WriteBytes(path, "MJSR version 1.0.0\n測試\tㄘㄜˋ,ㄕˋ\t-3.0\t0.5\n");
  for (int i = 0; i < kImplementationCount; ++i) {
    Subject subject((Implementation)i, "locked");
    Execute(subject.db(), "BEGIN IMMEDIATE");
    const string result = subject.import(path);
    Execute(subject.db(), "ROLLBACK");
    const string outcome =
        result + " / " +
        Rows(subject.db(), "SELECT current FROM user_unigrams");
    if (outcome != kExpectedLocked[i]) {
      std::cerr << "FAIL locked [" << kNames[i] << "]: " << outcome
                << std::endl;
      failures++;
    }
    // Nothing may be left open that would fail the next attempt.
    CHECK((subject.import(path) == "ok") == kUsableAfterLock[i]);
  }
}

static void TestExportToMissingDirectoryFails() {
  for (int i = 0; i < kImplementationCount; ++i) {
    Subject subject((Implementation)i, "unwritable");
    CHECK(!subject.exportTo(g_root + "/no/such/directory/export.txt"));
  }
}

int main(int argc, char** argv) {
  NSAutoreleasePool* pool = [[NSAutoreleasePool alloc] init];
  if (argc < 2) return 2;
  NSString* home = [@(argv[1]) stringByStandardizingPath];
  if (![[NSHomeDirectory() stringByStandardizingPath] isEqualToString:home]) {
    std::cerr << "refusing to run: home was not redirected" << std::endl;
    return 2;
  }
  g_home = [home UTF8String];
  g_root = g_home + "/files";
  mkdir(g_root.c_str(), 0700);

  TestImports();
  TestExports();
  TestExportWithoutLearningTable();
  TestExportOfDamagedRow();
  TestImportIntoLockedDatabase();
  TestExportToMissingDirectoryFails();

  [pool release];
  if (failures) {
    std::cerr << failures << " check(s) failed" << std::endl;
    return 1;
  }
  std::cout << "TestUserPhraseArchiveParity: OK" << std::endl;
  return 0;
}
