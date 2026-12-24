// Removing a reading from the middle of a long word must drop the word too: a
// node reaching past both sides of the removed spot used to survive whole.
#include <iostream>

#include "Graph.h"
#include "LanguageModel.h"

using namespace std;
using namespace Manjusri;

int main() {
  OVSQLiteConnection* db = OVSQLiteConnection::Open(":memory:");
  if (!db) return 1;
  db->execute("CREATE TABLE unigrams (qstring, current, probability, backoff)");
  db->execute("CREATE TABLE bigrams (qstring, previous, current, probability)");
  db->execute("INSERT INTO unigrams VALUES('*', '*', -8.0, 0.0)");
  db->execute("INSERT INTO unigrams VALUES('!', '!', 0.0, 0.0)");
  db->execute("INSERT INTO unigrams VALUES('$', '$', 0.0, 0.0)");
  for (const char* digit : {"1", "2", "3", "4", "5"})
    db->execute("INSERT INTO unigrams VALUES('R%q', '%q', -2.0, 0.0)", digit,
                digit);
  db->execute("INSERT INTO unigrams VALUES('R1R2R3R4', 'FOUR', -2.0, 0.0)");
  db->execute("INSERT INTO unigrams VALUES('R1R2R3R4R5', 'FIVE', -2.0, 0.0)");

  int failures = 0;
  Node::SetPhraseLengthBonus(1.0);
  // Scoped: statements must be finalized before delete db below.
  {
    LanguageModel lm(db, 0, false, false, false, false, false);
    Node::SetUNK(lm.UNKUnigram().probability, lm.UNKUnigram().backoff);
    for (size_t length = 4; length <= 5; ++length) {
      for (size_t removed = 1; removed <= length; ++removed) {
        Graph graph(&lm);
        graph.clear();
        string expected = "!";
        for (size_t i = 1; i <= length; ++i) {
          graph.insertQueryBlockAndBuild("R" + to_string(i), i);
          if (i != removed) expected += to_string(i);
        }
        expected += "$";
        if (length == 5 && removed == 5) expected = "!FOUR$";
        graph.fastWalk("", Location(0, 0));
        graph.removeQueryBlockAndBuild(removed);
        const string walked =
            FastPathAsString(graph.fastWalk("", Location(0, 0)));
        if (walked != expected) {
          cerr << "FAIL removing " << removed << " of " << length << ": "
               << walked << ", expected " << expected << endl;
          ++failures;
        }
      }
    }
  }
  delete db;
  if (!failures) cout << "TestGraphRemoveInsideWord passed" << endl;
  return failures ? 1 : 0;
}
