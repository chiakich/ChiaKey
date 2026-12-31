/*
Copyright (c) 2012, Yahoo! Inc.  All rights reserved.
Copyrights licensed under the New BSD License. See the accompanying LICENSE
file for terms.
*/

#ifndef Graph_h
#define Graph_h

#include <stdint.h>

#include <deque>
#include <tuple>
#include <unordered_map>

#include "Node.h"

namespace Senshu {
using namespace std;

typedef pair<StringScorePair, NodeSet::const_iterator>
    StringScoreNodeSetIteratorPair;
typedef vector<StringScoreNodeSetIteratorPair> Path;

class PathNode {
 public:
  PathNode(const string& pText, double pScore, NodeSet::const_iterator pPointer)
      : text(pText), score(pScore), nodePointer(pPointer) {}

  string text;
  double score;
  NodeSet::const_iterator nodePointer;
};

typedef vector<PathNode> FastPath;

ostream& operator<<(ostream& stream, const FastPath& path);

inline ostream& operator<<(ostream& stream, const FastPath& path) {
  for (vector<PathNode>::const_iterator iter = path.begin(); iter != path.end();
       ++iter) {
    Location loc = (*(*iter).nodePointer).location();

    stream << (*iter).text << " (" << loc.first << ", " << loc.second << ", "
           << (*iter).score << ") -> ";
  }
  stream << "END";
  return stream;
}

typedef pair<pair<string, size_t>, NodeSet::const_iterator> Candidate;
typedef vector<Candidate> CandidateVector;

enum CandidateOrigin { kCandidateOriginUnigram = 0, kCandidateOriginBigram = 1 };

// the walked text preceding a node that starts at `start`: the path node
// ending there, or the composed character just before it inside a longer one
inline const string PreviousTextOnPath(const FastPath& path, size_t start) {
  for (FastPath::const_iterator fpiter = path.begin();
       fpiter != path.end() && fpiter + 1 != path.end(); ++fpiter) {
    const Node& node = *((*fpiter).nodePointer);
    size_t begin = node.location().first;
    size_t end = begin + node.location().second;

    if (end == start) return (*fpiter).text;
    if (begin < start && start < end) {
      vector<string> chars =
          OVUTF8Helper::SplitStringByCodePoint((*fpiter).text);
      size_t offset = start - begin;
      return offset <= chars.size() ? chars[offset - 1] : string();
    }
  }
  return string();
}

struct AnnotatedCandidate {
  AnnotatedCandidate(const string& t, size_t i, NodeSet::const_iterator n,
                     CandidateOrigin o)
      : text(t), indexInNode(i), node(n), origin(o) {}

  string text;
  size_t indexInNode;
  NodeSet::const_iterator node;
  CandidateOrigin origin;
};
typedef vector<AnnotatedCandidate> AnnotatedCandidateVector;

const string PathAsString(const Path& path);

inline const string PathAsString(const Path& path) {
  string result;
  for (Path::const_iterator iter = path.begin(); iter != path.end(); ++iter)
    result += (*iter).first.first;

  return result;
}

inline const string FastPathAsString(const FastPath& path) {
  string result;
  for (FastPath::const_iterator iter = path.begin(); iter != path.end(); ++iter)
    result += (*iter).text;

  return result;
}

inline const vector<string> FastPathAsTextSegments(const FastPath& path) {
  vector<string> results;
  for (FastPath::const_iterator iter = path.begin(); iter != path.end();
       ++iter) {
    const string& s = (*iter).text;
    if (s.length()) results.push_back(s);
  }

  return results;
}

ostream& operator<<(ostream& stream, const Candidate& candi);
ostream& operator<<(ostream& stream, const CandidateVector& cvec);

inline ostream& operator<<(ostream& stream, const Candidate& candi) {
  Location location = (*(candi.second)).location();
  string qstring = (*(candi.second)).queryString();
  stream << "candidate: " << candi.first.first << ", is the index "
         << candi.first.second << " of node at (" << location.first << ", "
         << location.second << "), qstring: " << qstring;
  return stream;
}

inline ostream& operator<<(ostream& stream, const CandidateVector& cvec) {
  for (CandidateVector::const_iterator iter = cvec.begin(); iter != cvec.end();
       ++iter) {
    stream << endl << *iter;
  }

  return stream;
}

class PathCompare {
 public:
  int operator()(const Path& p1, const Path& p2) const {
    double p1s = 0.0, p2s = 0.0;
    if (p1.size()) p1s = p1[0].first.second;

    if (p2.size()) p2s = p2[0].first.second;

    // sort in descending order
    return p1s > p2s;
  }
};

class NodeSetIteratorCompareByLength {
 public:
  int operator()(const NodeSet::const_iterator& i1,
                 const NodeSet::const_iterator& i2) const {
    return (*i1).location().second > (*i2).location().second;
  }
};

ostream& operator<<(ostream& stream, const Path& path);

inline ostream& operator<<(ostream& stream, const Path& path) {
  stream << "path: ";
  for (Path::const_iterator piter = path.begin(); piter != path.end();) {
    const StringScoreNodeSetIteratorPair& ssnsip = *piter;
    stream << ssnsip.first.first << "(" << ssnsip.first.second << ") at ("
           << (*(ssnsip.second)).location().first << ", "
           << (*(ssnsip.second)).location().second << ")";
    if (++piter != path.end()) stream << " <- ";
  }

  return stream;
}

ostream& operator<<(ostream& stream, const vector<Path>& paths);

inline ostream& operator<<(ostream& stream, const vector<Path>& paths) {
  size_t counter = 0;

  for (vector<Path>::const_iterator piter = paths.begin(); piter != paths.end();
       ++piter) {
    stream << endl << counter++ << ": " << *piter;
  }
  return stream;
}

class SubblockBuilder {
 public:
  SubblockBuilder() {
    map<string, string>& m = m_aliasMap;
#include "MandarinAlias.h"
  }

  vector<string> buildSubblockWithAlias(vector<string>::const_iterator begin,
                                        vector<string>::const_iterator end) {
    vector<string> results;

    if (begin == end) return results;

    string r1;
    string r2;

    // we only alias the first char
    r1 += *begin;
    if (m_aliasMap.find(*begin) != m_aliasMap.end()) {
      r2 += m_aliasMap[*begin];
    } else {
      r2 += *begin;
    }
    ++begin;

    for (; begin != end; ++begin) {
      r1 += *begin;
      r2 += *begin;
    }

    if (r1 != r2) {
      results.push_back(r1);
      results.push_back(r2);
      // cerr << "query has alias, r1 = " << r1 << ", r2 = " << r2 << endl;
    } else {
      results.push_back(r1);
    }

    return results;
  }

 protected:
  map<string, string> m_aliasMap;
};

class Graph {
 public:
  // does not own the language model
  // a span of 0 takes the lexicon's max_phrase_syllables
  Graph(LanguageModel* lm, size_t queryGenerationSpan = 0);

  void clear();
  void build(StringFilter* filter = 0);
  vector<Path> walk(const string& previous = "",
                    const Location& location = Location(0, 0),
                    bool aggressive = false);
  FastPath fastWalk(const string& previous = "",
                    const Location& location = Location(0, 0));

 protected:
  // fastWalk is a forward Viterbi over states (end position, text before
  // previous, previous text), the first text empty unless a trigram can still
  // use it. Each state keeps its best prefix score and a back-pointer; texts
  // are interned. The states survive between walks, so after typing at the
  // end only the columns the new reading reaches are scored again.
  struct FastWalkKey {
    size_t position;
    uint32_t beforePrevious;
    uint32_t previous;
    bool operator==(const FastWalkKey& other) const {
      return position == other.position &&
             beforePrevious == other.beforePrevious &&
             previous == other.previous;
    }
  };
  struct FastWalkKeyHash {
    size_t operator()(const FastWalkKey& key) const {
      uint64_t h = (uint64_t)key.position * 0x9E3779B97F4A7C15ULL;
      h ^= ((uint64_t)key.beforePrevious << 32 | key.previous) +
           0x9E3779B97F4A7C15ULL + (h << 6) + (h >> 2);
      return (size_t)(h ^ (h >> 29));
    }
  };
  struct WalkStep {
    FastWalkKey key;
    double score;
    // the step's own score, from which the path's suffix scores are rebuilt
    double weight;
    // the step before, -1 for the start
    int32_t back;
    // node index << 16 | candidate index where back expands; breaks ties the
    // way the old backward walk did, by the first such step in order
    uint32_t rank;
    Location nodeLocation;
    uint32_t nodeQuery;
  };
  struct WalkCache {
    WalkCache()
        : reusable(false),
          reusableThrough(0),
          start(0),
          model(0),
          nodeScoring(0) {
      intern(string());
    }
    // id 0 is the empty text
    uint32_t intern(const string& text);
    void clearSteps();
    void clearAll();
    unordered_map<string, uint32_t> ids;
    // a deque so that references stay valid while new texts are added
    deque<string> texts;
    // each text's trigram store id, looked up on first use
    vector<uint32_t> trigramIDs;
    vector<WalkStep> steps;
    unordered_map<FastWalkKey, int32_t, FastWalkKeyHash> index;
    vector<vector<int32_t> > columns;
    // columns up to reusableThrough still hold for the graph as it is
    bool reusable;
    size_t reusableThrough;
    // what the columns were scored under
    string previous;
    size_t start;
    const LanguageModel* model;
    ContextScoring scoring;
    unsigned nodeScoring;
    // per position: c_walkCorrected | c_walkOverridden | c_walkStarts
    vector<uint8_t> flags;
    // per position: how many nodes end there
    vector<uint32_t> ending;
  };
  enum {
    c_walkCorrected = 1,
    c_walkOverridden = 2,
    c_walkStarts = 4
  };
  WalkCache m_walkCache;
  void invalidateWalk() { m_walkCache.reusable = false; }
  // an edit that leaves every node ending at or before position as it was
  void limitWalkReuse(size_t position, bool keepsNone);
  // whether the path through (a, rankA) comes before the one through
  // (b, rankB) in the order the old backward walk tried them
  bool walkPrecedes(int32_t a, uint32_t rankA, int32_t b, uint32_t rankB) const;
  uint32_t walkTrigramID(uint32_t text);
  void walkRelax(int32_t from, uint32_t rank, size_t end, uint32_t text,
                 uint32_t beforePrevious, double weight,
                 NodeSet::const_iterator node);
  // top-64 measured the same as top-16 on the gold sets
  static const size_t c_walkCandidateLimit = 16;
  // where a node carrying a user correction starts; see fastWalk()
  set<size_t> m_correctedStarts;
  // the lexicon's context stores and weights, fixed for one fastWalk
  ContextScoring m_scoring;
  // What a walk step knows of the two texts before it, for trigram lookups.
  struct TrigramContext {
    uint32_t previousID;
    // the (beforePrevious, previous) prefix the next text would complete
    uint32_t prefix;
  };
  TrigramContext trigramContext(const string& previous,
                                const string& beforePrevious) const;
  // The weighted bonus for text; keepPrevious says whether a trigram starts
  // with (previous, text), so the step after text still needs previous.
  double trigramBonus(const TrigramContext& context, const string& text,
                      bool& keepPrevious) const;
  // the same two by trigram store ids, c_none for a text the store lacks
  TrigramContext trigramContextByID(uint32_t previousID,
                                    uint32_t beforePreviousID) const;
  double trigramBonusByID(const TrigramContext& context, uint32_t textID,
                          bool& keepPrevious) const;

  // memoized core of walk; aggressive is constant per top-level call, so the
  // per-call memo needs only (start position, previous text) as its key
  typedef map<pair<size_t, string>, vector<Path> > WalkMemo;
  vector<Path> walkMemoized(const string& previous, const Location& location,
                            bool aggressive, WalkMemo& memo);

 public:

  void setSource(const StringVector& source);

  double lastBuildTime();
  double lastWalkTime();

  StringVector queryBlocks() const;

  bool phraseCrossesForcedBreak(size_t begin, size_t length) const {
    return crossesForcedBreak(Location(begin, length));
  }

  // if cursorAtEndOfBlock == false (default), cursor must be in or just before
  // the block (Microsoft-style); set it to true for Apple-style candidate
  // search
  CandidateVector candidatesAtIndex(size_t atIndex,
                                    bool cursorAtEndOfBlock = false) const;

  // candidatesAtIndex() with context flags; the FastPath form resolves each
  // node's preceding text from the walked path
  AnnotatedCandidateVector annotatedCandidatesAtIndex(
      size_t atIndex, const string& previous,
      bool cursorAtEndOfBlock = false) const;
  AnnotatedCandidateVector annotatedCandidatesAtIndex(
      size_t atIndex, const FastPath& path,
      bool cursorAtEndOfBlock = false) const;

  bool overrideNodeCandidate(const Node& queryNode, const string& currentText,
                             bool cacheSelection = true);

  bool insertQueryBlockAndBuild(const string& newBlock, size_t atIndex,
                                StringFilter* filter = 0);
  bool removeQueryBlockAndBuild(size_t atIndex, StringFilter* filter = 0);
  bool toggleForcedBreakAt(size_t atIndex, StringFilter* filter = 0);
  bool hasForcedBreakAt(size_t atIndex) const {
    return m_forcedBreaks.count(atIndex) > 0;
  }
  // unlike toggleForcedBreakAt, keeps every node the break does not split
  void restoreForcedBreakAt(size_t atIndex) {
    if (!atIndex || atIndex >= m_source.size() - 1) return;
    m_forcedBreaks.insert(atIndex);
    for (NodeSet::iterator iter = m_nodes.begin(); iter != m_nodes.end();) {
      if (crossesForcedBreak((*iter).location()))
        iter = m_nodes.erase(iter);
      else
        ++iter;
    }
    invalidateWalk();
  }

  // this is used to "pop" the head node, be sure you pop the one in the path
  // with highest score
  pair<bool, string> shiftNodeAndMaintainPathWalk(const Node& targetNode);
  // holds the text without recording a correction
  bool pinNodeText(const Node& queryNode, const string& text);
  // keeps a word from before an edit on screen, a user's pick still as a pick
  bool keepWord(const Node& word, size_t at, const string& text);
  // offers text last at the node when the lexicon does not list it there
  bool ensureCandidate(const Node& queryNode, const string& text);

  // shownText/refNextText: what the walk displayed, when the caller has it
  pair<bool, string> shiftNodeAndMaintainPathWalk(
      const Node& targetNode, const Node& refNextNode,
      const string& shownText = string(),
      const string& refNextText = string());

  friend ostream& operator<<(ostream& stream, const Graph& graph);

 protected:
  void resetSource();
  bool crossesForcedBreak(const Location& location) const;
  void eraseBlocks(const Location& location);
  void rebuild(StringFilter* filter = 0);
  vector<NodeSet::const_iterator> nodesAtIndex(size_t atIndex,
                                               bool cursorAtEndOfBlock) const;
  void annotateNode(NodeSet::const_iterator node, const string& previous,
                    set<string>& seen, AnnotatedCandidateVector& results) const;

  LanguageModel* m_LM;

  // the building blocks
  StringVector m_source;
  NodeSet m_nodes;
  set<size_t> m_forcedBreaks;
  size_t m_queryGenerationSpan;

  double m_buildTime;
  double m_walkTime;

  SubblockBuilder m_subblockBuilder;
};

inline ostream& operator<<(ostream& stream, const Graph& graph) {
  stream << "graph: " << graph.m_nodes.size() << " nodes";

  for (NodeSet::const_iterator ni = graph.m_nodes.begin();
       ni != graph.m_nodes.end(); ++ni) {
    stream << endl << *ni;
    stream << endl << string(60, '=');
  }
  return stream;
}

inline Graph::Graph(LanguageModel* lm, size_t queryGenerationSpan)
    : m_LM(lm),
      m_queryGenerationSpan(
          queryGenerationSpan
              ? queryGenerationSpan
              : (lm ? lm->lexiconParameters()
                    : LexiconParameters())
                    .maxPhraseSyllables),
      m_buildTime(0.0),
      m_walkTime(0.0) {
  resetSource();
}

inline void Graph::clear() {
  // every text field keeps a graph, so an idle one must stay small
  m_walkCache = WalkCache();
  m_nodes.clear();
  m_source.clear();
  m_forcedBreaks.clear();
  m_buildTime = 0.0;
  m_walkTime = 0.0;
  resetSource();
}

inline void Graph::resetSource() {
  StringVector emptyVector;
  setSource(emptyVector);
}

inline void Graph::setSource(const StringVector& source) {
  invalidateWalk();
  m_source.clear();
  m_forcedBreaks.clear();
  m_source.push_back(m_LM->BOSQueryString());
  m_source.insert(m_source.end(), source.begin(), source.end());
  m_source.push_back(m_LM->EOSQueryString());
}

inline double Graph::lastBuildTime() { return m_buildTime; }

inline double Graph::lastWalkTime() { return m_walkTime; }

inline bool Graph::crossesForcedBreak(const Location& location) const {
  for (set<size_t>::const_iterator iter = m_forcedBreaks.begin();
       iter != m_forcedBreaks.end(); ++iter) {
    if (location.first < *iter && *iter < location.first + location.second)
      return true;
  }
  return false;
}

inline void Graph::eraseBlocks(const Location& location) {
  const size_t end = location.first + location.second;
  m_source.erase(m_source.begin() + location.first, m_source.begin() + end);
  set<size_t> relocatedBreaks;
  for (set<size_t>::const_iterator iter = m_forcedBreaks.begin();
       iter != m_forcedBreaks.end(); ++iter) {
    if (*iter < location.first)
      relocatedBreaks.insert(*iter);
    else if (*iter > end)
      relocatedBreaks.insert(*iter - location.second);
  }
  m_forcedBreaks = relocatedBreaks;
}

inline void Graph::rebuild(StringFilter* filter) {
  for (NodeSet::iterator iter = m_nodes.begin(); iter != m_nodes.end();)
    if ((*iter).holdsUnlistedText())
      ++iter;
    else
      iter = m_nodes.erase(iter);
  build(filter);
}

inline void Graph::build(StringFilter* filter) {
  invalidateWalk();
  // cerr << "build " << (filter ? "has filter" : "has no filter") << endl;

  m_buildTime = 0.0;
  OVBenchmark benchmark;
  benchmark.start();
  size_t builtBlocks = 0;

  StringVector& qblocks = m_source;
  vector<LocationStringPair> subblocks;

  for (StringVector::const_iterator qiter = qblocks.begin();
       qiter != qblocks.end(); ++qiter) {
    for (StringVector::const_iterator siter = qiter + 1;;) {
      size_t length = (size_t)(siter - qiter);
      if (length > m_queryGenerationSpan) break;

      size_t location = (size_t)(qiter - qblocks.begin());

      vector<string> sbs =
          m_subblockBuilder.buildSubblockWithAlias(qiter, siter);
      for (vector<string>::const_iterator si = sbs.begin(); si != sbs.end();
           ++si)
        subblocks.push_back(
            LocationStringPair(Location(location, length), *si));

      // subblocks.push_back(LocationStringPair(Location(location, length),
      // StringVectorHelper::CombineIntoString(SVH::SubVector(qiter, siter))));

      // we can't put ++siter in for, because if siter == qblocks.end() and we
      // ++siter, diaster ensues in MSC++
      if (siter != qblocks.end())
        ++siter;
      else
        break;
    }
  }

  // cerr << subblocks.size() << " subblocks to build" << endl;

  set<Location> aliasToIgnore;

  for (vector<LocationStringPair>::iterator sbiter = subblocks.begin();
       sbiter != subblocks.end(); ++sbiter) {
    Location& location = (*sbiter).first;

    if (aliasToIgnore.find(location) != aliasToIgnore.end()) continue;
    if (crossesForcedBreak(location)) continue;

    string& subblock = (*sbiter).second;

    // A node already built for this reading would only be dropped by the
    // insert below, so skip its queries -- unless its alias comes next and is
    // not built yet, since this subblock decides whether the alias is ignored.
    if (m_nodes.find(Node(location, subblock)) != m_nodes.end()) {
      vector<LocationStringPair>::const_iterator next = sbiter + 1;
      if (next == subblocks.end() || (*next).first != location ||
          m_nodes.find(Node(location, (*next).second)) != m_nodes.end())
        continue;
    }

    // cerr << "building " << subblock << endl;

    // query the current subblock's unigrams once and reuse below; a non-empty
    // result is also what isInDictionary() checks for.
    UnigramVector currentUnigrams = m_LM->findUnigrams(subblock, true, filter);

    // we only build subblocks with length > 2 only if the subblock can be found
    // in the LM
    if (location.second > 1 && currentUnigrams.empty()) {
      // cerr << "ignored 1" << endl;
      continue;
    }

    // and determine if the node already exists
    NodeSet::const_iterator existingNode;
    if ((existingNode = FindNodeAtLocation(m_nodes, location)) != m_nodes.end())
      if ((*existingNode).queryString() == subblock) {
        // cerr << "ignored 2" << endl;
        continue;
      }

    vector<NodeSet::const_iterator> precedingNodes =
        FindNodesPreceding(m_nodes, location);
    if (!precedingNodes.size()) {
      Node node(location, subblock);
      node.addSortedUnigrams(currentUnigrams);

      // candidate cache: nothing precedes this node, so only a correction the
      // user has shown to be general can apply here
      string cachedCurrentText;
      if (m_LM->overrideGeneralizesAcrossContexts(subblock, location.second))
        cachedCurrentText = m_LM->fetchCachedOverrideSelection(subblock);

      if (cachedCurrentText.size()) {
        node.adjustScoreWithSelection(cachedCurrentText);

        // because alias subblock comes next (with same location with aliased
        // qstring), we want to ignore it
        aliasToIgnore.insert(location);
      }

      m_nodes.insert(node);
      builtBlocks++;
      // cerr << "built 1" << endl;
      continue;
    }

    // now we build the block in relation to the preceding nodes; the set
    // keeps one node per (location, qstring), so grams from every preceding
    // reading are merged into that node -- building one node per predecessor
    // used to leave only the first predecessor's bigrams alive
    Node node(location, subblock);
    string cachedCurrentText;

    // candidate cache: a correction made after this exact preceding reading
    // wins, but only on the paths that go through that reading -- taking the
    // first predecessor that had one and applying it to the whole node let a
    // correction fire in contexts the user never made it in, and left which
    // correction won up to the node set's iteration order. The context-free
    // entry below is a fallback and only applies once the user has made the
    // same correction after several different readings.
    vector<pair<string, vector<string> > > contextPicks;

    for (vector<NodeSet::const_iterator>::iterator pniter =
             precedingNodes.begin();
         pniter != precedingNodes.end(); ++pniter) {
      const Node& pnode = **pniter;

      node.addSortedBigrams(m_LM->findBigramsForReadings(
          pnode.queryString(), subblock, filter));
      node.addUnigramBackoffs(
          m_LM->findUnigrams(pnode.queryString(), true, filter));

      string context = pnode.queryString();
      if (context == m_LM->BOSQueryString()) {
        const size_t next = location.first + location.second;
        context = next < qblocks.size() ? m_LM->sentenceStartContext(qblocks[next])
                                        : string();
      }
      const string contextPick =
          context.empty() ? string()
                          : m_LM->fetchCachedContextOverrideSelection(context,
                                                                      subblock);
      if (contextPick.size())
        contextPicks.push_back(
            pair<string, vector<string> >(contextPick, pnode.candidates()));
    }

    node.addSortedUnigrams(currentUnigrams);

    // After the unigrams: the pick has to be one of them to apply at all.
    for (vector<pair<string, vector<string> > >::const_iterator citer =
             contextPicks.begin();
         citer != contextPicks.end(); ++citer)
      node.addContextPick((*citer).first, (*citer).second);

    if (!contextPicks.size() &&
        m_LM->overrideGeneralizesAcrossContexts(subblock, location.second))
      cachedCurrentText = m_LM->fetchCachedOverrideSelection(subblock);

    if (cachedCurrentText.size())
      node.adjustScoreWithSelection(cachedCurrentText);

    if (cachedCurrentText.size() || contextPicks.size()) {
      // because alias subblock comes next (with same location with aliased
      // qstring), we want to ignore it
      aliasToIgnore.insert(location);
    }

    m_nodes.insert(node);
    builtBlocks++;
    // cerr << "built 2" << endl;
  }

  // cerr << builtBlocks << " blocks actually built" << endl;
  m_buildTime += benchmark.elapsedSeconds();
}

inline FastPath Graph::fastWalk(const string& previous,
                                const Location& location) {
  m_walkTime = 0.0;
  OVBenchmark benchmark;
  benchmark.start();

  // past the last reading nothing follows, so the path is only its end
  if (location.first > m_source.size() ||
      location.second > m_source.size() - location.first) {
    m_correctedStarts.clear();
    for (NodeSet::const_iterator niter = m_nodes.begin();
         niter != m_nodes.end(); ++niter)
      if ((*niter).carriesCorrection())
        m_correctedStarts.insert((*niter).location().first);
    FastPath ended(1, PathNode("", 0.0, m_nodes.end()));
    m_walkTime += benchmark.elapsedSeconds();
    return ended;
  }
  const size_t start = location.first + location.second;
  const size_t positions = m_source.size() + 1;

  // One pass over the nodes for what decides whether old columns still hold.
  m_correctedStarts.clear();
  vector<uint8_t> flags(positions, 0);
  vector<uint32_t> ending(positions, 0);
  size_t longest = 1;
  for (NodeSet::const_iterator niter = m_nodes.begin(); niter != m_nodes.end();
       ++niter) {
    const Location& nodeLocation = (*niter).location();
    const size_t end = nodeLocation.first + nodeLocation.second;
    if (end >= positions) continue;
    if ((*niter).carriesCorrection()) {
      m_correctedStarts.insert(nodeLocation.first);
      flags[nodeLocation.first] |= c_walkCorrected;
    }
    if ((*niter).isOverridden()) flags[nodeLocation.first] |= c_walkOverridden;
    flags[nodeLocation.first] |= c_walkStarts;
    ++ending[end];
    longest = max(longest, (size_t)nodeLocation.second);
  }

  m_scoring = m_LM ? m_LM->contextScoring() : ContextScoring();

  WalkCache& cache = m_walkCache;
  const bool sameScoring =
      cache.model == m_LM && cache.scoring.chars == m_scoring.chars &&
      cache.scoring.charWeight == m_scoring.charWeight &&
      cache.scoring.charUnseen == m_scoring.charUnseen &&
      cache.scoring.trigrams == m_scoring.trigrams &&
      cache.scoring.trigramWeight == m_scoring.trigramWeight &&
      cache.nodeScoring == Node::ScoringGeneration();
  if (!sameScoring) cache.clearAll();

  // keep: the last position whose column is reused; none when keep < start
  bool reuse = sameScoring && cache.reusable && cache.previous == previous &&
               cache.start == start && cache.steps.size() < 65536;
  size_t keep = reuse ? cache.reusableThrough : 0;
  if (reuse && keep < start) reuse = false;
  if (reuse) {
    keep = min(keep, min(cache.flags.size(), positions) - 1);
    for (size_t q = start; q <= keep; ++q) {
      // what scores the steps into q, then what limits the steps out of it
      if (((cache.flags[q] ^ flags[q]) & c_walkCorrected) ||
          cache.ending[q] != ending[q]) {
        if (q == start) reuse = false;
        keep = q - 1;
        break;
      }
      if ((cache.flags[q] ^ flags[q]) & c_walkOverridden) {
        keep = q;
        break;
      }
    }
  }

  if (reuse) {
    for (size_t q = keep + 1; q < cache.columns.size(); ++q) {
      for (size_t i = 0; i < cache.columns[q].size(); ++i)
        cache.index.erase(cache.steps[(size_t)cache.columns[q][i]].key);
      cache.columns[q].clear();
    }
    cache.columns.resize(positions);
  } else {
    if (cache.ids.size() > 65536) cache.clearAll();
    cache.clearSteps();
    cache.columns.resize(positions);
    WalkStep first;
    first.key.position = start;
    first.key.beforePrevious = 0;
    first.key.previous = cache.intern(previous);
    first.score = 0.0;
    first.weight = 0.0;
    first.back = -1;
    first.rank = 0;
    first.nodeLocation = Location(0, 0);
    first.nodeQuery = 0;
    cache.steps.push_back(first);
    cache.index[first.key] = 0;
    cache.columns[start].push_back(0);
  }

  // Columns up to keep are final; those within one node of keep still have
  // steps past it to score again.
  size_t from = start;
  if (reuse && keep + 1 > longest) from = max(start, keep + 1 - longest);

  for (size_t p = from; p < positions; ++p) {
    if (!cache.columns[p].size() || !(flags[p] & c_walkStarts)) continue;
    vector<NodeSet::const_iterator> currentNodes =
        FindNodesFollowing(m_nodes, Location(p, 0));

    // scan if any path has user override
    for (vector<NodeSet::const_iterator>::const_iterator cniter =
             currentNodes.begin();
         cniter != currentNodes.end(); ++cniter) {
      if ((**cniter).isOverridden()) {
        const NodeSet::const_iterator override = *cniter;
        currentNodes.clear();
        currentNodes.push_back(override);
        break;
      }
    }

    // the column does not grow while it is expanded: steps go to later ones
    const vector<int32_t> column = cache.columns[p];
    for (size_t si = 0; si < column.size(); ++si) {
      const int32_t stepIndex = column[si];
      const FastWalkKey stepKey = cache.steps[(size_t)stepIndex].key;
      const string& previousText = cache.texts[stepKey.previous];
      const TrigramContext trigrams =
          m_scoring.trigramsOn()
              ? trigramContextByID(walkTrigramID(stepKey.previous),
                                   walkTrigramID(stepKey.beforePrevious))
              : trigramContextByID(TrigramStore::c_none, TrigramStore::c_none);

      for (size_t ni = 0; ni < currentNodes.size(); ++ni) {
        const Node& node = *currentNodes[ni];
        const size_t end = node.location().first + node.location().second;
        if (!node.location().second || end >= positions) continue;
        if (reuse && end <= keep) continue;

        // more than one text so a later bigram can revise this node's text
        // a correction next door still scores with its rejected text's bigram
        const StringScorePairVector texts = node.scoredCandidates(
            previousText,
            (flags[end] & c_walkCorrected) ? 0 : c_walkCandidateLimit,
            &m_scoring);

        for (size_t ti = 0; ti < texts.size(); ++ti) {
          const StringScorePair& ssp = texts[ti];
          const uint32_t text = cache.intern(ssp.first);

          bool keepPrevious = false;
          const double bonus =
              trigrams.previousID == TrigramStore::c_none
                  ? 0
                  : trigramBonusByID(trigrams, walkTrigramID(text),
                                     keepPrevious);
          const double weight = ssp.second + node.lengthPrior() + bonus;
          walkRelax(stepIndex, (uint32_t)(ni << 16 | ti), end, text,
                    keepPrevious ? stepKey.previous : 0, weight,
                    currentNodes[ni]);
        }
      }
    }
  }

  cache.reusable = true;
  cache.reusableThrough = positions - 1;
  cache.previous = previous;
  cache.start = start;
  cache.model = m_LM;
  cache.scoring = m_scoring;
  cache.nodeScoring = Node::ScoringGeneration();
  cache.flags.swap(flags);
  cache.ending.swap(ending);

  // the best step where no node starts, i.e. where a path ends
  int32_t best = -1;
  for (size_t p = start; p < positions; ++p) {
    if (cache.flags[p] & c_walkStarts) continue;
    for (size_t i = 0; i < cache.columns[p].size(); ++i) {
      const int32_t candidate = cache.columns[p][i];
      if (best < 0 ||
          cache.steps[(size_t)candidate].score >
              cache.steps[(size_t)best].score ||
          (cache.steps[(size_t)candidate].score ==
               cache.steps[(size_t)best].score &&
           walkPrecedes(cache.steps[(size_t)candidate].back,
                        cache.steps[(size_t)candidate].rank,
                        cache.steps[(size_t)best].back,
                        cache.steps[(size_t)best].rank)))
        best = candidate;
    }
  }

  FastPath result;
  if (best >= 0) {
    vector<int32_t> chain;
    for (int32_t at = best; cache.steps[(size_t)at].back >= 0;
         at = cache.steps[(size_t)at].back)
      chain.push_back(at);
    // a node's score is its own plus all that follows, summed from the end
    // as the backward walk summed it
    result.resize(chain.size(), PathNode("", 0.0, m_nodes.end()));
    double suffix = 0.0;
    for (size_t i = 0; i < chain.size(); ++i) {
      const WalkStep& step = cache.steps[(size_t)chain[i]];
      suffix = step.weight + suffix;
      PathNode& pathNode = result[chain.size() - 1 - i];
      pathNode.text = cache.texts[step.key.previous];
      pathNode.score = suffix;
      pathNode.nodePointer = m_nodes.find(
          Node(step.nodeLocation, cache.texts[step.nodeQuery]));
    }
    result.push_back(PathNode("", 0.0, m_nodes.end()));
  }

  m_walkTime += benchmark.elapsedSeconds();
  return result;
}

inline uint32_t Graph::WalkCache::intern(const string& text) {
  pair<unordered_map<string, uint32_t>::iterator, bool> inserted =
      ids.insert(pair<const string, uint32_t>(text, (uint32_t)texts.size()));
  if (inserted.second) {
    texts.push_back(text);
    trigramIDs.push_back(TrigramStore::c_none - 1);
  }
  return inserted.first->second;
}

inline void Graph::WalkCache::clearSteps() {
  steps.clear();
  index.clear();
  columns.clear();
  reusable = false;
}

inline void Graph::WalkCache::clearAll() {
  clearSteps();
  ids.clear();
  texts.clear();
  trigramIDs.clear();
  intern(string());
}

inline void Graph::limitWalkReuse(size_t position, bool keepsNone) {
  if (keepsNone) {
    invalidateWalk();
    return;
  }
  if (m_walkCache.reusableThrough > position)
    m_walkCache.reusableThrough = position;
}

inline uint32_t Graph::walkTrigramID(uint32_t text) {
  uint32_t& id = m_walkCache.trigramIDs[text];
  // c_none - 1 marks "not looked up yet"; no store has that many words
  if (id == TrigramStore::c_none - 1)
    id = m_scoring.trigramsOn()
             ? m_scoring.trigrams->wordID(m_walkCache.texts[text])
             : TrigramStore::c_none;
  return id;
}

inline bool Graph::walkPrecedes(int32_t a, uint32_t rankA, int32_t b,
                                uint32_t rankB) const {
  vector<uint32_t> pathA(1, rankA), pathB(1, rankB);
  for (; a >= 0 && m_walkCache.steps[(size_t)a].back >= 0;
       a = m_walkCache.steps[(size_t)a].back)
    pathA.push_back(m_walkCache.steps[(size_t)a].rank);
  for (; b >= 0 && m_walkCache.steps[(size_t)b].back >= 0;
       b = m_walkCache.steps[(size_t)b].back)
    pathB.push_back(m_walkCache.steps[(size_t)b].rank);
  // both start at the same step, so the first differing rank decides
  for (size_t i = 0; i < pathA.size() && i < pathB.size(); ++i) {
    const uint32_t x = pathA[pathA.size() - 1 - i];
    const uint32_t y = pathB[pathB.size() - 1 - i];
    if (x != y) return x < y;
  }
  return false;
}

inline void Graph::walkRelax(int32_t from, uint32_t rank, size_t end,
                             uint32_t text, uint32_t beforePrevious,
                             double weight, NodeSet::const_iterator node) {
  WalkCache& cache = m_walkCache;
  const double score = cache.steps[(size_t)from].score + weight;
  FastWalkKey key = {end, beforePrevious, text};
  unordered_map<FastWalkKey, int32_t, FastWalkKeyHash>::iterator found =
      cache.index.find(key);
  int32_t target;
  if (found == cache.index.end()) {
    target = (int32_t)cache.steps.size();
    WalkStep step = WalkStep();
    step.key = key;
    cache.steps.push_back(step);
    cache.index[key] = target;
    cache.columns[end].push_back(target);
  } else {
    target = found->second;
    const WalkStep& old = cache.steps[(size_t)target];
    if (!(score > old.score ||
          (score == old.score && walkPrecedes(from, rank, old.back, old.rank))))
      return;
  }
  WalkStep& step = cache.steps[(size_t)target];
  step.score = score;
  step.weight = weight;
  step.back = from;
  step.rank = rank;
  step.nodeLocation = (*node).location();
  step.nodeQuery = cache.intern((*node).queryString());
}

inline Graph::TrigramContext Graph::trigramContext(
    const string& previous, const string& beforePrevious) const {
  if (!m_scoring.trigramsOn())
    return trigramContextByID(TrigramStore::c_none, TrigramStore::c_none);
  const TrigramStore& store = *m_scoring.trigrams;
  return trigramContextByID(store.wordID(previous),
                            store.wordID(beforePrevious));
}

inline Graph::TrigramContext Graph::trigramContextByID(
    uint32_t previousID, uint32_t beforePreviousID) const {
  TrigramContext context = {TrigramStore::c_none, TrigramStore::c_none};
  if (!m_scoring.trigramsOn()) return context;
  context.previousID = previousID;
  if (beforePreviousID != TrigramStore::c_none &&
      previousID != TrigramStore::c_none)
    context.prefix = m_scoring.trigrams->prefix(beforePreviousID, previousID);
  return context;
}

inline double Graph::trigramBonus(const TrigramContext& context,
                                  const string& text, bool& keepPrevious) const {
  keepPrevious = false;
  if (context.previousID == TrigramStore::c_none) return 0;
  return trigramBonusByID(context, m_scoring.trigrams->wordID(text),
                          keepPrevious);
}

inline double Graph::trigramBonusByID(const TrigramContext& context,
                                      uint32_t textID,
                                      bool& keepPrevious) const {
  keepPrevious = false;
  if (context.previousID == TrigramStore::c_none) return 0;
  const TrigramStore& store = *m_scoring.trigrams;
  keepPrevious = store.prefix(context.previousID, textID) != TrigramStore::c_none;
  double bonus;
  if (context.prefix == TrigramStore::c_none ||
      !store.lookup(context.prefix, textID, bonus))
    return 0;
  return m_scoring.trigramWeight * bonus;
}

inline vector<Path> Graph::walk(const string& previous,
                                const Location& location, bool aggressive) {
  m_walkTime = 0.0;
  OVBenchmark benchmark;
  benchmark.start();

  // Same memoization as fastWalk: the recursion is a pure function of
  // (start position, previous text) for a fixed aggressive flag, so caching it
  // collapses the exponential re-expansion of shared suffixes.
  WalkMemo memo;
  vector<Path> results = walkMemoized(previous, location, aggressive, memo);

  m_walkTime += benchmark.elapsedSeconds();
  return results;
}

inline vector<Path> Graph::walkMemoized(const string& previous,
                                        const Location& location,
                                        bool aggressive, WalkMemo& memo) {
  pair<size_t, string> key(location.first + location.second, previous);
  WalkMemo::const_iterator cached = memo.find(key);
  if (cached != memo.end()) return cached->second;

  vector<Path> results;
  vector<NodeSet::const_iterator> currentNodes =
      FindNodesFollowing(m_nodes, location);

  // end of a path
  if (!currentNodes.size()) {
    Path end;
    end.push_back(StringScoreNodeSetIteratorPair(StringScorePair("", 0.0),
                                                 m_nodes.end()));
    results.push_back(end);

    memo[key] = results;
    return results;
  }

  // scan if any path has user override
  bool hasOverride = false;
  NodeSet::const_iterator override = m_nodes.end();

  for (vector<NodeSet::const_iterator>::const_iterator cniter =
           currentNodes.begin();
       cniter != currentNodes.end(); ++cniter) {
    const Node& node = **cniter;
    if (node.isOverridden()) {
      hasOverride = true;
      override = *cniter;
      break;
    }
  }

  if (hasOverride) {
    currentNodes.clear();

    currentNodes.push_back(override);
  }

  for (vector<NodeSet::const_iterator>::const_iterator cniter =
           currentNodes.begin();
       cniter != currentNodes.end(); ++cniter) {
    const Node& node = **cniter;

    StringScorePair ssp = node.findHighestScorePair(previous);
    vector<Path> nextPaths;

    if (node.location().second)
      nextPaths = walkMemoized(
          ssp.first,
          Location(node.location().first + node.location().second, 0),
          aggressive, memo);

    for (vector<Path>::iterator npiter = nextPaths.begin();
         npiter != nextPaths.end(); ++npiter) {
      Path& path = *npiter;

      // path[0].first.second = the first node's score (StringScorePair::second)
      // of the path
      path.insert(
          path.begin(),
          StringScoreNodeSetIteratorPair(
              StringScorePair(ssp.first, ssp.second + node.lengthPrior() +
                                             path[0].first.second),
              *cniter));

      // if aggressive, we assume the fist path has the highest score, so we
      // don't care the rest
      if (aggressive) break;
    }

    if (aggressive && (nextPaths.begin() != nextPaths.end()))
      results.insert(results.end(), nextPaths.begin(), nextPaths.begin() + 1);
    else
      results.insert(results.end(), nextPaths.begin(), nextPaths.end());
  }

  if (aggressive && results.size() > 1)
    sort(results.begin(), results.end(), PathCompare());

  memo[key] = results;
  return results;
}

inline StringVector Graph::queryBlocks() const { return m_source; }

inline vector<NodeSet::const_iterator> Graph::nodesAtIndex(
    size_t atIndex, bool cursorAtEndOfBlock) const {
  vector<NodeSet::const_iterator> nodes;

  if (!cursorAtEndOfBlock)
    nodes = FindNodesOverlapping(m_nodes, Location(atIndex, 0));
  else
    nodes = FindNodesPreceding(m_nodes, Location(atIndex, 0));

  sort(nodes.begin(), nodes.end(), NodeSetIteratorCompareByLength());
  return nodes;
}

inline CandidateVector Graph::candidatesAtIndex(size_t atIndex,
                                                bool cursorAtEndOfBlock) const {
  CandidateVector results;
  vector<NodeSet::const_iterator> nodes =
      nodesAtIndex(atIndex, cursorAtEndOfBlock);

  set<string> strset;
  for (vector<NodeSet::const_iterator>::iterator iter = nodes.begin();
       iter != nodes.end(); ++iter) {
    vector<string> candidates = (**iter).candidates();
    for (vector<string>::iterator citer = candidates.begin();
         citer != candidates.end(); ++citer) {
      if (strset.find(*citer) == strset.end()) {
        strset.insert(*citer);
        results.push_back(Candidate(
            pair<string, size_t>(*citer, (size_t)(citer - candidates.begin())),
            *iter));
      }
    }
  }
  return results;
}

inline void Graph::annotateNode(NodeSet::const_iterator node,
                                const string& previous, set<string>& seen,
                                AnnotatedCandidateVector& results) const {
  // candidatesForContext keeps candidates() order, so the position doubles as
  // the node-relative index candidatesAtIndex reports
  const vector<pair<string, bool> > ordered =
      (*node).candidatesForContext(previous);
  for (vector<pair<string, bool> >::const_iterator citer = ordered.begin();
       citer != ordered.end(); ++citer) {
    if (seen.insert((*citer).first).second)
      results.push_back(AnnotatedCandidate(
          (*citer).first, (size_t)(citer - ordered.begin()), node,
          (*citer).second ? kCandidateOriginBigram : kCandidateOriginUnigram));
  }
}

inline AnnotatedCandidateVector Graph::annotatedCandidatesAtIndex(
    size_t atIndex, const string& previous, bool cursorAtEndOfBlock) const {
  AnnotatedCandidateVector results;
  vector<NodeSet::const_iterator> nodes =
      nodesAtIndex(atIndex, cursorAtEndOfBlock);

  set<string> seen;
  for (vector<NodeSet::const_iterator>::iterator iter = nodes.begin();
       iter != nodes.end(); ++iter)
    annotateNode(*iter, previous, seen, results);
  return results;
}

inline AnnotatedCandidateVector Graph::annotatedCandidatesAtIndex(
    size_t atIndex, const FastPath& path, bool cursorAtEndOfBlock) const {
  AnnotatedCandidateVector results;
  vector<NodeSet::const_iterator> nodes =
      nodesAtIndex(atIndex, cursorAtEndOfBlock);

  set<string> seen;
  for (vector<NodeSet::const_iterator>::iterator iter = nodes.begin();
       iter != nodes.end(); ++iter)
    annotateNode(*iter,
                 PreviousTextOnPath(path, (**iter).location().first), seen,
                 results);
  return results;
}

inline bool Graph::pinNodeText(const Node& queryNode, const string& text) {
  NodeSet::iterator niter = FindNodeWithNode(m_nodes, queryNode);
  if (niter == m_nodes.end()) return false;
  invalidateWalk();
  const_cast<Node&>(*niter).pinWithText(text);
  return true;
}

inline bool Graph::keepWord(const Node& word, size_t at, const string& text) {
  Node kept(word);
  kept.relocate(Location(at, word.location().second));
  if (!word.isOverridden()) return pinNodeText(kept, text);
  NodeSet::iterator niter = FindNodeWithNode(m_nodes, kept);
  if (niter == m_nodes.end()) return false;
  invalidateWalk();
  m_nodes.erase(niter);
  m_nodes.insert(kept);
  return true;
}

inline bool Graph::ensureCandidate(const Node& queryNode, const string& text) {
  NodeSet::iterator niter = FindNodeWithNode(m_nodes, queryNode);
  if (niter == m_nodes.end()) return false;
  invalidateWalk();
  const_cast<Node&>(*niter).addUnlistedCandidate(text);
  return true;
}

inline bool Graph::overrideNodeCandidate(const Node& queryNode,
                                         const string& currentText,
                                         bool cacheSelection) {
  NodeSet::iterator niter = FindNodeWithNode(m_nodes, queryNode);
  if (niter == m_nodes.end())
    return false;
  else {
    invalidateWalk();
    // cancel override of the overlapping nodes
    vector<NodeSet::const_iterator> nodes =
        FindNodesOverlapping(m_nodes, Location(queryNode.location().first, 0));
    for (vector<NodeSet::const_iterator>::iterator iter = nodes.begin();
         iter != nodes.end(); ++iter) {
      Node& existing = const_cast<Node&>(**iter);
      existing.cancelOverride();
    }

    // rebuilding keeps unlisted text, so one hidden under this pick would return
    const size_t from = queryNode.location().first;
    const size_t to = from + queryNode.location().second;
    for (NodeSet::iterator iter = m_nodes.begin(); iter != m_nodes.end(); ++iter)
      if ((*iter).holdsUnlistedText() && (*iter).location().first >= from &&
          (*iter).location().first < to)
        const_cast<Node&>(*iter).cancelOverride();

    Node& node = const_cast<Node&>(*niter);
    // if (!node.isTextLexiconFirstCandidate(currentText))
    node.overrideWithText(currentText);

    // put the stuff in cache
    // cerr << "caching qstring: " << node.queryString() << ", with candidate
    // text: " << currentText << endl;
    if (!OVWildcard::Match(node.queryString(), "_punctuation_*") &&
        !OVWildcard::Match(node.queryString(), "_passthru_*") &&
        !OVWildcard::Match(node.queryString(), "_ctrl_*") && cacheSelection) {
      // cerr << "can be cached" << endl;

      // Reverting to the lexicon's own answer retracts the override -- and
      // with it the breadth that would let a future correction generalise.
      // Anything else, including re-picking a text already learned here, is a
      // correction worth recording.
      if (!node.isTextLexiconFirstCandidate(currentText))
        m_LM->cacheOverrideSelection(node.queryString(), currentText);
      else
        m_LM->removeCachedSelection(node.queryString());
    }
  }
  return true;
}

inline bool Graph::insertQueryBlockAndBuild(const string& newBlock,
                                            size_t atIndex,
                                            StringFilter* filter) {
  // cerr << "insertQueryBlockAndBuild " << (filter ? "has filter" : "has no
  // filter") << endl;

  if (atIndex > m_source.size()) return false;

  if (!m_LM->isInDictionary(newBlock, true, filter)) return false;

  OVBenchmark benchmark;
  benchmark.start();

  // when we insert a new query block, we clear all longer-than-one nodes within
  // the range of (atIndex - 3, atIndex + 3), then we relocate every node whose
  // location.first >= atIndex by +1

  // size_t removeLength = m_queryGenerationSpan <= 1 ? 1 :
  // m_queryGenerationSpan - 1;
  size_t removeLength = 0;
  size_t from = atIndex < removeLength ? 0 : atIndex - removeLength;

  removeLength++;
  size_t to = atIndex + removeLength >= m_source.size()
                  ? m_source.size()
                  : atIndex + removeLength;

  // cerr << "Removed nodes within the range (" << from << ", " << (to - from)
  // << ")" << endl;

  // Edited in place rather than copied: shifting every node from atIndex on
  // by one keeps the set's order.
  for (NodeSet::iterator iter = m_nodes.begin(); iter != m_nodes.end();) {
    Location location = (*iter).location();
    size_t x1 = location.first;
    size_t x2 = location.first + location.second;

    // cerr << "examing (" << location.first << ", " << location.second << ")"
    // << endl;
    // a word the new reading splits no longer exists, override or not
    const bool split = x1 < atIndex && atIndex < x2;
    if (((x1 >= from && x1 <= to) || (x2 >= from && x2 <= to) ||
         (from >= x1 && to <= x2)) &&
        (!(*iter).isOverridden() || split)) {
      // cerr << "removed node at (" << location.first << ", " <<
      // location.second << ")" << endl;
      iter = m_nodes.erase(iter);
      continue;
    }

    if (location.first >= atIndex) {
      // cerr << "relocating old node at (" << location.first << ", " <<
      // location.second << ")";
      ++location.first;
      // cerr << " to (" << location.first << ", " << location.second << ")" <<
      // endl;
      const_cast<Node&>(*iter).relocate(location);
    }
    ++iter;
  }

  m_source.insert(m_source.begin() + atIndex, newBlock);
  set<size_t> relocatedBreaks;
  for (set<size_t>::const_iterator iter = m_forcedBreaks.begin();
       iter != m_forcedBreaks.end(); ++iter) {
    relocatedBreaks.insert(*iter >= atIndex ? *iter + 1 : *iter);
  }
  m_forcedBreaks = relocatedBreaks;
  const bool walkReusable = m_walkCache.reusable;
  build(filter);
  // nodes ending before atIndex were kept as they were
  m_walkCache.reusable = walkReusable;
  limitWalkReuse(atIndex - 1, atIndex == 0);
  m_buildTime = benchmark.elapsedSeconds();
  return true;
}

inline pair<bool, string> Graph::shiftNodeAndMaintainPathWalk(
    const Node& targetNode, const Node& refNextNode, const string& shownText,
    const string& refNextText) {
  invalidateWalk();
  Location location = targetNode.location();
  NodeSet::iterator ni = FindNodeWithNode(m_nodes, targetNode);
  if (ni == m_nodes.end()) return pair<bool, string>(false, "");

  // commit what the walk displayed; a later bigram may have revised it
  string otext =
      shownText.size() ? shownText : (*ni).findHighestScorePair("").first;

  vector<NodeSet::const_iterator> pnodes =
      FindNodesFollowing(m_nodes, location);

  //		cerr << "ref node: " << refNextNode << endl;

  for (vector<NodeSet::const_iterator>::const_iterator pni = pnodes.begin();
       pni != pnodes.end(); ++pni) {
    Node& node = const_cast<Node&>(**pni);

    //			cerr << "current node: " << node << endl;

    if (node == refNextNode) {
      // overriding using the next node information

      //				cerr << "filling following node at (" <<
      // node.location().first << ", " << node.location().second<< ") with
      // override text" << endl; 				cerr << "overriding
      // the following node with previous text: " << otext << ", so current is
      // now: " << node.findHighestScorePair(otext).first << endl;

      // node.adjustScoreWithSelection(node.findHighestScorePair(otext).first);

      // determine if the node has a bigram result
      StringScorePair ssp = node.findHighestScorePair(otext);
      if (refNextText.size()) ssp.first = refNextText;

      // the user's own override stays one; anything else is only held
      if (!node.isOverridden()) node.pinWithText(ssp.first);

      break;
    }
  }

  // remove all overlapping nodes at location
  NodeSet newNodes;
  for (NodeSet::iterator iter = m_nodes.begin(); iter != m_nodes.end();
       ++iter) {
    Location iloc = (*iter).location();

    if (iloc.first >= location.first &&
        iloc.first < (location.first + location.second)) {
      // cerr << "removed node (" << iloc.first << ", " << iloc.second << ")" <<
      // endl;
      continue;
    }

    Node newNode(*iter);

    if (iloc.first >= location.first + location.second) {
      // cerr << "relocating old node at (" << iloc.first << ", " << iloc.second
      // << ")";
      iloc.first -= location.second;
      newNode.relocate(iloc);
      // cerr << " to (" << iloc.first << ", " << iloc.second << ")" << endl;
    }

    newNodes.insert(newNode);
  }

  m_nodes = newNodes;
  eraseBlocks(location);
  return pair<bool, string>(true, otext);
}

// this is used to "pop" the head node, be sure you pop the one in the path with
// highest score
inline pair<bool, string> Graph::shiftNodeAndMaintainPathWalk(
    const Node& targetNode) {
  invalidateWalk();
  Location location = targetNode.location();
  NodeSet::iterator ni = FindNodeWithNode(m_nodes, targetNode);
  if (ni == m_nodes.end()) return pair<bool, string>(false, "");

  // override text: we assume the preceding text is always ""
  string otext = (*ni).findHighestScorePair("").first;

  // cerr << "poping up node at (" << location.first << ", " << location.second
  // << "), override text: " << otext << endl;

  // set the override text -- this is all wrong
  // vector<NodeSet::const_iterator> pnodes = FindNodesPreceding(m_nodes,
  // location); for (vector<NodeSet::const_iterator>::const_iterator pni =
  // pnodes.begin() ; pni != pnodes.end() ; ++pni) {
  //     Node& node = const_cast<Node&>(**pni);
  //     node.overrideWithText(otext);
  //
  //     cerr << "filling preceding node at (" << node.location().first << ", "
  //     << node.location().second<< ") with override text" << endl;
  // }

  vector<NodeSet::const_iterator> pnodes =
      FindNodesFollowing(m_nodes, location);

  // vector<NodeSet::const_iterator>::const_iterator highestScoreNode =
  // pnodes.end();

  for (vector<NodeSet::const_iterator>::const_iterator pni = pnodes.begin();
       pni != pnodes.end(); ++pni) {
    Node& node = const_cast<Node&>(**pni);

    // cerr << "filling following node at (" << node.location().first << ", " <<
    // node.location().second<< ") with override text" << endl; cerr <<
    // "overriding the following node with previous text: " << otext << ", so
    // current is now: " << node.findHighestScorePair(otext).first << endl;
    // node.overrideWithText(node.findHighestScorePair(otext).first);
    node.adjustScoreWithSelection(node.findHighestScorePair(otext).first);

    // StringScorePair sspsc = node.findHighestScorePair(otext);
    //             cerr << "score: " << sspsc.second << endl;

    // if (highestScoreNode == pnodes.end())
    //  highestScoreNode = pni;
    // else {
    //  StringScorePair ssp1 = node.findHighestScorePair(otext);
    //  StringScorePair ssp2 = (**highestScoreNode).findHighestScorePair(otext);
    //
    //  if (ssp1.second > ssp2.second)
    //      highestScoreNode = pni;
    // }
  }

  // if (highestScoreNode != pnodes.end()) {
  //             cerr << "override result:" << endl;
  //  Node& node = const_cast<Node&>(**highestScoreNode);
  //  node.overrideWithText(node.findHighestScorePair(otext).first);
  //
  //             cerr << "filling following node at (" << node.location().first
  //             << ", " << node.location().second<< ") with override text" <<
  //             endl; cerr << "overriding the following node with previous
  //             text: " << otext << ", so current is now: " <<
  //             node.findHighestScorePair(otext).first << endl;
  // }

  // remove all overlapping nodes at location
  NodeSet newNodes;
  for (NodeSet::iterator iter = m_nodes.begin(); iter != m_nodes.end();
       ++iter) {
    Location iloc = (*iter).location();

    if (iloc.first >= location.first &&
        iloc.first < (location.first + location.second)) {
      // cerr << "removed node (" << iloc.first << ", " << iloc.second << ")" <<
      // endl;
      continue;
    }

    Node newNode(*iter);

    if (iloc.first >= location.first + location.second) {
      // cerr << "relocating old node at (" << iloc.first << ", " << iloc.second
      // << ")";
      iloc.first -= location.second;
      newNode.relocate(iloc);
      // cerr << " to (" << iloc.first << ", " << iloc.second << ")" << endl;
    }

    newNodes.insert(newNode);
  }

  m_nodes = newNodes;
  eraseBlocks(location);
  return pair<bool, string>(true, otext);
}

inline bool Graph::removeQueryBlockAndBuild(size_t atIndex,
                                            StringFilter* filter) {
  if (atIndex >= m_source.size()) return false;

  OVBenchmark benchmark;
  benchmark.start();

  // when we delete new query block, we clear all longer-than-one nodes within
  // the range of (atIndex - 3, atIndex + 3), then we relocate every node whose
  // location.first >= atIndex by -1

  // size_t removeLength = m_queryGenerationSpan <= 1 ? 1 :
  // m_queryGenerationSpan - 1;
  size_t removeLength = 1;
  size_t from = atIndex < removeLength ? 0 : atIndex - removeLength;
  size_t to = atIndex + removeLength >= m_source.size()
                  ? m_source.size()
                  : atIndex + removeLength;

  // cerr << "Removed nodes within the range (" << from << ", " << to << ")" <<
  // endl;

  // edited in place, as in insertQueryBlockAndBuild()
  for (NodeSet::iterator iter = m_nodes.begin(); iter != m_nodes.end();) {
    Location location = (*iter).location();
    size_t x1 = location.first;
    size_t x2 = location.first + location.second;

    // cerr << "examing (" << location.first << ", " << location.second << ")"
    // << endl;
    if (((x1 >= from && x1 <= to) || (x2 >= from && x2 <= to) ||
         (x1 < from && to < x2)) &&
        !(*iter).isBypassableOverridden() && !(*iter).holdsUnlistedText()) {
      // cerr << "removed node at (" << location.first << ", " <<
      // location.second << ")" << endl;
      iter = m_nodes.erase(iter);
      continue;
    }

    if (location.first == atIndex) {
      iter = m_nodes.erase(iter);
      continue;
    }

    if (location.first > atIndex) {
      // cerr << "relocating old node at (" << location.first << ", " <<
      // location.second << ")";

      if (location.first) --location.first;
      // cerr << " to (" << location.first << ", " << location.second << ")" <<
      // endl;
      const_cast<Node&>(*iter).relocate(location);
    }
    ++iter;
  }

  m_source.erase(m_source.begin() + atIndex);
  set<size_t> relocatedBreaks;
  for (set<size_t>::const_iterator iter = m_forcedBreaks.begin();
       iter != m_forcedBreaks.end(); ++iter) {
    if (*iter == atIndex) continue;
    relocatedBreaks.insert(*iter > atIndex ? *iter - 1 : *iter);
  }
  m_forcedBreaks = relocatedBreaks;
  const bool walkReusable = m_walkCache.reusable;
  build(filter);
  // nodes ending before atIndex - 1 were kept as they were
  m_walkCache.reusable = walkReusable;
  limitWalkReuse(atIndex - 2, atIndex < 2);
  m_buildTime = benchmark.elapsedSeconds();
  return true;
}

inline bool Graph::toggleForcedBreakAt(size_t atIndex, StringFilter* filter) {
  if (!atIndex || atIndex >= m_source.size() - 1) return false;

  // Pressing again at the same boundary takes the break back. It used to be a
  // silent no-op, which left no way out of a mis-typed break short of clearing
  // the whole composing buffer -- the split node is a hard veto, so the phrase
  // it covers is not even offered as a candidate any more.
  set<size_t>::iterator existing = m_forcedBreaks.find(atIndex);
  if (existing != m_forcedBreaks.end())
    m_forcedBreaks.erase(existing);
  else
    m_forcedBreaks.insert(atIndex);

  rebuild(filter);
  return true;
}
};  // namespace Senshu

#endif
