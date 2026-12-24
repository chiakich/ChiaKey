// Sentence log: what a composition records, and how it lands on disk.
#include <sys/stat.h>
#include <sys/xattr.h>
#include <unistd.h>

#include <cstdio>
#include <fstream>
#include <sstream>
#include <iostream>
#include <string>
#include <vector>

#include "LanguageModel.h"
#include "OVIMSmartMandarin.h"

using namespace std;
using namespace Manjusri;
using namespace OpenVanilla;

static int failures = 0;

#define CHECK(cond)                                         \
  do {                                                      \
    if (!(cond)) {                                          \
      cerr << "FAIL " << __LINE__ << ": " << #cond << endl; \
      failures++;                                           \
    }                                                       \
  } while (0)

static OVSQLiteConnection* BuildFixture(const string& path) {
  remove(path.c_str());
  OVSQLiteConnection* db = OVSQLiteConnection::Open(path);
  if (!db) return 0;
  db->execute("CREATE TABLE unigrams (qstring, current, probability, backoff)");
  db->execute("CREATE TABLE bigrams (qstring, previous, current, probability)");
  db->execute("INSERT INTO unigrams VALUES('*', '*', -8.0, 0.0)");
  db->execute("INSERT INTO unigrams VALUES('!', '', 0.0, 0.0)");
  db->execute("INSERT INTO unigrams VALUES('$', '', 0.0, 0.0)");
  db->execute("INSERT INTO unigrams VALUES('R0', 'A', -1.0, 0.0)");
  db->execute("INSERT INTO unigrams VALUES('R1', 'P', -1.0, 0.0)");
  db->execute("INSERT INTO unigrams VALUES('R1', 'Q', -1.1, 0.0)");
  db->execute("INSERT INTO unigrams VALUES('R2', 'N', -1.3, 0.0)");
  return db;
}

static void Start(ManjusriComposer& composer, const vector<string>& readings) {
  composer.clear();
  for (size_t i = 0; i < readings.size(); i++)
    composer.insertAt(i + 1, readings[i]);
  composer.update();
}

static string Texts(const SentenceWords& words) {
  string result;
  for (const SentenceWord& word : words) result += word.text;
  return result;
}

static string FileBytes(const string& path) {
  ifstream in(path.c_str(), ios::binary);
  ostringstream bytes;
  bytes << in.rdbuf();
  return bytes.str();
}

static string QueryOne(OVSQLiteConnection* db, const char* sql) {
  OVSQLiteStatementRef st = db->prepare(sql);
  if (!st || st->step() != SQLITE_ROW) return string();
  const char* text = st->textOfColumn(0);
  return text ? text : "(null)";
}

int main(int argc, char** argv) {
  const string tempDir = argc > 1 ? argv[1] : "/tmp";
  const string lexiconPath = tempDir + "/sentence-log-lexicon.db";
  const string logPath = tempDir + "/sentence-log.db";
  remove(logPath.c_str());

  OVSQLiteConnection* lexicon = BuildFixture(lexiconPath);
  LanguageModel* lm = new LanguageModel(lexicon, 0, false, false, false, true,
                                        false);
  Node::SetUNK(lm->UNKUnigram().probability, lm->UNKUnigram().backoff);

  vector<SentenceRecord> records;

  // the walk's text before the pick, the pick, and what was committed
  {
    SentenceLogTracker tracker;
    tracker.setSink(&records);
    ManjusriComposer composer(lm);
    Start(composer, vector<string>({"R1", "R2"}));
    CHECK(Texts(composer.onScreenWords()) == "PN");

    tracker.beforePick(composer.onScreenWords());
    tracker.picked("candidate", 0, 1, "Q");
    vector<string> candidates =
        composer.collectCandidates(composer.cursorLeftBound(), false);
    for (size_t i = 0; i < candidates.size(); i++)
      if (candidates[i] == "Q") composer.chooseCandidate(i);
    tracker.beforePick(composer.onScreenWords());  // only the first one counts
    tracker.committed(composer.onScreenWords());

    CHECK(records.size() == 1);
    const SentenceRecord& record = records[0];
    CHECK(Texts(record.committed) == "QN");
    CHECK(record.hasShown && Texts(record.shown) == "PN");
    CHECK(record.committed.size() == 2 &&
          record.committed[0].readings == vector<string>({"R1"}));
    CHECK(record.picks.size() == 1 && record.picks[0].at == 0 &&
          record.picks[0].rank == 1 && record.picks[0].text == "Q");
    CHECK(record.time > 0);
  }

  // words shifted out of a long buffer still belong to the sentence
  {
    records.clear();
    SentenceLogTracker tracker;
    tracker.setSink(&records);
    ManjusriComposer composer(lm);
    Start(composer, vector<string>({"R0", "R1", "R2"}));
    SentenceWord head = composer.onScreenWords()[0];
    pair<bool, string> shifted = composer.shift();
    CHECK(shifted.first && shifted.second == "A");
    head.text = shifted.second;
    tracker.shifted(head);
    composer.update();

    tracker.beforePick(composer.onScreenWords());
    tracker.picked("candidate", 1, 0, "N");
    tracker.committed(composer.onScreenWords());

    CHECK(records.size() == 1);
    CHECK(Texts(records[0].committed) == "APN");
    CHECK(Texts(records[0].shown) == "APN");
    CHECK(records[0].picks[0].at == 2);
  }

  // no sink, or a discarded composition, records nothing
  {
    records.clear();
    SentenceLogTracker tracker;
    ManjusriComposer composer(lm);
    Start(composer, vector<string>({"R1"}));
    tracker.committed(composer.onScreenWords());
    CHECK(records.empty());

    tracker.setSink(&records);
    tracker.picked("candidate", 0, 1, "Q");
    tracker.discarded();
    tracker.committed(composer.onScreenWords());
    CHECK(records.size() == 1 && records[0].picks.empty() &&
          !records[0].hasShown);
    const vector<SentenceRecord> kept = records;
    records.clear();

    // a key handled under secure input taints the buffer: once secure input
    // ends, nothing of it is kept, until a commit or discard starts afresh
    tracker.taint();
    tracker.setSink(&records);
    tracker.picked("candidate", 0, 1, "Q");
    tracker.shifted(composer.onScreenWords()[0]);
    tracker.committed(composer.onScreenWords());
    CHECK(records.empty());
    tracker.committed(composer.onScreenWords());
    CHECK(records.size() == 1);
    records.clear();

    tracker.taint();
    tracker.discarded();
    tracker.committed(composer.onScreenWords());
    CHECK(records.size() == 1);
    records = kept;
  }

  // the store: owner-only, JSON columns, and rows past the window go
  {
    SentenceLogStore store(logPath, "abc1234");
    CHECK(store.flush(&records));
    CHECK(records.empty());

    struct stat info;
    CHECK(stat(logPath.c_str(), &info) == 0 && (info.st_mode & 0777) == 0600);

    OVSQLiteConnection* db = OVSQLiteConnection::Open(logPath);
    CHECK(QueryOne(db, "SELECT build FROM sentences") == "abc1234");
    CHECK(QueryOne(db, "SELECT committed FROM sentences") ==
          "[{\"r\":[\"R1\"],\"t\":\"P\"}]");
    CHECK(QueryOne(db, "SELECT shown FROM sentences") == "(null)");
    CHECK(QueryOne(db, "SELECT picks FROM sentences") == "[]");
    db->execute(
        "INSERT INTO sentences (time, committed) VALUES(1, 'EXPIRED-TEXT')");
    delete db;

    SentenceRecord record;
    record.time = 2000000000;
    SentenceWord word;
    word.readings.push_back("_passthru_\"a\\ ");
    word.text = "x\ty";
    record.committed.push_back(word);
    record.hasShown = true;
    record.shown = record.committed;
    records.push_back(record);
    CHECK(store.flush(&records));

    db = OVSQLiteConnection::Open(logPath);
    CHECK(QueryOne(db, "SELECT count(*) FROM sentences") == "2");
    CHECK(QueryOne(db, "SELECT count(*) FROM sentences WHERE time = 1") == "0");
    // the expired row is vacuumed away, not left in a free page
    CHECK(FileBytes(logPath).find("EXPIRED-TEXT") == string::npos);
    CHECK(QueryOne(db, "SELECT shown FROM sentences WHERE time = 2000000000") ==
          "[{\"r\":[\"_passthru_\\\"a\\\\ \"],\"t\":\"x\\u0009y\"}]");
    delete db;

    // out of Time Machine, and no journal left beside it
    CHECK(getxattr(logPath.c_str(),
                   "com.apple.metadata:com_apple_backup_excludeItem", 0, 0, 0,
                   0) > 0);
    CHECK(access((logPath + "-journal").c_str(), F_OK) != 0);
  }

  // a planted symlink is refused, and its target left alone
  {
    const string target = tempDir + "/sentence-log-target";
    const string linked = tempDir + "/sentence-log-link.db";
    remove(linked.c_str());
    { ofstream out(target.c_str()); out << "keep"; }
    chmod(target.c_str(), 0644);
    CHECK(symlink(target.c_str(), linked.c_str()) == 0);
    SentenceLogStore store(linked, "abc1234");
    SentenceRecord record;
    record.time = 2000000002;
    SentenceWord word;
    word.readings.push_back("R1");
    word.text = "P";
    record.committed.push_back(word);
    vector<SentenceRecord> pending(1, record);
    CHECK(!store.flush(&pending));
    CHECK(pending.size() == 1);
    struct stat info;
    CHECK(stat(target.c_str(), &info) == 0 && (info.st_mode & 0777) == 0644);
    CHECK(FileBytes(target) == "keep");
    remove(linked.c_str());
    remove(target.c_str());
  }

  // a copy restored with looser permissions is tightened on the next open
  {
    chmod(logPath.c_str(), 0644);
    SentenceLogStore store(logPath, "abc1234");
    SentenceRecord record;
    record.time = 2000000001;
    SentenceWord word;
    word.readings.push_back("R1");
    word.text = "P";
    record.committed.push_back(word);
    records.push_back(record);
    CHECK(store.flush(&records));
    struct stat info;
    CHECK(stat(logPath.c_str(), &info) == 0 && (info.st_mode & 0777) == 0600);
  }

  delete lm;
  delete lexicon;
  remove(lexiconPath.c_str());
  remove(logPath.c_str());

  if (failures) {
    cerr << failures << " check(s) failed" << endl;
    return 1;
  }
  cout << "TestSentenceLog: OK" << endl;
  return 0;
}
