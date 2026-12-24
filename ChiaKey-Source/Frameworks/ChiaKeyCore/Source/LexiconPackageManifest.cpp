//
// LexiconPackageManifest.cpp
//

#include <cstring>
#include <map>

#include "LexiconPackageInternal.h"

namespace ChiaKey {
namespace LexiconV2 {

const char* const kManifestName = "manifest.json";
const char* const kSignatureName = "manifest.json.sig";
const char* const kInUseLockName = "in-use.lock";
const char* const kRoleLexiconDatabase = "lexicon-db";
const char* const kRoleBigramStore = "bigram-store";
const char* const kRoleCharPairStore = "char-pair-store";
const char* const kRoleTrigramStore = "trigram-store";

bool Fail(std::string* error, const std::string& message) {
  if (error) *error = message;
  return false;
}

// --- JSON --------------------------------------------------------------------

const JSONValue* JSONValue::member(const std::string& key) const {
  for (std::size_t i = 0; i < members.size(); ++i)
    if (members[i].first == key) return &members[i].second;
  return nullptr;
}

namespace {

class JSONParser {
 public:
  explicit JSONParser(const std::string& text)
      : at_(text.data()), end_(text.data() + text.size()) {}

  bool parseDocument(JSONValue* value) {
    skipSpace();
    if (!parseValue(value, 0)) return false;
    skipSpace();
    return at_ == end_;
  }

 private:
  enum { c_maxDepth = 8 };

  void skipSpace() {
    while (at_ < end_ &&
           (*at_ == ' ' || *at_ == '\t' || *at_ == '\n' || *at_ == '\r'))
      ++at_;
  }

  bool literal(const char* word) {
    const std::size_t length = std::strlen(word);
    if ((std::size_t)(end_ - at_) < length || std::memcmp(at_, word, length))
      return false;
    at_ += length;
    return true;
  }

  bool parseValue(JSONValue* value, int depth) {
    if (at_ == end_ || depth > c_maxDepth) return false;
    switch (*at_) {
      case '{':
        return parseObject(value, depth);
      case '[':
        return parseArray(value, depth);
      case '"':
        value->type = JSONValue::String;
        return parseString(&value->string);
      case 't':
        value->type = JSONValue::Bool;
        value->truth = true;
        return literal("true");
      case 'f':
        value->type = JSONValue::Bool;
        value->truth = false;
        return literal("false");
      case 'n':
        value->type = JSONValue::Null;
        return literal("null");
      default:
        return parseNumber(value);
    }
  }

  bool parseObject(JSONValue* value, int depth) {
    value->type = JSONValue::Object;
    ++at_;
    skipSpace();
    if (at_ < end_ && *at_ == '}') {
      ++at_;
      return true;
    }
    for (;;) {
      skipSpace();
      std::string key;
      if (at_ == end_ || *at_ != '"' || !parseString(&key)) return false;
      // a duplicate key means two readers could disagree on the value
      if (value->member(key)) return false;
      skipSpace();
      if (at_ == end_ || *at_ != ':') return false;
      ++at_;
      skipSpace();
      value->members.push_back(std::make_pair(key, JSONValue()));
      if (!parseValue(&value->members.back().second, depth + 1)) return false;
      skipSpace();
      if (at_ == end_) return false;
      if (*at_ == '}') {
        ++at_;
        return true;
      }
      if (*at_ != ',') return false;
      ++at_;
    }
  }

  bool parseArray(JSONValue* value, int depth) {
    value->type = JSONValue::Array;
    ++at_;
    skipSpace();
    if (at_ < end_ && *at_ == ']') {
      ++at_;
      return true;
    }
    for (;;) {
      skipSpace();
      value->items.push_back(JSONValue());
      if (!parseValue(&value->items.back(), depth + 1)) return false;
      skipSpace();
      if (at_ == end_) return false;
      if (*at_ == ']') {
        ++at_;
        return true;
      }
      if (*at_ != ',') return false;
      ++at_;
    }
  }

  // Non-negative integers only: nothing in a manifest is anything else.
  bool parseNumber(JSONValue* value) {
    const char* start = at_;
    std::uint64_t number = 0;
    while (at_ < end_ && *at_ >= '0' && *at_ <= '9') {
      const std::uint64_t digit = (std::uint64_t)(*at_ - '0');
      if (number > (UINT64_MAX - digit) / 10) return false;
      number = number * 10 + digit;
      ++at_;
    }
    if (at_ == start) return false;
    if (at_ - start > 1 && *start == '0') return false;
    if (at_ < end_ && (*at_ == '.' || *at_ == 'e' || *at_ == 'E')) return false;
    value->type = JSONValue::Number;
    value->number = number;
    return true;
  }

  bool hex4(unsigned* code) {
    if (end_ - at_ < 4) return false;
    unsigned value = 0;
    for (int i = 0; i < 4; ++i) {
      const char c = *at_++;
      value <<= 4;
      if (c >= '0' && c <= '9')
        value |= (unsigned)(c - '0');
      else if (c >= 'a' && c <= 'f')
        value |= (unsigned)(c - 'a' + 10);
      else if (c >= 'A' && c <= 'F')
        value |= (unsigned)(c - 'A' + 10);
      else
        return false;
    }
    *code = value;
    return true;
  }

  static void appendUTF8(std::string* out, unsigned code) {
    if (code < 0x80) {
      out->push_back((char)code);
    } else if (code < 0x800) {
      out->push_back((char)(0xc0 | (code >> 6)));
      out->push_back((char)(0x80 | (code & 0x3f)));
    } else if (code < 0x10000) {
      out->push_back((char)(0xe0 | (code >> 12)));
      out->push_back((char)(0x80 | ((code >> 6) & 0x3f)));
      out->push_back((char)(0x80 | (code & 0x3f)));
    } else {
      out->push_back((char)(0xf0 | (code >> 18)));
      out->push_back((char)(0x80 | ((code >> 12) & 0x3f)));
      out->push_back((char)(0x80 | ((code >> 6) & 0x3f)));
      out->push_back((char)(0x80 | (code & 0x3f)));
    }
  }

  bool parseString(std::string* out) {
    ++at_;
    for (;;) {
      if (at_ == end_) return false;
      const unsigned char c = (unsigned char)*at_++;
      if (c == '"') return IsValidUTF8(*out);
      if (c < 0x20) return false;
      if (c != '\\') {
        out->push_back((char)c);
        continue;
      }
      if (at_ == end_) return false;
      const char escape = *at_++;
      switch (escape) {
        case '"':
        case '\\':
        case '/':
          out->push_back(escape);
          break;
        case 'b':
          out->push_back('\b');
          break;
        case 'f':
          out->push_back('\f');
          break;
        case 'n':
          out->push_back('\n');
          break;
        case 'r':
          out->push_back('\r');
          break;
        case 't':
          out->push_back('\t');
          break;
        case 'u': {
          unsigned code;
          if (!hex4(&code)) return false;
          if (code >= 0xdc00 && code <= 0xdfff) return false;
          if (code >= 0xd800 && code <= 0xdbff) {
            unsigned low;
            if (end_ - at_ < 2 || at_[0] != '\\' || at_[1] != 'u') return false;
            at_ += 2;
            if (!hex4(&low) || low < 0xdc00 || low > 0xdfff) return false;
            code = 0x10000 + ((code - 0xd800) << 10) + (low - 0xdc00);
          }
          if (!code) return false;
          appendUTF8(out, code);
          break;
        }
        default:
          return false;
      }
    }
  }

  const char* at_;
  const char* end_;
};

}  // namespace

bool IsValidUTF8(const std::string& text) {
  const unsigned char* at = (const unsigned char*)text.data();
  const unsigned char* end = at + text.size();
  while (at < end) {
    const unsigned char c = *at++;
    if (!c) return false;
    if (c < 0x80) continue;
    int more;
    unsigned code;
    if ((c & 0xe0) == 0xc0) {
      more = 1;
      code = c & 0x1f;
    } else if ((c & 0xf0) == 0xe0) {
      more = 2;
      code = c & 0x0f;
    } else if ((c & 0xf8) == 0xf0) {
      more = 3;
      code = c & 0x07;
    } else {
      return false;
    }
    if (end - at < more) return false;
    for (int i = 0; i < more; ++i) {
      if ((*at & 0xc0) != 0x80) return false;
      code = (code << 6) | (*at++ & 0x3f);
    }
    static const unsigned minimum[] = {0, 0x80, 0x800, 0x10000};
    if (code < minimum[more] || code > 0x10ffff ||
        (code >= 0xd800 && code <= 0xdfff))
      return false;
  }
  return true;
}

bool ParseJSON(const std::string& text, JSONValue* value) {
  *value = JSONValue();
  return JSONParser(text).parseDocument(value);
}

bool IsSafeToken(const std::string& text, std::size_t maximumLength) {
  if (text.empty() || text.size() > maximumLength || text[0] == '.' ||
      text[0] == '-')
    return false;
  for (std::size_t i = 0; i < text.size(); ++i) {
    const char c = text[i];
    const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                    (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '-';
    if (!ok) return false;
  }
  // Windows drops a trailing dot, so two names could land on one file
  return text[text.size() - 1] != '.';
}

std::string LowerASCII(const std::string& text) {
  std::string out = text;
  for (std::size_t i = 0; i < out.size(); ++i)
    if (out[i] >= 'A' && out[i] <= 'Z') out[i] = (char)(out[i] - 'A' + 'a');
  return out;
}

bool IsLowerHex(const std::string& text, std::size_t length) {
  if (text.size() != length) return false;
  for (std::size_t i = 0; i < text.size(); ++i) {
    const char c = text[i];
    if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false;
  }
  return true;
}

bool ParseReleaseVersion(const std::string& text, ReleaseVersion* version) {
  // YYYY.MM.N
  if (text.size() < 9 || text.size() > 16 || text[4] != '.' || text[7] != '.')
    return false;
  unsigned parts[3] = {0, 0, 0};
  int part = 0;
  for (std::size_t i = 0; i < text.size(); ++i) {
    if (i == 4 || i == 7) {
      ++part;
      continue;
    }
    if (text[i] < '0' || text[i] > '9') return false;
    parts[part] = parts[part] * 10 + (unsigned)(text[i] - '0');
  }
  // one spelling per version, or equal versions would get two directory names
  if (text.size() > 9 && text[8] == '0') return false;
  if (parts[0] < 2000 || parts[1] < 1 || parts[1] > 12) return false;
  version->year = parts[0];
  version->month = parts[1];
  version->build = parts[2];
  return true;
}

namespace {

bool TwoDigits(const std::string& text, std::size_t at, int* value) {
  if (text[at] < '0' || text[at] > '9' || text[at + 1] < '0' ||
      text[at + 1] > '9')
    return false;
  *value = (text[at] - '0') * 10 + (text[at + 1] - '0');
  return true;
}

}  // namespace

// Exactly YYYY-MM-DDTHH:MM:SSZ.
bool ParseTimestamp(const std::string& text, std::int64_t* epoch) {
  if (text.size() != 20 || text[4] != '-' || text[7] != '-' ||
      text[10] != 'T' || text[13] != ':' || text[16] != ':' || text[19] != 'Z')
    return false;
  int century, yearInCentury, month, day, hour, minute, second;
  if (!TwoDigits(text, 0, &century) || !TwoDigits(text, 2, &yearInCentury) ||
      !TwoDigits(text, 5, &month) || !TwoDigits(text, 8, &day) ||
      !TwoDigits(text, 11, &hour) || !TwoDigits(text, 14, &minute) ||
      !TwoDigits(text, 17, &second))
    return false;
  const int year = century * 100 + yearInCentury;
  static const int daysInMonth[] = {31, 28, 31, 30, 31, 30,
                                    31, 31, 30, 31, 30, 31};
  if (year < 1970 || month < 1 || month > 12 || hour > 23 || minute > 59 ||
      second > 59)
    return false;
  const bool leap = (year % 4 == 0 && year % 100 != 0) || year % 400 == 0;
  if (day < 1 || day > daysInMonth[month - 1] + (month == 2 && leap ? 1 : 0))
    return false;

  // days from civil, Howard Hinnant's algorithm
  const std::int64_t y = month <= 2 ? year - 1 : year;
  const std::int64_t era = y / 400;
  const std::int64_t yearOfEra = y - era * 400;
  const std::int64_t dayOfYear =
      (153 * (month + (month > 2 ? -3 : 9)) + 2) / 5 + day - 1;
  const std::int64_t dayOfEra =
      yearOfEra * 365 + yearOfEra / 4 - yearOfEra / 100 + dayOfYear;
  const std::int64_t days = era * 146097 + dayOfEra - 719468;
  *epoch = days * 86400 + hour * 3600 + minute * 60 + second;
  return true;
}

// --- manifest ----------------------------------------------------------------

bool Manifest::isDev() const { return version == "dev"; }

const ManifestFile* Manifest::fileForRole(const std::string& role) const {
  for (std::size_t i = 0; i < files.size(); ++i)
    if (files[i].role == role) return &files[i];
  return nullptr;
}

std::vector<int> SupportedFormats() { return std::vector<int>{2, 3}; }

namespace {

bool StringMember(const JSONValue& object, const char* key, std::string* out,
                  std::string* error) {
  const JSONValue* value = object.member(key);
  if (!value || value->type != JSONValue::String || value->string.empty())
    return Fail(error, std::string("manifest: missing or bad \"") + key + "\"");
  *out = value->string;
  return true;
}

bool NumberMember(const JSONValue& object, const char* key, std::uint64_t* out,
                  std::string* error) {
  const JSONValue* value = object.member(key);
  if (!value || value->type != JSONValue::Number)
    return Fail(error, std::string("manifest: missing or bad \"") + key + "\"");
  *out = value->number;
  return true;
}

}  // namespace

int ManifestFormat(const std::string& bytes) {
  JSONValue root;
  std::uint64_t format;
  if (bytes.empty() || bytes.size() > c_maxManifestSize ||
      !ParseJSON(bytes, &root) || root.type != JSONValue::Object ||
      !NumberMember(root, "format", &format, nullptr) || format > 1000)
    return 0;
  return (int)format;
}

bool ParseManifest(const std::string& bytes, ManifestOrigin origin,
                   const std::vector<int>& supportedFormats, Manifest* manifest,
                   std::string* error) {
  if (bytes.empty() || bytes.size() > c_maxManifestSize)
    return Fail(error, "manifest: bad size");

  JSONValue root;
  if (!ParseJSON(bytes, &root) || root.type != JSONValue::Object)
    return Fail(error, "manifest: not a JSON object");

  Manifest result;
  std::string publishedAt;

  // The format gate comes first: the other rules belong to a format.
  std::uint64_t format;
  if (!NumberMember(root, "format", &format, error)) return false;
  bool supported = false;
  for (std::size_t i = 0; i < supportedFormats.size(); ++i)
    if (supportedFormats[i] > 0 && (std::uint64_t)supportedFormats[i] == format)
      supported = true;
  if (!supported) return Fail(error, "manifest: unsupported format");
  result.format = (int)format;

  if (!StringMember(root, "version", &result.version, error) ||
      !StringMember(root, "published_at", &publishedAt, error) ||
      !StringMember(root, "key_id", &result.keyID, error))
    return false;

  ReleaseVersion version;
  const bool isRelease = ParseReleaseVersion(result.version, &version);
  if (result.version == "dev") {
    if (origin == ManifestOrigin::Remote)
      return Fail(error, "manifest: a remote manifest cannot be version dev");
  } else if (!isRelease) {
    return Fail(error, "manifest: bad version");
  } else if (origin == ManifestOrigin::LocalDev) {
    return Fail(error, "manifest: a local package must be version dev");
  }

  if (!ParseTimestamp(publishedAt, &result.publishedAtEpoch))
    return Fail(error, "manifest: bad published_at");
  if (!IsSafeToken(result.keyID, 32)) return Fail(error, "manifest: bad key_id");

  const JSONValue* files = root.member("files");
  if (!files || files->type != JSONValue::Array)
    return Fail(error, "manifest: missing or bad \"files\"");
  // Format 3 adds the context stores; each format has exactly its own roles.
  static const char* const roles[] = {kRoleLexiconDatabase, kRoleBigramStore,
                                      kRoleCharPairStore, kRoleTrigramStore};
  static const char* const fixedNames[] = {nullptr, "bigrams.ckb", "chars.ckc",
                                           "trigrams.ckt"};
  const std::size_t roleCount = result.format >= 3 ? 4 : 2;
  for (std::size_t i = 0; i < files->items.size(); ++i) {
    const JSONValue& item = files->items[i];
    if (item.type != JSONValue::Object)
      return Fail(error, "manifest: bad file entry");
    ManifestFile file;
    if (!StringMember(item, "role", &file.role, error) ||
        !StringMember(item, "name", &file.name, error) ||
        !NumberMember(item, "size", &file.size, error) ||
        !StringMember(item, "sha256", &file.sha256, error))
      return false;

    bool known = false;
    for (std::size_t r = 0; r < roleCount; ++r)
      if (file.role == roles[r]) known = true;
    // hosts log this message, so an unchecked value must not reach it
    if (!known)
      return Fail(error, IsSafeToken(file.role, 32)
                             ? "manifest: unknown role " + file.role
                             : std::string("manifest: unknown role"));
    if (result.fileForRole(file.role))
      return Fail(error, "manifest: duplicate role " + file.role);
    // the engine looks for each store by its name beside the lexicon
    for (std::size_t r = 0; r < roleCount; ++r)
      if (file.role == roles[r] && fixedNames[r] && file.name != fixedNames[r])
        return Fail(error, "manifest: the " + file.role + " must be named " +
                               fixedNames[r]);

    const std::string lowered = LowerASCII(file.name);
    if (!IsSafeToken(file.name, 64) || lowered == kManifestName ||
        lowered == kSignatureName || lowered == kInUseLockName)
      return Fail(error, "manifest: unsafe file name");
    // both platforms' default file systems fold case
    for (std::size_t k = 0; k < result.files.size(); ++k)
      if (LowerASCII(result.files[k].name) == lowered)
        return Fail(error, "manifest: duplicate file name");

    if (!file.size || file.size > c_maxDataFileSize)
      return Fail(error, "manifest: bad size for " + file.name);
    if (!IsLowerHex(file.sha256, 64))
      return Fail(error, "manifest: bad sha256 for " + file.name);
    result.files.push_back(file);
  }
  if (result.files.size() != roleCount)
    return Fail(error, "manifest: a required role is missing");

  const JSONValue* probes = root.member("probes");
  if (!probes || probes->type != JSONValue::Array || probes->items.empty())
    return Fail(error, "manifest: missing or empty \"probes\"");
  for (std::size_t i = 0; i < probes->items.size(); ++i) {
    const JSONValue& item = probes->items[i];
    if (item.type != JSONValue::Object)
      return Fail(error, "manifest: bad probe");
    ManifestProbe probe;
    if (!StringMember(item, "layout", &probe.layout, error) ||
        !StringMember(item, "keys", &probe.keys, error) ||
        !StringMember(item, "expect", &probe.expect, error))
      return false;
    result.probes.push_back(probe);
  }

  if (manifest) *manifest = result;
  return true;
}

bool CompareVersions(const std::string& left, const std::string& right,
                     int* order) {
  ReleaseVersion a, b;
  if (!ParseReleaseVersion(left, &a) || !ParseReleaseVersion(right, &b))
    return false;
  const unsigned l[] = {a.year, a.month, a.build};
  const unsigned r[] = {b.year, b.month, b.build};
  *order = 0;
  for (int i = 0; i < 3 && !*order; ++i)
    if (l[i] != r[i]) *order = l[i] < r[i] ? -1 : 1;
  return true;
}

std::string PackageDirectoryName(const Manifest& manifest,
                                 const std::string& manifestBytes) {
  return manifest.version + "-" + SHA256Hex(manifestBytes).substr(0, 12);
}

}  // namespace LexiconV2
}  // namespace ChiaKey
