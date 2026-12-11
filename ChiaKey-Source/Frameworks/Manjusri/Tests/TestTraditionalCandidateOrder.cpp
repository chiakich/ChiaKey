// Traditional Mandarin lists a reading's characters as Microsoft Bopomofo
// does: the user's one-character phrases first, then the lexicon's
// single_char_order, then everything else in table order.
#include <iostream>

#include "OVIMMandarinCandidateOrder.h"

using namespace std;
using namespace OpenVanilla;

static int failures = 0;

#define CHECK(cond)                                         \
  do {                                                      \
    if (!(cond)) {                                          \
      cerr << "FAIL " << __LINE__ << ": " << #cond << endl; \
      failures++;                                           \
    }                                                       \
  } while (0)

static string Join(const vector<string>& items) {
  string joined;
  for (size_t i = 0; i < items.size(); ++i) joined += (i ? " " : "") + items[i];
  return joined;
}

static string Ordered(OVSQLiteConnection* db, const string& qstring,
                      OVSQLiteConnection* userDB = 0) {
  vector<string> items;
  items.push_back("一");
  items.push_back("億");
  items.push_back("亦");
  items.push_back("意");
  items.push_back("ㄧˋ");
  OVIMMandarinOrderReadingCandidates(db, userDB, qstring, &items);
  return Join(items);
}

int main() {
  OVSQLiteConnection* db = OVSQLiteConnection::Open(":memory:");
  CHECK(db);
  if (!db) return 1;

  // no table, no learning database: the table order stands
  CHECK(Ordered(db, "5_") == "一 億 亦 意 ㄧˋ");

  db->execute(
      "CREATE TABLE single_char_order (qstring TEXT, current TEXT, rank "
      "INTEGER, PRIMARY KEY(qstring, current))");
  db->execute("INSERT INTO single_char_order VALUES('5_', '意', 0)");
  db->execute("INSERT INTO single_char_order VALUES('5_', '一', 1)");
  db->execute("INSERT INTO single_char_order VALUES('5_', '億', 2)");
  CHECK(Ordered(db, "5_") == "意 一 億 亦 ㄧˋ");
  // another reading's rows change nothing
  CHECK(Ordered(db, "F0") == "一 億 亦 意 ㄧˋ");

  // a session that only uses Traditional Mandarin: nothing attached yet, so
  // the module's own connection to the learning database answers
  OVSQLiteConnection* own = OVSQLiteConnection::Open(":memory:");
  own->execute(
      "CREATE TABLE user_unigrams (qstring, current, probability, backoff)");
  own->execute("INSERT INTO user_unigrams VALUES('5_', '翼', 0.001, 0)");
  own->execute("INSERT INTO user_unigrams VALUES('5_', '屹', 0.001, 0)");
  // equal legacy scores keep the order they were added in
  CHECK(Ordered(db, "5_", own) == "翼 屹 意 一 億 亦 ㄧˋ");

  db->execute("ATTACH DATABASE ':memory:' AS userdb");
  db->execute(
      "CREATE TABLE userdb.user_unigrams (qstring, current, probability, "
      "backoff)");
  db->execute("INSERT INTO userdb.user_unigrams VALUES('5_', '弈', -4.5, 0)");
  db->execute("INSERT INTO userdb.user_unigrams VALUES('5_', '亦', -1.0, 0)");
  // phrases are left to Smart Mandarin
  db->execute("INSERT INTO userdb.user_unigrams VALUES('5_', '意義', -1, 0)");
  // the user's own characters lead, most probable first; a duplicate later in
  // the list is dropped by the caller's unique push
  CHECK(Ordered(db, "5_") == "亦 弈 意 一 億 亦 ㄧˋ");
  // once attached, the attached table is the one read
  CHECK(Ordered(db, "5_", own) == "亦 弈 意 一 億 亦 ㄧˋ");
  delete own;

  CHECK(OVIMMandarinIsSingleCharacter("意"));
  CHECK(OVIMMandarinIsSingleCharacter("a"));
  CHECK(!OVIMMandarinIsSingleCharacter("意義"));
  CHECK(!OVIMMandarinIsSingleCharacter(""));

  delete db;
  if (failures) {
    cerr << failures << " check(s) failed" << endl;
    return 1;
  }
  cout << "TestTraditionalCandidateOrder: OK" << endl;
  return 0;
}
