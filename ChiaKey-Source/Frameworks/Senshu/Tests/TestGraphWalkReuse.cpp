// Graph::fastWalk() keeps its columns between walks; whatever it reuses has to
// give the walk a fresh graph would.
#include <stdint.h>

#include <iostream>

#include "Graph.h"
#include "LanguageModel.h"

using namespace std;
using namespace Manjusri;

static int failures = 0;

#define CHECK(cond)                                         \
  do {                                                      \
    if (!(cond)) {                                          \
      cerr << "FAIL " << __LINE__ << ": " << #cond << endl; \
      failures++;                                           \
    }                                                       \
  } while (0)

static OVSQLiteConnection* BuildFixture() {
  OVSQLiteConnection* db = OVSQLiteConnection::Open(":memory:");
  if (!db) return 0;

  db->execute("CREATE TABLE unigrams (qstring, current, probability, backoff)");
  db->execute("CREATE TABLE bigrams (qstring, previous, current, probability)");

  db->execute("INSERT INTO unigrams VALUES('*', '*', -8.0, 0.0)");
  db->execute("INSERT INTO unigrams VALUES('!', '!', 0.0, 0.0)");
  db->execute("INSERT INTO unigrams VALUES('$', '$', 0.0, 0.0)");

  db->execute("INSERT INTO unigrams VALUES('R1', 'ONE', -2.0, 0.0)");
  db->execute("INSERT INTO unigrams VALUES('R2', 'TWO', -2.0, 0.0)");
  db->execute("INSERT INTO unigrams VALUES('R3', 'THREE', -2.0, 0.0)");
  // wins over ONE + TWO only while longer words get a bonus
  db->execute("INSERT INTO unigrams VALUES('R1R2', 'PHRASE', -2.0, 0.0)");

  return db;
}

static const string Walk(Graph& graph) {
  return FastPathAsString(graph.fastWalk("", Location(0, 0)));
}

int main() {
  OVSQLiteConnection* db = BuildFixture();
  if (!db) {
    cerr << "cannot open fixture" << endl;
    return 1;
  }

  Node::SetPhraseLengthBonus(1.0);
  // Scoped: statements must be finalized before delete db below.
  {
    LanguageModel lm(db, 0, false, false, false, false, false);
    Node::SetUNK(lm.UNKUnigram().probability, lm.UNKUnigram().backoff);

    Graph graph(&lm);
    graph.clear();
    graph.insertQueryBlockAndBuild("R1", 1);
    CHECK(Walk(graph) == "!ONE$");
    graph.insertQueryBlockAndBuild("R2", 2);
    CHECK(Walk(graph) == "!PHRASE$");
    graph.insertQueryBlockAndBuild("R3", 3);
    CHECK(Walk(graph) == "!PHRASETHREE$");

    // a changed length bonus rescores columns the graph alone would keep
    Node::SetPhraseLengthBonus(-5.0);
    CHECK(Walk(graph) == "!ONETWOTHREE$");
    Node::SetPhraseLengthBonus(1.0);
    CHECK(Walk(graph) == "!PHRASETHREE$");

    // typing in the middle and deleting there match a graph built in one go
    graph.removeQueryBlockAndBuild(2);
    CHECK(Walk(graph) == "!ONETHREE$");
    graph.insertQueryBlockAndBuild("R2", 2);
    CHECK(Walk(graph) == "!PHRASETHREE$");

    // a start past the end has nothing left to walk, without overflowing
    FastPath past = graph.fastWalk("", Location(SIZE_MAX, 1));
    CHECK(past.size() == 1 && past[0].text.empty());
    past = graph.fastWalk("", Location(100, 0));
    CHECK(past.size() == 1 && past[0].text.empty());
    CHECK(Walk(graph) == "!PHRASETHREE$");
  }
  delete db;

  if (failures) {
    cerr << failures << " check(s) failed" << endl;
    return 1;
  }

  cout << "TestGraphWalkReuse: OK" << endl;
  return 0;
}
