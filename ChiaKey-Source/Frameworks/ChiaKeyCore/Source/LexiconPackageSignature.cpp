//
// LexiconPackageSignature.cpp
//
// SHA-256, and ECDSA P-256 verification of manifest.json. The curve arithmetic
// is the platform's (Security.framework, CNG, OpenSSL); this file never implements it.
//

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <bcrypt.h>
#elif defined(__APPLE__)
#include <CommonCrypto/CommonDigest.h>
#include <CoreFoundation/CoreFoundation.h>
#include <Security/Security.h>
#endif
#if defined(CHIAKEY_OPENSSL_VERIFIER)
#include <openssl/err.h>
#include <openssl/evp.h>
#include <openssl/x509.h>
#endif

#include <cstring>

#include "LexiconPackageInternal.h"

namespace ChiaKey {
namespace LexiconV2 {

// --- SHA-256 (FIPS 180-4) ----------------------------------------------------

namespace {

const std::uint32_t c_roundConstants[64] = {
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1,
    0x923f82a4, 0xab1c5ed5, 0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3,
    0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174, 0xe49b69c1, 0xefbe4786,
    0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
    0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147,
    0x06ca6351, 0x14292967, 0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13,
    0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85, 0xa2bfe8a1, 0xa81a664b,
    0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
    0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a,
    0x5b9cca4f, 0x682e6ff3, 0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208,
    0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};

inline std::uint32_t RotateRight(std::uint32_t value, int bits) {
  return (value >> bits) | (value << (32 - bits));
}

#if defined(_WIN32)
struct PlatformHash {
  BCRYPT_ALG_HANDLE algorithm = nullptr;
  BCRYPT_HASH_HANDLE hash = nullptr;
  ~PlatformHash() {
    if (hash) BCryptDestroyHash(hash);
    if (algorithm) BCryptCloseAlgorithmProvider(algorithm, 0);
  }
};

PlatformHash* OpenPlatformHash() {
  PlatformHash* platform = new PlatformHash;
  if (BCryptOpenAlgorithmProvider(&platform->algorithm,
                                  BCRYPT_SHA256_ALGORITHM, nullptr, 0) != 0 ||
      BCryptCreateHash(platform->algorithm, &platform->hash, nullptr, 0,
                       nullptr, 0, 0) != 0) {
    delete platform;
    return nullptr;
  }
  return platform;
}
#elif defined(__APPLE__)
typedef CC_SHA256_CTX PlatformHash;

PlatformHash* OpenPlatformHash() {
  PlatformHash* platform = new PlatformHash;
  CC_SHA256_Init(platform);
  return platform;
}
#endif

}  // namespace

SHA256::SHA256() : platform_(nullptr), length_(0), buffered_(0) {
  static const std::uint32_t initial[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372,
                                           0xa54ff53a, 0x510e527f, 0x9b05688c,
                                           0x1f83d9ab, 0x5be0cd19};
  std::memcpy(state_, initial, sizeof(state_));
#if defined(_WIN32) || defined(__APPLE__)
  platform_ = OpenPlatformHash();
#endif
}

SHA256::~SHA256() {
#if defined(_WIN32) || defined(__APPLE__)
  delete static_cast<PlatformHash*>(platform_);
#endif
}

void SHA256::compress(const unsigned char* block) {
  std::uint32_t w[64];
  for (int i = 0; i < 16; ++i)
    w[i] = ((std::uint32_t)block[i * 4] << 24) |
           ((std::uint32_t)block[i * 4 + 1] << 16) |
           ((std::uint32_t)block[i * 4 + 2] << 8) |
           (std::uint32_t)block[i * 4 + 3];
  for (int i = 16; i < 64; ++i) {
    const std::uint32_t s0 = RotateRight(w[i - 15], 7) ^
                             RotateRight(w[i - 15], 18) ^ (w[i - 15] >> 3);
    const std::uint32_t s1 = RotateRight(w[i - 2], 17) ^
                             RotateRight(w[i - 2], 19) ^ (w[i - 2] >> 10);
    w[i] = w[i - 16] + s0 + w[i - 7] + s1;
  }

  std::uint32_t a = state_[0], b = state_[1], c = state_[2], d = state_[3];
  std::uint32_t e = state_[4], f = state_[5], g = state_[6], h = state_[7];
  for (int i = 0; i < 64; ++i) {
    const std::uint32_t s1 =
        RotateRight(e, 6) ^ RotateRight(e, 11) ^ RotateRight(e, 25);
    const std::uint32_t choose = (e & f) ^ (~e & g);
    const std::uint32_t t1 = h + s1 + choose + c_roundConstants[i] + w[i];
    const std::uint32_t s0 =
        RotateRight(a, 2) ^ RotateRight(a, 13) ^ RotateRight(a, 22);
    const std::uint32_t majority = (a & b) ^ (a & c) ^ (b & c);
    const std::uint32_t t2 = s0 + majority;
    h = g;
    g = f;
    f = e;
    e = d + t1;
    d = c;
    c = b;
    b = a;
    a = t1 + t2;
  }
  state_[0] += a;
  state_[1] += b;
  state_[2] += c;
  state_[3] += d;
  state_[4] += e;
  state_[5] += f;
  state_[6] += g;
  state_[7] += h;
}

void SHA256::update(const void* data, std::size_t length) {
  const unsigned char* at = static_cast<const unsigned char*>(data);
#if defined(_WIN32) || defined(__APPLE__)
  if (platform_) {
    PlatformHash* platform = static_cast<PlatformHash*>(platform_);
    // both take 32-bit lengths
    while (length) {
      const std::size_t take = length < 0x40000000 ? length : 0x40000000;
#if defined(_WIN32)
      BCryptHashData(platform->hash, const_cast<PUCHAR>(at), (ULONG)take, 0);
#else
      CC_SHA256_Update(platform, at, (CC_LONG)take);
#endif
      at += take;
      length -= take;
    }
    return;
  }
#endif
  length_ += length;
  if (buffered_) {
    const std::size_t take =
        length < 64 - buffered_ ? length : 64 - buffered_;
    std::memcpy(buffer_ + buffered_, at, take);
    buffered_ += take;
    at += take;
    length -= take;
    if (buffered_ < 64) return;
    compress(buffer_);
    buffered_ = 0;
  }
  for (; length >= 64; at += 64, length -= 64) compress(at);
  if (length) {
    std::memcpy(buffer_, at, length);
    buffered_ = length;
  }
}

std::string SHA256::finish() {
#if defined(_WIN32) || defined(__APPLE__)
  if (platform_) {
    std::string digest(32, '\0');
    PlatformHash* platform = static_cast<PlatformHash*>(platform_);
#if defined(_WIN32)
    BCryptFinishHash(platform->hash, reinterpret_cast<PUCHAR>(&digest[0]), 32,
                     0);
#else
    CC_SHA256_Final(reinterpret_cast<unsigned char*>(&digest[0]), platform);
#endif
    return digest;
  }
#endif
  const std::uint64_t bits = length_ * 8;
  static const unsigned char padding[64] = {0x80};
  update(padding, buffered_ < 56 ? 56 - buffered_ : 120 - buffered_);
  unsigned char tail[8];
  for (int i = 0; i < 8; ++i) tail[i] = (unsigned char)(bits >> (56 - i * 8));
  update(tail, 8);

  std::string digest(32, '\0');
  for (int i = 0; i < 8; ++i)
    for (int k = 0; k < 4; ++k)
      digest[i * 4 + k] = (char)(state_[i] >> (24 - k * 8));
  return digest;
}

std::string ToHex(const std::string& bytes) {
  static const char digits[] = "0123456789abcdef";
  std::string hex;
  hex.reserve(bytes.size() * 2);
  for (std::size_t i = 0; i < bytes.size(); ++i) {
    const unsigned char c = (unsigned char)bytes[i];
    hex.push_back(digits[c >> 4]);
    hex.push_back(digits[c & 15]);
  }
  return hex;
}

std::string SHA256Hex(const std::string& bytes) {
  SHA256 hash;
  hash.update(bytes.data(), bytes.size());
  return ToHex(hash.finish());
}

// --- encodings ---------------------------------------------------------------

bool DecodeHex(const std::string& hex, std::string* bytes) {
  if (hex.size() % 2) return false;
  std::string out;
  out.reserve(hex.size() / 2);
  for (std::size_t i = 0; i < hex.size(); ++i) {
    const char c = hex[i];
    int nibble;
    if (c >= '0' && c <= '9')
      nibble = c - '0';
    else if (c >= 'a' && c <= 'f')
      nibble = c - 'a' + 10;
    else if (c >= 'A' && c <= 'F')
      nibble = c - 'A' + 10;
    else
      return false;
    if (i % 2)
      out[out.size() - 1] = (char)(((unsigned char)out[out.size() - 1] << 4) | nibble);
    else
      out.push_back((char)nibble);
  }
  *bytes = out;
  return true;
}

// Standard alphabet with padding. Line breaks are allowed because the usual
// tools wrap their output; nothing else is.
bool DecodeBase64(const std::string& text, std::string* bytes) {
  std::string out;
  unsigned accumulator = 0;
  int count = 0;
  int padding = 0;
  for (std::size_t i = 0; i < text.size(); ++i) {
    const char c = text[i];
    if (c == '\n' || c == '\r') continue;
    int value;
    if (c == '=') {
      if (++padding > 2) return false;
      value = 0;
    } else {
      if (padding) return false;
      if (c >= 'A' && c <= 'Z')
        value = c - 'A';
      else if (c >= 'a' && c <= 'z')
        value = c - 'a' + 26;
      else if (c >= '0' && c <= '9')
        value = c - '0' + 52;
      else if (c == '+')
        value = 62;
      else if (c == '/')
        value = 63;
      else
        return false;
    }
    accumulator = (accumulator << 6) | (unsigned)value;
    if (++count == 4) {
      out.push_back((char)(accumulator >> 16));
      out.push_back((char)(accumulator >> 8));
      out.push_back((char)accumulator);
      accumulator = 0;
      count = 0;
    }
  }
  if (count || out.empty()) return false;
  // the bits under the padding must be zero: one spelling per value
  if (padding) {
    for (int i = 0; i < padding; ++i)
      if (out[out.size() - 1 - (std::size_t)i]) return false;
    out.resize(out.size() - (std::size_t)padding);
    if (out.empty()) return false;
  }
  *bytes = out;
  return true;
}

namespace {

// One DER INTEGER holding a positive number of at most 32 bytes.
bool ParseDERInteger(const unsigned char*& at, const unsigned char* end,
                     std::string* value) {
  if (end - at < 3 || at[0] != 0x02) return false;
  const std::size_t length = at[1];
  at += 2;
  if (length < 1 || length > 33 || (std::size_t)(end - at) < length)
    return false;
  if (at[0] & 0x80) return false;
  if (length > 1 && at[0] == 0 && !(at[1] & 0x80)) return false;
  const unsigned char* digits = at;
  std::size_t count = length;
  if (digits[0] == 0) {
    ++digits;
    --count;
  }
  if (count > 32) return false;
  if (count == 0) return false;
  value->assign(32 - count, '\0');
  value->append(reinterpret_cast<const char*>(digits), count);
  at += length;
  return true;
}

void AppendDERInteger(std::string* out, const std::string& value) {
  std::size_t skip = 0;
  while (skip + 1 < value.size() && !value[skip]) ++skip;
  const bool pad = ((unsigned char)value[skip] & 0x80) != 0;
  out->push_back(0x02);
  out->push_back((char)(value.size() - skip + (pad ? 1 : 0)));
  if (pad) out->push_back('\0');
  out->append(value, skip, std::string::npos);
}

}  // namespace

bool ParseSignatureDER(const std::string& der, std::string* r, std::string* s) {
  const unsigned char* at = reinterpret_cast<const unsigned char*>(der.data());
  const unsigned char* end = at + der.size();
  // two INTEGERs of at most 35 bytes each, so the length is always one byte
  if (der.size() < 8 || der.size() > 72 || at[0] != 0x30 ||
      at[1] != der.size() - 2)
    return false;
  at += 2;
  std::string first, second;
  if (!ParseDERInteger(at, end, &first) || !ParseDERInteger(at, end, &second) ||
      at != end)
    return false;
  *r = first;
  *s = second;
  return true;
}

std::string EncodeSignatureDER(const std::string& r, const std::string& s) {
  std::string body;
  AppendDERInteger(&body, r);
  AppendDERInteger(&body, s);
  std::string out;
  out.push_back(0x30);
  out.push_back((char)body.size());
  return out + body;
}

// --- trust -------------------------------------------------------------------

bool TrustStore::isRevoked(const std::string& keyID) const {
  for (std::size_t i = 0; i < revokedKeyIDs.size(); ++i)
    if (revokedKeyIDs[i] == keyID) return true;
  return false;
}

const TrustStore& BuiltInTrustStore() {
  // Private halves live only in ChiaKey-Lexicon-V2's signing secret; the public
  // ones are also in that repo's keys/<key_id>.pub.
  static const TrustStore store = [] {
    TrustStore trust;
    PublicKey key;
    key.keyID = "2026a";
    key.pointHex =
        "0425979430ad55208a9c97b5a53fcc51582bec4de5469a3332d5f0a73e0284eb58"
        "2f6579b862b22849a7e3271a5f89bfc883cac1f330b882664339aada7d954e02";
    trust.keys.push_back(key);
    return trust;
  }();
  return store;
}

// --- platform verifier -------------------------------------------------------

#if defined(_WIN32)

bool PlatformVerifySignature(const std::string& point,
                             const std::string& digest, const std::string& r,
                             const std::string& s) {
  if (point.size() != 65 || point[0] != 0x04 || digest.size() != 32 ||
      r.size() != 32 || s.size() != 32)
    return false;

  BCRYPT_ALG_HANDLE algorithm = nullptr;
  if (BCryptOpenAlgorithmProvider(&algorithm, BCRYPT_ECDSA_P256_ALGORITHM,
                                  nullptr, 0) != 0)
    return false;

  std::string blob(sizeof(BCRYPT_ECCKEY_BLOB), '\0');
  BCRYPT_ECCKEY_BLOB header;
  header.dwMagic = BCRYPT_ECDSA_PUBLIC_P256_MAGIC;
  header.cbKey = 32;
  std::memcpy(&blob[0], &header, sizeof(header));
  blob.append(point, 1, 64);

  bool verified = false;
  BCRYPT_KEY_HANDLE key = nullptr;
  if (BCryptImportKeyPair(algorithm, nullptr, BCRYPT_ECCPUBLIC_BLOB, &key,
                          reinterpret_cast<PUCHAR>(&blob[0]),
                          (ULONG)blob.size(), 0) == 0) {
    // CNG takes the fixed-width r || s form, not DER
    std::string signature = r + s;
    std::string hash = digest;
    verified = BCryptVerifySignature(
                   key, nullptr, reinterpret_cast<PUCHAR>(&hash[0]),
                   (ULONG)hash.size(),
                   reinterpret_cast<PUCHAR>(&signature[0]),
                   (ULONG)signature.size(), 0) == 0;
    BCryptDestroyKey(key);
  }
  BCryptCloseAlgorithmProvider(algorithm, 0);
  return verified;
}

#elif defined(CHIAKEY_OPENSSL_VERIFIER)

bool PlatformVerifySignature(const std::string& point,
                             const std::string& digest, const std::string& r,
                             const std::string& s) {
  if (point.size() != 65 || point[0] != 0x04 || digest.size() != 32 ||
      r.size() != 32 || s.size() != 32)
    return false;

  // SubjectPublicKeyInfo for a P-256 key, so no curve API is needed
  static const unsigned char prefix[] = {
      0x30, 0x59, 0x30, 0x13, 0x06, 0x07, 0x2a, 0x86, 0x48, 0xce, 0x3d,
      0x02, 0x01, 0x06, 0x08, 0x2a, 0x86, 0x48, 0xce, 0x3d, 0x03, 0x01,
      0x07, 0x03, 0x42, 0x00};
  const std::string spki =
      std::string(reinterpret_cast<const char*>(prefix), sizeof(prefix)) +
      point;
  const unsigned char* cursor =
      reinterpret_cast<const unsigned char*>(spki.data());
  EVP_PKEY* key = d2i_PUBKEY(nullptr, &cursor, (long)spki.size());
  if (!key) {
    ERR_clear_error();
    return false;
  }

  const std::string der = EncodeSignatureDER(r, s);
  bool verified = false;
  EVP_PKEY_CTX* context = EVP_PKEY_CTX_new(key, nullptr);
  if (context && EVP_PKEY_verify_init(context) == 1)
    verified = EVP_PKEY_verify(
                   context, reinterpret_cast<const unsigned char*>(der.data()),
                   der.size(),
                   reinterpret_cast<const unsigned char*>(digest.data()),
                   digest.size()) == 1;
  EVP_PKEY_CTX_free(context);
  EVP_PKEY_free(key);
  // libcurl shares the error queue in the download tool
  ERR_clear_error();
  return verified;
}

#elif defined(__APPLE__)

bool PlatformVerifySignature(const std::string& point,
                             const std::string& digest, const std::string& r,
                             const std::string& s) {
  if (point.size() != 65 || point[0] != 0x04 || digest.size() != 32 ||
      r.size() != 32 || s.size() != 32)
    return false;

  const void* keys[] = {kSecAttrKeyType, kSecAttrKeyClass};
  const void* values[] = {kSecAttrKeyTypeECSECPrimeRandom,
                          kSecAttrKeyClassPublic};
  CFDictionaryRef attributes = CFDictionaryCreate(
      kCFAllocatorDefault, keys, values, 2, &kCFTypeDictionaryKeyCallBacks,
      &kCFTypeDictionaryValueCallBacks);
  CFDataRef pointData =
      CFDataCreate(kCFAllocatorDefault,
                   reinterpret_cast<const UInt8*>(point.data()),
                   (CFIndex)point.size());
  SecKeyRef key = SecKeyCreateWithData(pointData, attributes, nullptr);
  CFRelease(pointData);
  CFRelease(attributes);
  if (!key) return false;

  const std::string der = EncodeSignatureDER(r, s);
  CFDataRef digestData =
      CFDataCreate(kCFAllocatorDefault,
                   reinterpret_cast<const UInt8*>(digest.data()),
                   (CFIndex)digest.size());
  CFDataRef signatureData = CFDataCreate(
      kCFAllocatorDefault, reinterpret_cast<const UInt8*>(der.data()),
      (CFIndex)der.size());
  CFErrorRef failure = nullptr;
  const bool verified =
      SecKeyVerifySignature(key, kSecKeyAlgorithmECDSASignatureDigestX962SHA256,
                            digestData, signatureData, &failure);
  if (failure) CFRelease(failure);
  CFRelease(signatureData);
  CFRelease(digestData);
  CFRelease(key);
  return verified;
}

#else

// No verifier built in: every signature fails rather than pass unchecked.
bool PlatformVerifySignature(const std::string&, const std::string&,
                             const std::string&, const std::string&) {
  return false;
}

#endif

bool VerifyManifestSignature(const std::string& manifestBytes,
                             const std::string& signatureText,
                             const TrustStore& trust,
                             SignatureCheck check, std::string* keyID,
                             std::string* error) {
  if (manifestBytes.empty() || manifestBytes.size() > c_maxManifestSize)
    return Fail(error, "signature: bad manifest size");
  if (signatureText.empty() || signatureText.size() > c_maxSignatureSize)
    return Fail(error, "signature: bad signature size");

  std::string der, r, s;
  if (!DecodeBase64(signatureText, &der))
    return Fail(error, "signature: not base64");
  if (!ParseSignatureDER(der, &r, &s))
    return Fail(error, "signature: not a DER ECDSA signature");

  SHA256 hash;
  hash.update(manifestBytes.data(), manifestBytes.size());
  const std::string digest = hash.finish();

  if (!check) check = &PlatformVerifySignature;
  for (std::size_t i = 0; i < trust.keys.size(); ++i) {
    const PublicKey& key = trust.keys[i];
    if (trust.isRevoked(key.keyID)) continue;
    std::string point;
    if (!DecodeHex(key.pointHex, &point) || point.size() != 65 ||
        point[0] != 0x04)
      continue;
    if (check(point, digest, r, s)) {
      if (keyID) *keyID = key.keyID;
      return true;
    }
  }
  return Fail(error, "signature: no trusted key verifies this manifest");
}

}  // namespace LexiconV2
}  // namespace ChiaKey
