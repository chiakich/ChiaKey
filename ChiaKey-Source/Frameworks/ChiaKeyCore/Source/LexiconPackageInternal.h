//
// LexiconPackageInternal.h
//
// Shared between the LexiconPackage sources; not a public header.
//

#ifndef ChiaKeyCore_LexiconPackageInternal_h
#define ChiaKeyCore_LexiconPackageInternal_h

#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace ChiaKey {
namespace LexiconV2 {
namespace Internal {

enum : std::uint64_t {
  c_maxManifestSize = 64 * 1024,
  c_maxSignatureSize = 1024,
  c_maxPointerFileSize = 4 * 1024,
  // bigrams.ckb cannot exceed 4 GB by its own format
  c_maxDataFileSize = 0xffffffffULL
};

bool Fail(std::string* error, const std::string& message);

struct JSONValue {
  enum Type { Null, Bool, Number, String, Array, Object };
  Type type = Null;
  bool truth = false;
  std::uint64_t number = 0;
  std::string string;
  std::vector<JSONValue> items;
  std::vector<std::pair<std::string, JSONValue> > members;

  const JSONValue* member(const std::string& key) const;
};

// Strict: no duplicate keys, no trailing bytes, numbers are non-negative
// integers, strings are valid UTF-8 without NUL.
bool ParseJSON(const std::string& text, JSONValue* value);
std::string QuoteJSON(const std::string& text);
bool IsValidUTF8(const std::string& text);

// [A-Za-z0-9._-], not starting with . or -, not ending with .
bool IsSafeToken(const std::string& text, std::size_t maximumLength);
bool IsLowerHex(const std::string& text, std::size_t length);
std::string LowerASCII(const std::string& text);

struct ReleaseVersion {
  unsigned year = 0;
  unsigned month = 0;
  unsigned build = 0;
};

bool ParseReleaseVersion(const std::string& text, ReleaseVersion* version);
bool ParseTimestamp(const std::string& text, std::int64_t* epoch);

}  // namespace Internal
}  // namespace LexiconV2
}  // namespace ChiaKey

#endif
