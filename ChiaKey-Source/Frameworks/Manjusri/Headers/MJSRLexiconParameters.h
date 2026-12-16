//
// MJSRLexiconParameters.h
//
// Copyright (c) 2026 Chiaki.C. All rights reserved.
//

#ifndef MJSRLexiconParameters_h
#define MJSRLexiconParameters_h

// Tuning values a V2 lexicon carries in its `parameters` table. Header-only and
// on plain sqlite3, like MJSRUserPhrasePrior.h, so the editors can share it.

#include <sqlite3.h>

#include <string>

namespace Manjusri {

struct LexiconParameters {
  // True for a V2 lexicon: scores are log10 of real probabilities.
  bool realProbabilities;
  double phraseLengthBonus;
  double learnedBigramScore;
  double unigramPromotion;
  double userPhrasePrior;
  // log10 of the interpolation weight every word backs off with.
  double backoffWeight;
  // longest phrase the graph builds and completion offers
  size_t maxPhraseSyllables;
  // Weights of chars.ckc and trigrams.ckt in the walk; 0 leaves a store unused.
  double charPairWeight;
  double charPairUnseen;
  double trigramWeight;
  // keys whose value was unusable, space-separated, for the caller to log
  std::string rejected;

  LexiconParameters()
      : realProbabilities(false),
        phraseLengthBonus(1.0),
        learnedBigramScore(0.0),
        unigramPromotion(1.0),
        userPhrasePrior(-4.5),
        backoffWeight(-0.5228787),
        maxPhraseSyllables(8),
        charPairWeight(0.0),
        charPairUnseen(-1.5),
        trigramWeight(0.0) {}
};

// A lexicon update can change these without an app release, so a value outside
// its range is ignored rather than trusted.
inline void ApplyLexiconParameter(LexiconParameters& parameters,
                                  const std::string& key, double value) {
  struct Range {
    const char* key;
    double LexiconParameters::*field;
    double low;
    double high;
  };
  static const Range ranges[] = {
      {"phrase_length_bonus", &LexiconParameters::phraseLengthBonus, 0.0, 3.0},
      {"learned_bigram_score", &LexiconParameters::learnedBigramScore, -3.0,
       0.0},
      {"unigram_promotion", &LexiconParameters::unigramPromotion, 0.0, 1.0},
      {"user_phrase_prior", &LexiconParameters::userPhrasePrior, -8.0, -2.0},
      {"backoff_weight", &LexiconParameters::backoffWeight, -3.0, 0.0},
      {"char_pair_weight", &LexiconParameters::charPairWeight, 0.0, 1.0},
      {"char_pair_unseen", &LexiconParameters::charPairUnseen, -3.0, 0.0},
      {"trigram_weight", &LexiconParameters::trigramWeight, 0.0, 2.0},
  };
  if (key == "max_phrase_syllables") {
    // graph building grows with the span, so the ceiling is kept low
    if (value >= 4 && value <= 12 && value == (double)(size_t)value)
      parameters.maxPhraseSyllables = (size_t)value;
    else
      parameters.rejected += key + " ";
    return;
  }
  for (size_t i = 0; i < sizeof(ranges) / sizeof(ranges[0]); ++i) {
    if (key != ranges[i].key) continue;
    if (value >= ranges[i].low && value <= ranges[i].high)
      parameters.*(ranges[i].field) = value;
    else
      parameters.rejected += key + " ";
    return;
  }
}

// Plain decimals only. Checked by hand because strtod follows the host
// process's locale, and the TSF DLL lives in other people's processes.
inline bool IsPlainDecimal(const char* text) {
  if (*text == '-') ++text;
  bool digits = false;
  for (; *text >= '0' && *text <= '9'; ++text) digits = true;
  if (*text == '.') {
    ++text;
    for (; *text >= '0' && *text <= '9'; ++text) digits = true;
  }
  return digits && *text == '\0';
}

// `schema` is the attached name with its dot ("supplement.") or empty for main.
inline LexiconParameters ReadLexiconParameters(sqlite3* db,
                                               const std::string& schema = "") {
  LexiconParameters parameters;
  if (!db) return parameters;

  sqlite3_stmt* statement = NULL;
  const std::string sql =
      "SELECT key, value, CAST(value AS REAL) FROM " + schema + "parameters";
  if (sqlite3_prepare_v2(db, sql.c_str(), -1, &statement, NULL) != SQLITE_OK) {
    sqlite3_finalize(statement);
    return parameters;
  }
  parameters.realProbabilities = true;
  while (sqlite3_step(statement) == SQLITE_ROW) {
    const unsigned char* key = sqlite3_column_text(statement, 0);
    const unsigned char* value = sqlite3_column_text(statement, 1);
    if (!key || !value) continue;
    const std::string name = reinterpret_cast<const char*>(key);
    if (!IsPlainDecimal(reinterpret_cast<const char*>(value))) {
      parameters.rejected += name + " ";
      continue;
    }
    ApplyLexiconParameter(parameters, name, sqlite3_column_double(statement, 2));
  }
  sqlite3_finalize(statement);
  return parameters;
}

}  // namespace Manjusri

#endif
