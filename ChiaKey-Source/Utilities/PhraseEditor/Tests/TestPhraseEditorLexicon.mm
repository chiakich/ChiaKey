// Checks which lexicon PEUserPhraseStore reads -- the store behind the Phrase
// Editor and the phrase features of Preferences. It has to agree with the
// input method: an installed V2 package when that is usable, the V1 lexicon
// otherwise, and nothing written into the package either way.
//
// Runs against a temporary home (CFFIXED_USER_HOME); main() refuses to run if
// the store resolves anywhere else.
#import <Foundation/Foundation.h>
#include <fcntl.h>
#include <sqlite3.h>
#include <sys/file.h>
#include <unistd.h>

#include <filesystem>
#include <iostream>
#include <map>
#include <string>

#include "LexiconPackageFixture.h"
#import "Mandarin.h"
#import "PEUserPhraseStore.h"

using namespace std;
using Formosa::Mandarin::BPMF;
using LexiconPackageFixture::ReadAll;
using LexiconPackageFixture::WriteAll;
namespace fs = std::filesystem;

static int failures = 0;
static NSString *g_home = nil;

#define CHECK(cond)                                         \
  do {                                                      \
    if (!(cond)) {                                          \
      cerr << "FAIL " << __LINE__ << ": " << #cond << endl; \
      failures++;                                           \
    }                                                       \
  } while (0)

static string Q(const string &composed) {
  return BPMF::FromComposedString(composed).absoluteOrderString();
}

static string UserDataPath(const string &name) {
  return string([g_home UTF8String]) + "/Library/Application Support/ChiaKey/" +
         name;
}

@interface PEUserPhraseStore (TestingSeam)
- (NSMutableArray *)_lexiconCandidatePaths;
@end

// CFFIXED_USER_HOME cannot move the store's bundle lookup, which would hand
// back an installed ChiaKey's lexicon when the fixture is not picked.
@interface PEConfinedStore : PEUserPhraseStore
@end

@implementation PEConfinedStore
- (NSMutableArray *)_lexiconCandidatePaths {
  NSMutableArray *confined = [NSMutableArray array];
  for (NSString *path in [super _lexiconCandidatePaths]) {
    if ([path hasPrefix:g_home]) [confined addObject:path];
  }
  return confined;
}
@end

static string UnigramSQL(const string &reading, double probability) {
  return "INSERT INTO unigrams VALUES ('" + Q(reading) + "', '\xe9\x87\x8d', " +
         to_string(probability) + ", 0.0);";
}

static double ProbabilityOf(const string &phrase) {
  sqlite3 *db = NULL;
  sqlite3_open(UserDataPath("SmartMandarinUserData.db").c_str(), &db);
  sqlite3_stmt *st = NULL;
  double probability = 999.0;
  if (sqlite3_prepare_v2(
          db, "SELECT probability FROM user_unigrams WHERE current = ?", -1,
          &st, NULL) == SQLITE_OK) {
    sqlite3_bind_text(st, 1, phrase.c_str(), -1, SQLITE_TRANSIENT);
    if (sqlite3_step(st) == SQLITE_ROW)
      probability = sqlite3_column_double(st, 0);
    sqlite3_finalize(st);
  }
  sqlite3_close(db);
  return probability;
}

static map<string, string> Snapshot(const fs::path &directory) {
  map<string, string> files;
  for (fs::recursive_directory_iterator it(directory), end; it != end; ++it)
    if (it->is_regular_file())
      files[fs::relative(it->path(), directory).string()] =
          ReadAll(it->path().string());
  return files;
}

// Whether a cleanup could take the package now.
static bool InUse(const fs::path &package) {
  const int fd = open((package / "in-use.lock").c_str(), O_RDONLY);
  if (fd < 0) return false;
  const bool held = flock(fd, LOCK_EX | LOCK_NB) != 0;
  if (!held) flock(fd, LOCK_UN);
  close(fd);
  return held;
}

static NSString *ReadingOfZhong(PEUserPhraseStore *store) {
  return [[store readingsForCharacter:@"重"] objectAtIndex:0];
}

int main(int argc, const char **argv) {
  @autoreleasepool {
    if (argc < 2) {
      cerr << "usage: TestPhraseEditorLexicon <temp home>" << endl;
      return 2;
    }
    g_home =
        [[NSString stringWithUTF8String:argv[1]] stringByStandardizingPath];
    NSString *resolved = [NSHomeDirectory() stringByStandardizingPath];
    if (![resolved isEqualToString:g_home]) {
      cerr << "refusing to run: home is " << [NSHomeDirectory() UTF8String]
           << ", expected " << [g_home UTF8String] << endl;
      return 2;
    }

    // V1 reads 重 as ㄓㄨㄥˋ, the package as ㄔㄨㄥˊ.
    fs::create_directories(UserDataPath("Lexicons/active"));
    sqlite3 *v1 = NULL;
    sqlite3_open(UserDataPath("Lexicons/active/ChiaKeySource.db").c_str(), &v1);
    const string v1SQL =
        "CREATE TABLE unigrams (qstring, current, probability, backoff);" +
        UnigramSQL("ㄓㄨㄥˋ", -2.5);
    CHECK(sqlite3_exec(v1, v1SQL.c_str(), NULL, NULL, NULL) == SQLITE_OK);
    sqlite3_close(v1);

    PEUserPhraseStore *store = [[PEConfinedStore alloc] init];
    CHECK([store isAvailable]);

    // No package yet: the V1 lexicon, and its own prior.
    CHECK([ReadingOfZhong(store) isEqualToString:@"ㄓㄨㄥˋ"]);
    CHECK([store addPhrase:@"重"] != nil);
    CHECK(ProbabilityOf("\xe9\x87\x8d") == -2.5);

    string error;
    const string root = UserDataPath("LexiconV2");
    const string packaged =
        LexiconPackageFixture::Install(root, UnigramSQL("ㄔㄨㄥˊ", -4.0), &error);
    if (packaged.empty()) {
      cerr << "FAIL: fixture package: " << error << endl;
      return 1;
    }
    const fs::path package = fs::path(packaged).parent_path();
    const map<string, string> before = Snapshot(root);

    // The store is still holding V1; a session's end makes it look again.
    CHECK([ReadingOfZhong(store) isEqualToString:@"ㄓㄨㄥˋ"]);
    [store beginEditingSession];
    [store endEditingSession];

    [store beginEditingSession];
    CHECK([store isLexiconAvailable]);
    CHECK([ReadingOfZhong(store) isEqualToString:@"ㄔㄨㄥˊ"]);
    CHECK(InUse(package));
    // -1.0 whatever the package's numbers are: V1 engines share this database
    CHECK([store addPhrase:@"重重"] != nil);
    CHECK(ProbabilityOf("\xe9\x87\x8d\xe9\x87\x8d") == -1.0);
    [store endEditingSession];
    CHECK(!InUse(package));
    CHECK(Snapshot(root) == before);

    // A store whose bigrams no longer pair with the lexicon is what the input
    // method refuses, so the editor is back on V1 with it.
    const string storePath = (package / "bigrams.ckb").string();
    string damaged = ReadAll(storePath);
    damaged[8] ^= 0x01;
    LexiconPackageFixture::MakeWritable(storePath);
    CHECK(WriteAll(storePath, damaged));
    CHECK([ReadingOfZhong(store) isEqualToString:@"ㄓㄨㄥˋ"]);
    CHECK(!InUse(package));
    [store release];

    if (failures) {
      cerr << failures << " check(s) failed" << endl;
      return 1;
    }
    cout << "TestPhraseEditorLexicon: OK" << endl;
  }
  return 0;
}
