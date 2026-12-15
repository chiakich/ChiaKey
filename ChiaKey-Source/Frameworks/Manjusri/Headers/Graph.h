/*
Copyright (c) 2012, Yahoo! Inc.  All rights reserved.
Copyrights licensed under the New BSD License. See the accompanying LICENSE
file for terms.
*/

#ifndef Graph_h
#define Graph_h

#include <stdint.h>

#include <tuple>
#include <unordered_map>

#include "Node.h"

namespace Manjusri {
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
  // The memoized core of fastWalk keeps one entry per (start position, text
  // before previous, previous text), the first text empty unless a trigram can
  // still use it. An entry holds only its best score and a back-pointer, and
  // texts are interned per walk, so the memo neither copies paths nor compares
  // strings; fastWalk rebuilds the one winning path at the end.
  struct FastWalkEntry {
    enum Kind { kStep, kEnd, kDeadEnd };
    double score;
    NodeSet::const_iterator node;
    uint32_t text;
    // entry index of the rest of the path, or -1 when there is none
    int32_t next;
    Kind kind;
  };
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
  struct FastWalkMemo {
    FastWalkMemo();
    // id 0 is the empty text
    uint32_t intern(const string& text);
    unordered_map<string, uint32_t> ids;
    // unordered_map nodes do not move, so these point into ids for good
    vector<const string*> texts;
    // each text's trigram store id, looked up on first use
    vector<uint32_t> trigramIDs;
    vector<FastWalkEntry> entries;
    unordered_map<FastWalkKey, int32_t, FastWalkKeyHash> states;
  };
  // top-64 measured the same as top-16 on the gold sets
  static const size_t c_walkCandidateLimit = 16;
  // where a node carrying a user correction starts; see fastWalkMemoized()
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
  uint32_t walkTrigramID(FastWalkMemo& memo, uint32_t text) const;
  // returns the entry index of the best path on from position
  int32_t fastWalkMemoized(uint32_t previous, size_t position,
                           FastWalkMemo& memo, uint32_t beforePrevious);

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

  // this is used to "pop" the head node, be sure you pop the one in the path
  // with highest score
  pair<bool, string> shiftNodeAndMaintainPathWalk(const Node& targetNode);
  // holds the text without recording a correction
  bool pinNodeText(const Node& queryNode, const string& text);

  // shownText/refNextText: what the walk displayed, when the caller has it
  pair<bool, string> shiftNodeAndMaintainPathWalk(
      const Node& targetNode, const Node& refNextNode,
      const string& shownText = string(),
      const string& refNextText = string());

  friend ostream& operator<<(ostream& stream, const Graph& graph);

 protected:
  void resetSource();
  bool crossesForcedBreak(const Location& location) const;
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

inline void Graph::rebuild(StringFilter* filter) {
  m_nodes.clear();
  build(filter);
}

inline void Graph::build(StringFilter* filter) {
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

  // The recursion is a pure function of (start position, previous text), so a
  // memo table collapses the otherwise exponential blow-up (each end position
  // was re-expanded once per path reaching it) down to one expansion per
  // distinct (position, previous) pair.
  m_correctedStarts.clear();
  for (NodeSet::const_iterator niter = m_nodes.begin(); niter != m_nodes.end();
       ++niter)
    if ((*niter).carriesCorrection())
      m_correctedStarts.insert((*niter).location().first);

  m_scoring = m_LM ? m_LM->contextScoring() : ContextScoring();

  FastWalkMemo memo;
  const int32_t first = fastWalkMemoized(
      memo.intern(previous), location.first + location.second, memo, 0);

  FastPath result;
  for (int32_t at = first; at >= 0;) {
    const FastWalkEntry& entry = memo.entries[(size_t)at];
    if (entry.kind == FastWalkEntry::kDeadEnd) break;
    if (entry.kind == FastWalkEntry::kEnd) {
      result.push_back(PathNode("", 0.0, m_nodes.end()));
      break;
    }
    result.push_back(PathNode(*memo.texts[entry.text], entry.score, entry.node));
    at = entry.next;
  }

  m_walkTime += benchmark.elapsedSeconds();
  return result;
}

inline Graph::FastWalkMemo::FastWalkMemo() { intern(string()); }

inline uint32_t Graph::FastWalkMemo::intern(const string& text) {
  pair<unordered_map<string, uint32_t>::iterator, bool> inserted =
      ids.insert(pair<const string, uint32_t>(text, (uint32_t)texts.size()));
  if (inserted.second) {
    texts.push_back(&inserted.first->first);
    trigramIDs.push_back(TrigramStore::c_none - 1);
  }
  return inserted.first->second;
}

inline uint32_t Graph::walkTrigramID(FastWalkMemo& memo, uint32_t text) const {
  uint32_t& id = memo.trigramIDs[text];
  // c_none - 1 marks "not looked up yet"; no store has that many words
  if (id == TrigramStore::c_none - 1)
    id = m_scoring.trigramsOn() ? m_scoring.trigrams->wordID(*memo.texts[text])
                                : TrigramStore::c_none;
  return id;
}

inline int32_t Graph::fastWalkMemoized(uint32_t previous, size_t position,
                                       FastWalkMemo& memo,
                                       uint32_t beforePrevious) {
  // beforePrevious is only passed down when some trigram starts with it and
  // previous, which keeps the memo close to its bigram size
  const FastWalkKey key = {position, beforePrevious, previous};
  unordered_map<FastWalkKey, int32_t, FastWalkKeyHash>::const_iterator cached =
      memo.states.find(key);
  if (cached != memo.states.end()) return cached->second;

  FastWalkEntry best;
  best.score = 0.0;
  best.node = m_nodes.end();
  best.text = 0;
  best.next = -1;
  best.kind = FastWalkEntry::kDeadEnd;

  vector<NodeSet::const_iterator> currentNodes =
      FindNodesFollowing(m_nodes, Location(position, 0));

  if (!currentNodes.size()) {
    // end of a path
    best.kind = FastWalkEntry::kEnd;
  } else {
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

    const string& previousText = *memo.texts[previous];
    const TrigramContext trigrams =
        m_scoring.trigramsOn()
            ? trigramContextByID(walkTrigramID(memo, previous),
                                 walkTrigramID(memo, beforePrevious))
            : trigramContextByID(TrigramStore::c_none, TrigramStore::c_none);

    // the first highest score wins, in node then candidate order
    bool found = false;
    for (vector<NodeSet::const_iterator>::const_iterator cniter =
             currentNodes.begin();
         cniter != currentNodes.end(); ++cniter) {
      const Node& node = **cniter;

      // more than one text so a later bigram can revise this node's text
      const size_t end = node.location().first + node.location().second;
      // a correction next door still scores with its rejected text's bigram
      const StringScorePairVector texts = node.scoredCandidates(
          previousText, m_correctedStarts.count(end) ? 0 : c_walkCandidateLimit,
          &m_scoring);

      for (StringScorePairVector::const_iterator titer = texts.begin();
           titer != texts.end(); ++titer) {
        const StringScorePair& ssp = *titer;
        const uint32_t text = memo.intern(ssp.first);

        bool keepPrevious = false;
        const double bonus =
            trigrams.previousID == TrigramStore::c_none
                ? 0
                : trigramBonusByID(trigrams, walkTrigramID(memo, text),
                                   keepPrevious);

        int32_t next = -1;
        double nextScore = 0.0;
        if (node.location().second) {
          next = fastWalkMemoized(text, end, memo,
                                  keepPrevious ? previous : 0);
          const FastWalkEntry& rest = memo.entries[(size_t)next];
          if (rest.kind == FastWalkEntry::kStep) nextScore = rest.score;
        }

        const double score =
            ssp.second + node.lengthPrior() + bonus + nextScore;
        if (!found || score > best.score) {
          found = true;
          best.score = score;
          best.node = *cniter;
          best.text = text;
          best.next = next;
          best.kind = FastWalkEntry::kStep;
        }
      }
    }
  }

  const int32_t index = (int32_t)memo.entries.size();
  memo.entries.push_back(best);
  memo.states[key] = index;
  return index;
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
  const_cast<Node&>(*niter).pinWithText(text);
  return true;
}

inline bool Graph::overrideNodeCandidate(const Node& queryNode,
                                         const string& currentText,
                                         bool cacheSelection) {
  NodeSet::iterator niter = FindNodeWithNode(m_nodes, queryNode);
  if (niter == m_nodes.end())
    return false;
  else {
    // cancel override of the overlapping nodes
    vector<NodeSet::const_iterator> nodes =
        FindNodesOverlapping(m_nodes, Location(queryNode.location().first, 0));
    for (vector<NodeSet::const_iterator>::iterator iter = nodes.begin();
         iter != nodes.end(); ++iter) {
      Node& existing = const_cast<Node&>(**iter);
      existing.cancelOverride();
    }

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

  NodeSet newNodes;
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

  for (NodeSet::iterator iter = m_nodes.begin(); iter != m_nodes.end();
       ++iter) {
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
      continue;
    }

    Node newNode(*iter);
    if (location.first >= atIndex) {
      // cerr << "relocating old node at (" << location.first << ", " <<
      // location.second << ")";
      ++location.first;
      // cerr << " to (" << location.first << ", " << location.second << ")" <<
      // endl;
      newNode.relocate(location);
    }
    newNodes.insert(newNode);
  }

  m_nodes = newNodes;
  m_source.insert(m_source.begin() + atIndex, newBlock);
  set<size_t> relocatedBreaks;
  for (set<size_t>::const_iterator iter = m_forcedBreaks.begin();
       iter != m_forcedBreaks.end(); ++iter) {
    relocatedBreaks.insert(*iter >= atIndex ? *iter + 1 : *iter);
  }
  m_forcedBreaks = relocatedBreaks;
  build(filter);
  m_buildTime = benchmark.elapsedSeconds();
  return true;
}

inline pair<bool, string> Graph::shiftNodeAndMaintainPathWalk(
    const Node& targetNode, const Node& refNextNode, const string& shownText,
    const string& refNextText) {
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
  m_source.erase(m_source.begin() + location.first,
                 m_source.begin() + location.first + location.second);
  return pair<bool, string>(true, otext);
}

// this is used to "pop" the head node, be sure you pop the one in the path with
// highest score
inline pair<bool, string> Graph::shiftNodeAndMaintainPathWalk(
    const Node& targetNode) {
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
  m_source.erase(m_source.begin() + location.first,
                 m_source.begin() + location.first + location.second);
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

  NodeSet newNodes;
  // size_t removeLength = m_queryGenerationSpan <= 1 ? 1 :
  // m_queryGenerationSpan - 1;
  size_t removeLength = 1;
  size_t from = atIndex < removeLength ? 0 : atIndex - removeLength;
  size_t to = atIndex + removeLength >= m_source.size()
                  ? m_source.size()
                  : atIndex + removeLength;

  // cerr << "Removed nodes within the range (" << from << ", " << to << ")" <<
  // endl;

  for (NodeSet::iterator iter = m_nodes.begin(); iter != m_nodes.end();
       ++iter) {
    Location location = (*iter).location();
    size_t x1 = location.first;
    size_t x2 = location.first + location.second;

    // cerr << "examing (" << location.first << ", " << location.second << ")"
    // << endl;
    if (((x1 >= from && x1 <= to) || (x2 >= from && x2 <= to)) &&
        !(*iter).isBypassableOverridden()) {
      // cerr << "removed node at (" << location.first << ", " <<
      // location.second << ")" << endl;
      continue;
    }

    if (location.first == atIndex) continue;

    Node newNode(*iter);
    if (location.first > atIndex) {
      // cerr << "relocating old node at (" << location.first << ", " <<
      // location.second << ")";

      if (location.first) --location.first;
      // cerr << " to (" << location.first << ", " << location.second << ")" <<
      // endl;
      newNode.relocate(location);
    }
    newNodes.insert(newNode);
  }

  m_nodes = newNodes;
  m_source.erase(m_source.begin() + atIndex);
  set<size_t> relocatedBreaks;
  for (set<size_t>::const_iterator iter = m_forcedBreaks.begin();
       iter != m_forcedBreaks.end(); ++iter) {
    if (*iter == atIndex) continue;
    relocatedBreaks.insert(*iter > atIndex ? *iter - 1 : *iter);
  }
  m_forcedBreaks = relocatedBreaks;
  build(filter);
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
};  // namespace Manjusri

#endif
