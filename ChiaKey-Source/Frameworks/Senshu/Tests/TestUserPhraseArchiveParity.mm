// Feeds the same MJSR files to the three importers and exporters -- the CLI's
// BPMFUserPhraseHelper, the macOS editor's PEUserPhraseStore and the Windows
// editor's UserPhraseStore -- and checks that all three make the same of them.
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
                       const string& expected) {
  for (int i = 0; i < kImplementationCount; ++i) {
    // The CLI has one flag for the phrases and the learning data.
    const string lost = "ok, learning lost";
    string wanted = expected;
    if (i == kCLI && !wanted.compare(0, lost.size(), lost))
      wanted.replace(0, lost.size(), "false");
    const string actual = ImportOutcome((Implementation)i, name, path);
    if (actual == wanted) continue;
    std::cerr << "FAIL import " << name << " [" << kNames[i]
              << "]\n  expected: " << wanted << "\n  actual:   " << actual
              << std::endl;
    failures++;
  }
}

static void Expect(const string& name, const string& contents,
                   const string& expected) {
  const string path = g_root + "/" + name + ".txt";
  WriteBytes(path, contents);
  ExpectPath(name, path, expected);
}

static void TestImports() {
  const string header = "MJSR version 1.0.0\n";
  const string one = "測試\tㄘㄜˋ,ㄕˋ\t-3.0\t0.5\n";
  Expect("plain", header + one,
         "ok / 測試|2|-3.0|0.5 / kept");
  Expect("two-fields", header + "測試 ㄘㄜˋ,ㄕˋ\n",
         "ok / 測試|2|-1.0|0.0 / kept");
  Expect("three-fields", header + "測試 ㄘㄜˋ,ㄕˋ -3.0\n",
         "ok / 測試|2|-3.0|0.0 / kept");
  Expect("comments", header + "# note\n#note\n#\n\n" + one,
         "ok / 測試|2|-3.0|0.5 / kept");
  Expect("hash-phrase", header + "#試\tㄅ,ㄕˋ\t-3.0\t0.0\n",
         "ok / #試|2|-3.0|0.0 / kept");
  Expect("hash-alone", header + "#\tㄅ\t-3.0\t0.0\n",
         "ok / #|1|-3.0|0.0 / kept");
  Expect("disabled-line", header + "#" + one,
         "ok /  / kept");
  Expect("old-weights", header + "測試\tㄘㄜˋ,ㄕˋ\t0.001\t0.0\n",
         "ok / 測試|2|-1.0|0.0 / kept");
  Expect("duplicate", header + one + one,
         "ok / 測試|2|-3.0|0.5 / kept");
  Expect("bad-reading", header + "測試\tㄘㄜˋ\t-3.0\t0.0\n測試\tabc\t-3.0\t0.0\n",
         "ok /  / kept");
  Expect("crlf", Replace(header + one, "\n", "\r\n"),
         "ok / 測試|2|-3.0|0.5 / kept");
  Expect("cr", Replace(header + one, "\n", "\r"),
         "ok / 測試|2|-3.0|0.5 / kept");
  Expect("wide-space", header + "測試　ㄘㄜˋ,ㄕˋ　-3.0　0.5\n",
         "ok / 測試|2|-3.0|0.5 / kept");
  Expect("space-in-phrase", header + "測 試\tㄘㄜˋ,ㄅ,ㄕˋ\t-3.0\t0.0\n",
         "ok / 測 試|3|-3.0|0.0 / kept");
  Expect("wide-space-in-phrase", header + "測　試\tㄘㄜˋ,ㄅ,ㄕˋ\t-3.0\t0.0\n",
         "ok / 測　試|3|-3.0|0.0 / kept");
  Expect("variation-selector", header + "測\U000E0100試\tㄘㄜˋ,ㄕˋ\t-3.0\t0.0\n",
         "ok / 測󠄀試|2|-3.0|0.0 / kept");
  Expect("variation-selector-read", header + "測\U000E0100試\tㄘㄜˋ,ㄅ,ㄕˋ\t-3.0\t0.0\n",
         "ok / 測󠄀試|3|-3.0|0.0 / kept");
  Expect("bom", "\xEF\xBB\xBF" + header + one,
         "ok / 測試|2|-3.0|0.5 / kept");
  Expect("lowercase-header", "mjsr version 1.0.0\n" + one,
         "ok / 測試|2|-3.0|0.5 / kept");
  Expect("no-header", "nothing\n" + one,
         "false /  / kept");
  Expect("empty", "",
         "false /  / kept");
  Expect("invalid-utf8-line", header + "\xB4\xFA\xB8\xD5\tㄘㄜˋ,ㄕˋ\t-3.0\t0.0\n" + one,
         "ok / 測試|2|-3.0|0.5 / kept");
  Expect("invalid-utf8-only", header + "\xB4\xFA\xB8\xD5\t\xB4\xFA\n",
         "false /  / kept");
  Expect("no-final-newline", header + one.substr(0, one.size() - 1),
         "ok / 測試|2|-3.0|0.5 / kept");
  Expect("block", header + one + Block(kBigramBlock),
         "ok / 測試|2|-3.0|0.5 / imported");
  Expect("block-crlf", Replace(header + one + Block(kBigramBlock), "\n", "\r\n"),
         "ok / 測試|2|-3.0|0.5 / imported");
  Expect("block-bad-schema", header + one + Block("CREATE TABLE user_bigram_cache (qstring);INSERT INTO user_bigram_cache VALUES ('x')"),
         "ok, learning lost / 測試|2|-3.0|0.5 / kept");
  Expect("block-garbage", header + one + "<database>\nzz00\n</database>\n",
         "ok, learning lost / 測試|2|-3.0|0.5 / kept");
  Expect("block-odd-digit", header + one + Replace(Block(kBigramBlock), "\n</database>", "0\n</database>"),
         "ok / 測試|2|-3.0|0.5 / imported");
  const string block = Block(kBigramBlock);
  const string half = block.substr(0, block.size() / 2);
  Expect("block-truncated", header + one + half,
         "ok, learning lost / 測試|2|-3.0|0.5 / kept");
  Expect("block-missing-half", header + one + half + "\n</database>\n",
         "ok, learning lost / 測試|2|-3.0|0.5 / kept");
  Expect("block-missing-line", header + one + block.substr(0, 71) + block.substr(132),
         "ok, learning lost / 測試|2|-3.0|0.5 / kept");
  Expect("block-missing-first-line", header + one + "<database>\n" + block.substr(72),
         "ok, learning lost / 測試|2|-3.0|0.5 / kept");
  Expect("voicing-mark", header + "ｶﾞ\tㄍㄚ\t-3.0\t0.0\n",
         "ok / ｶﾞ|1|-3.0|0.0 / kept");
  ExpectPath("missing", g_root + "/absent",
         "false /  / kept");
  ExpectPath("directory", g_root,
         "false /  / kept");
}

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

static const char kExpectedExport[] =
    "MJSR version 1.0.0\n"
    "測試\tㄘㄜˋ,ㄕˋ\t-3.0\t0.5\n"
    "側室\tㄘㄜˋ,ㄕˋ\t-1.0\t0.0\n"
    "無音\t\t-3.0\t0.0\n"
    "#測試\tㄅ,ㄘㄜˋ,ㄕˋ\t-1.5\t0.0\n"
    "測 試\tㄅ,ㄘㄜˋ,ㄕˋ\t-1.5\t0.0\n"
    "測　試\tㄅ,ㄘㄜˋ,ㄕˋ\t-1.5\t0.0\n"
    "測󠄀試\tㄘㄜˋ,ㄕˋ\t-1.5\t0.0\n"
    "\n"
    "# What follows is the \"Automatic Learning\" database, do not remove this\n";

// Whatever wrote the file; 無音 has no reading to import it by.
static const char kExpectedCrossImport[] =
    "測試;側室;#測試;測 試;測　試;測\U000E0100試";

static void TestExports() {
  string files[kImplementationCount];
  for (int i = 0; i < kImplementationCount; ++i) {
    Subject subject((Implementation)i, "export");
    FillForExport(subject.db());
    files[i] = g_root + "/export-" + kNames[i] + ".txt";
    CHECK(subject.exportTo(files[i]));
    const string text = ReadBytes(files[i]);
    const string phrases = text.substr(0, text.find("<database>"));
    if (phrases != kExpectedExport) {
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
      if (phrases != kExpectedCrossImport) {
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
      if (outcome != "ok / 測試") {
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
    if (outcome != "false / ") {
      std::cerr << "FAIL locked [" << kNames[i] << "]: " << outcome
                << std::endl;
      failures++;
    }
    // Nothing may be left open that would fail the next attempt.
    CHECK(subject.import(path) == "ok");
    CHECK(Rows(subject.db(), "SELECT current FROM user_unigrams") == "測試");
  }
}

// A phrase that cannot be written takes the ones before it back out.
static void TestFailedInsertRollsBack() {
  const string path = g_root + "/failing.txt";
  WriteBytes(path,
             "MJSR version 1.0.0\n測試\tㄘㄜˋ,ㄕˋ\t-3.0\t0.5\n"
             "側室\tㄘㄜˋ,ㄕˋ\t-3.0\t0.5\n" +
                 Block(kBigramBlock));
  for (int i = 0; i < kImplementationCount; ++i) {
    Subject subject((Implementation)i, "failing");
    Execute(subject.db(),
            "INSERT INTO user_bigram_cache VALUES ('old', 'a', 'kept', -2.0);"
            "CREATE TRIGGER refuse BEFORE INSERT ON user_unigrams WHEN "
            "NEW.current = '側室' BEGIN SELECT RAISE(ABORT, 'refused'); END");
    CHECK(subject.import(path) == "false");
    CHECK(Rows(subject.db(), "SELECT current FROM user_unigrams").empty());
    CHECK(Rows(subject.db(), "SELECT current FROM user_bigram_cache") ==
          "kept");
    Execute(subject.db(), "DROP TRIGGER refuse");
    CHECK(subject.import(path) == "ok");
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
  TestFailedInsertRollsBack();
  TestExportToMissingDirectoryFails();

  [pool release];
  if (failures) {
    std::cerr << failures << " check(s) failed" << std::endl;
    return 1;
  }
  std::cout << "TestUserPhraseArchiveParity: OK" << std::endl;
  return 0;
}
