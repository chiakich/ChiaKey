// Graph::fastWalk(): a later node's bigram may revise an earlier node's text.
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
  db->execute("CREATE TABLE user_bigram_cache (qstring, previous, current, probability)");
  db->execute("CREATE TABLE user_candidate_override_cache (qstring, current)");
  db->execute("CREATE TABLE user_learning_stats (store, qstring, selection_count, last_used)");
  db->execute("CREATE UNIQUE INDEX user_learning_stats_key ON user_learning_stats (store, qstring)");
  db->execute("CREATE UNIQUE INDEX ovr_u ON user_candidate_override_cache (qstring)");
  db->execute("CREATE UNIQUE INDEX big_u ON user_bigram_cache (qstring)");

  db->execute("INSERT INTO unigrams VALUES('*', '*', -8.0, 0.0)");
  db->execute("INSERT INTO unigrams VALUES('!', '!', 0.0, 0.0)");
  db->execute("INSERT INTO unigrams VALUES('$', '$', 0.0, 0.0)");

  // the 在/再 + 換 shape: P narrowly leads Q, but only Q has a bigram into N
  db->execute("INSERT INTO unigrams VALUES('R1', 'P', -1.0, 0.0)");
  db->execute("INSERT INTO unigrams VALUES('R1', 'Q', -1.1, 0.0)");
  db->execute("INSERT INTO unigrams VALUES('R2', 'N', -1.3, 0.0)");
  db->execute("INSERT INTO unigrams VALUES('R2', 'M', -1.4, 0.0)");
  db->execute("INSERT INTO bigrams VALUES('R1 R2', 'Q', 'N', -0.2)");

  // no bigram, and the two texts tie
  db->execute("INSERT INTO unigrams VALUES('R3', 'T', -1.0, 0.0)");
  db->execute("INSERT INTO unigrams VALUES('R3', 'U', -1.0, 0.0)");
  db->execute("INSERT INTO unigrams VALUES('R4', 'V', -1.0, 0.0)");

  return db;
}

static const Node* NodeWithText(const Graph& graph, size_t atIndex,
                                const string& text) {
  CandidateVector candidates = graph.candidatesAtIndex(atIndex);
  for (size_t i = 0; i < candidates.size(); ++i)
    if (candidates[i].first.first == text) return &*candidates[i].second;
  return 0;
}

static const string Walk(Graph& graph, const char* first, const char* second) {
  graph.clear();
  graph.insertQueryBlockAndBuild(first, 1);
  graph.insertQueryBlockAndBuild(second, 2);
  return FastPathAsString(graph.fastWalk("", Location(0, 0)));
}

int main() {
  OVSQLiteConnection* db = BuildFixture();
  if (!db) {
    cerr << "cannot open fixture" << endl;
    return 1;
  }

  {
    LanguageModel lm(db, 0, false, false, false, true, true);
    Node::SetUNK(lm.UNKUnigram().probability, lm.UNKUnigram().backoff);
    Graph graph(&lm);

    CHECK(Walk(graph, "R1", "R2") == "!QN$");
    CHECK(Walk(graph, "R3", "R4") == "!TV$");

    // the user overrides the revised node back
    Walk(graph, "R1", "R2");
    const Node* node = NodeWithText(graph, 1, "P");
    CHECK(node != 0);
    if (node) {
      graph.overrideNodeCandidate(*node, "P", false);
      CHECK(FastPathAsString(graph.fastWalk("", Location(0, 0))) == "!PN$");
    }

    // shifting the head out commits what the walk showed, not P
    Walk(graph, "R1", "R2");
    {
      FastPath path = graph.fastWalk("", Location(0, 0));
      pair<bool, string> shifted = graph.shiftNodeAndMaintainPathWalk(
          *path[1].nodePointer, *path[2].nodePointer, path[1].text,
          path[2].text);
      CHECK(shifted.first && shifted.second == "Q");
      CHECK(FastPathAsString(graph.fastWalk("", Location(0, 0))) == "!N$");
    }

    // R2 corrected to M still scores with Q's bigram into N; R1 must stay P
    lm.cacheContextOverrideSelection("R1", "R2", "M");
    CHECK(Walk(graph, "R1", "R2") == "!PM$");
  }
  delete db;

  if (failures) {
    cerr << failures << " check(s) failed" << endl;
    return 1;
  }
  cout << "TestGraphWalkRevisesEarlierText: OK" << endl;
  return 0;
}
