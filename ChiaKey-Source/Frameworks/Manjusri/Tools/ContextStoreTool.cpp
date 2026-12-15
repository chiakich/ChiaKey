// Writes chars.ckc and trigrams.ckt from the TSV files the lexicon builder
// makes, and checks a store. Release packages build their stores with it.
//
//   ContextStoreTool chars --in TSV --out CKC [--pairing-id HEX]
//       (TSV: first character, second character, score)
//   ContextStoreTool trigrams --in TSV --out CKT [--pairing-id HEX]
//       (TSV: word, word, word, score)
//   ContextStoreTool verify --store FILE [--in TSV] [--pairing-id HEX]
//       (--in also reads every row back; --pairing-id checks the pairing)

#include <stdio.h>

#include <cmath>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

#include "ContextStoreWriter.h"
#include "ContextStores.h"

using namespace std;
using namespace Manjusri;

namespace {

string ArgValue(const vector<string>& args, const string& name,
                const string& fallback = "") {
  for (size_t i = 0; i + 1 < args.size(); i++)
    if (args[i] == name) return args[i + 1];
  return fallback;
}

// Zeroed when hex is empty.
bool PairingID(const string& hex, string& out) {
  out.assign(ContextStoreBase::c_pairingIDSize, '\0');
  if (hex.empty()) return true;
  if (hex.size() != out.size() * 2 ||
      hex.find_first_not_of("0123456789abcdef") != string::npos) {
    cerr << "--pairing-id must be 32 lowercase hex digits" << endl;
    return false;
  }
  for (size_t i = 0; i < out.size(); ++i)
    out[i] = (char)strtol(hex.substr(i * 2, 2).c_str(), 0, 16);
  return true;
}

// Rows of exactly `columns` tab-separated fields, the last a plain number.
// Lines starting with '#' are comments.
// stdio rather than ifstream: libc++ ends a failed read with eofbit, the
// same as the end of the file, so a stream cannot report it.
bool ReadWhole(const string& path, string& out) {
  FILE* file = fopen(path.c_str(), "rb");
  if (!file) return false;
  char buffer[1 << 16];
  size_t got;
  while ((got = fread(buffer, 1, sizeof(buffer), file)) > 0)
    out.append(buffer, got);
  const bool failed = ferror(file) != 0;
  fclose(file);
  return !failed;
}

template <typename Handle>
bool ReadRows(const string& path, size_t columns, Handle handle) {
  string text;
  if (!ReadWhole(path, text)) {
    cerr << "cannot read " << path << endl;
    return false;
  }
  stringstream in(text);
  string line;
  size_t number = 0;
  vector<string> fields;
  while (getline(in, line)) {
    ++number;
    if (line.empty() || line[0] == '#') continue;
    fields.clear();
    stringstream stream(line);
    string field;
    while (getline(stream, field, '\t')) fields.push_back(field);
    char* end = 0;
    const double score =
        fields.size() == columns ? strtod(fields.back().c_str(), &end) : NAN;
    if (fields.size() != columns || !end || *end || !std::isfinite(score)) {
      cerr << path << ":" << number << ": malformed row" << endl;
      return false;
    }
    if (!handle(fields, score)) {
      cerr << path << ":" << number << ": unusable row" << endl;
      return false;
    }
  }
  return true;
}

int BuildChars(const vector<string>& args) {
  string pairingID;
  const string in = ArgValue(args, "--in"), out = ArgValue(args, "--out");
  if (in.empty() || out.empty() ||
      !PairingID(ArgValue(args, "--pairing-id"), pairingID))
    return 1;
  CharPairStoreWriter writer;
  if (!ReadRows(in, 3, [&](const vector<string>& f, double score) {
        return writer.add(f[0], f[1], score);
      }))
    return 1;
  string error;
  if (!writer.write(out, pairingID, &error)) {
    cerr << out << ": " << error << endl;
    return 1;
  }
  cout << "pairs " << writer.pairCount() << endl;
  return 0;
}

int BuildTrigrams(const vector<string>& args) {
  string pairingID;
  const string in = ArgValue(args, "--in"), out = ArgValue(args, "--out");
  if (in.empty() || out.empty() ||
      !PairingID(ArgValue(args, "--pairing-id"), pairingID))
    return 1;
  TrigramStoreWriter writer;
  if (!ReadRows(in, 4, [&](const vector<string>& f, double score) {
        return writer.add(f[0], f[1], f[2], score);
      }))
    return 1;
  string error;
  if (!writer.write(out, pairingID, &error)) {
    cerr << out << ": " << error << endl;
    return 1;
  }
  cout << "triples " << writer.rowCount() << endl;
  return 0;
}

// Half a quantization step of the writer's default range, plus float slack.
bool Near(double stored, double expected, double low, double high) {
  const double clamped = expected < low ? low : expected > high ? high : expected;
  return fabs(stored - clamped) <= (high - low) / 255.0 / 2 + 1e-6;
}

int Verify(const vector<string>& args) {
  const string path = ArgValue(args, "--store"), in = ArgValue(args, "--in");
  string expectedPairing;
  if (path.empty() || !PairingID(ArgValue(args, "--pairing-id"), expectedPairing))
    return 1;

  string magic(4, '\0');
  ifstream head(path.c_str(), ios::binary);
  head.read(&magic[0], 4);

  string error;
  size_t checked = 0, bad = 0;
  if (magic == "CKC1") {
    CharPairStore store;
    if (!store.open(path, &error) || !store.verify(&error)) {
      cerr << path << ": " << error << endl;
      return 1;
    }
    if (!ArgValue(args, "--pairing-id").empty() &&
        store.pairingID() != expectedPairing) {
      cerr << path << ": pairing id differs" << endl;
      return 1;
    }
    if (!in.empty() &&
        !ReadRows(in, 3, [&](const vector<string>& f, double score) {
          double stored;
          ++checked;
          if (!ContextScoring::IsOneCharacter(f[0]) ||
              !ContextScoring::IsOneCharacter(f[1]) ||
              !store.lookup(ContextScoring::FirstCodePoint(f[0]),
                            ContextScoring::FirstCodePoint(f[1]), stored) ||
              !Near(stored, score, -3.0, 3.0))
            ++bad;
          return true;
        }))
      return 1;
    cout << "pairs " << store.pairCount();
  } else if (magic == "CKT1") {
    TrigramStore store;
    if (!store.open(path, &error) || !store.verify(&error)) {
      cerr << path << ": " << error << endl;
      return 1;
    }
    if (!ArgValue(args, "--pairing-id").empty() &&
        store.pairingID() != expectedPairing) {
      cerr << path << ": pairing id differs" << endl;
      return 1;
    }
    if (!in.empty() &&
        !ReadRows(in, 4, [&](const vector<string>& f, double score) {
          double stored;
          ++checked;
          if (!store.lookup(store.prefix(store.wordID(f[0]), store.wordID(f[1])),
                            store.wordID(f[2]), stored) ||
              !Near(stored, score, -2.0, 2.0))
            ++bad;
          return true;
        }))
      return 1;
    cout << "words " << store.wordCount() << " prefixes " << store.prefixCount()
         << " triples " << store.rowCount();
  } else {
    cerr << path << ": not a context store" << endl;
    return 1;
  }
  if (!in.empty()) cout << " checked " << checked << " wrong " << bad;
  cout << endl;
  return bad ? 1 : 0;
}

}  // namespace

int main(int argc, char** argv) {
  vector<string> args(argv + 1, argv + argc);
  const string command = args.empty() ? "" : args[0];
  if (command == "chars") return BuildChars(args);
  if (command == "trigrams") return BuildTrigrams(args);
  if (command == "verify") return Verify(args);
  cerr << "usage: ContextStoreTool chars|trigrams --in TSV --out FILE "
          "[--pairing-id HEX]\n"
          "       ContextStoreTool verify --store FILE [--in TSV] "
          "[--pairing-id HEX]"
       << endl;
  return 1;
}
