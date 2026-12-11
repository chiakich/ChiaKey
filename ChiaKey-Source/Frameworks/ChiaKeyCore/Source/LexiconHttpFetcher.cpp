//
// LexiconHttpFetcher.cpp
//
// CreatePlatformFetcher(): WinHTTP on Windows, the system libcurl elsewhere.
// Kept out of chiakey_core so the engine never links a network library.
//

#include "ChiaKeyCore/LexiconDownload.h"

#ifdef _WIN32
#include <windows.h>
#include <winhttp.h>

#include <vector>
#else
#include <curl/curl.h>
#endif

#ifdef __APPLE__
#include <CFNetwork/CFNetwork.h>
#include <CoreFoundation/CoreFoundation.h>
#endif

namespace ChiaKey {
namespace LexiconV2 {

namespace {

const int c_maxRedirects = 5;

// Validator values go back out as header values; anything else is dropped.
bool IsHeaderSafe(const std::string& value) {
  if (value.size() > 1024) return false;
  for (char c : value)
    if ((unsigned char)c < 0x20 || (unsigned char)c > 0x7e) return false;
  return true;
}

// A validator that could not be sent back is no validator.
Validators Sendable(const Validators& validators) {
  Validators sendable;
  if (IsHeaderSafe(validators.etag)) sendable.etag = validators.etag;
  if (IsHeaderSafe(validators.lastModified))
    sendable.lastModified = validators.lastModified;
  return sendable;
}

std::string Trimmed(const std::string& text) {
  const std::size_t begin = text.find_first_not_of(" \t\r\n");
  if (begin == std::string::npos) return std::string();
  const std::size_t end = text.find_last_not_of(" \t\r\n");
  return text.substr(begin, end - begin + 1);
}

#ifdef _WIN32

std::wstring Widen(const std::string& text) {
  if (text.empty()) return std::wstring();
  const int length = MultiByteToWideChar(CP_UTF8, 0, text.data(),
                                         (int)text.size(), nullptr, 0);
  std::wstring wide(length, L'\0');
  MultiByteToWideChar(CP_UTF8, 0, text.data(), (int)text.size(), &wide[0],
                      length);
  return wide;
}

// Header values only; anything outside ASCII makes the value unusable.
std::string Narrow(const wchar_t* text) {
  std::string narrow;
  for (; *text; ++text) {
    if (*text >= 0x80) return std::string();
    narrow += (char)*text;
  }
  return narrow;
}

std::string Failure(const char* step) {
  return std::string(step) + " failed (" + std::to_string(GetLastError()) + ")";
}

class Handle {
 public:
  explicit Handle(HINTERNET handle = nullptr) : handle_(handle) {}
  ~Handle() {
    if (handle_) WinHttpCloseHandle(handle_);
  }
  Handle(const Handle&) = delete;
  Handle& operator=(const Handle&) = delete;
  operator HINTERNET() const { return handle_; }

 private:
  HINTERNET handle_;
};

class WinHttpFetcher : public HttpFetcher {
 public:
  explicit WinHttpFetcher(const std::string& userAgent)
      : session_(WinHttpOpen(Widen(userAgent).c_str(),
                             WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                             WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS,
                             0)) {
    if (session_) {
      // GitHub release assets redirect to another https host.
      DWORD policy = WINHTTP_OPTION_REDIRECT_POLICY_DISALLOW_HTTPS_TO_HTTP;
      WinHttpSetOption(session_, WINHTTP_OPTION_REDIRECT_POLICY, &policy,
                       sizeof(policy));
      DWORD redirects = c_maxRedirects;
      WinHttpSetOption(session_, WINHTTP_OPTION_MAX_HTTP_AUTOMATIC_REDIRECTS,
                       &redirects, sizeof(redirects));
      WinHttpSetTimeouts(session_, 30000, 30000, 30000, 60000);
    }
  }

  bool get(const std::string& url, std::uint64_t maxBytes, const Sink& sink,
           std::string* error) override {
    return perform(url, maxBytes, sink, nullptr, nullptr, error) ==
           FetchStatus::Fetched;
  }

  FetchStatus getIfChanged(const std::string& url, std::uint64_t maxBytes,
                           const Sink& sink, const Validators& sent,
                           Validators* received, std::string* error) override {
    *received = Validators();
    return perform(url, maxBytes, sink, &sent, received, error);
  }

 private:
  static std::string Header(HINTERNET request, DWORD query) {
    wchar_t value[1024] = {};
    DWORD size = sizeof(value);
    if (!WinHttpQueryHeaders(request, query, WINHTTP_HEADER_NAME_BY_INDEX,
                             value, &size, WINHTTP_NO_HEADER_INDEX))
      return std::string();
    return Trimmed(Narrow(value));
  }

  FetchStatus perform(const std::string& url, std::uint64_t maxBytes,
                      const Sink& sink, const Validators* sent,
                      Validators* received, std::string* error) {
    const FetchStatus failed = FetchStatus::Failed;
    if (!session_) {
      *error = Failure("WinHttpOpen");
      return failed;
    }
    const std::wstring wide = Widen(url);
    URL_COMPONENTS parts = {};
    parts.dwStructSize = sizeof(parts);
    wchar_t host[256] = {};
    std::vector<wchar_t> path(wide.size() + 1);
    parts.lpszHostName = host;
    parts.dwHostNameLength = 256;
    parts.lpszUrlPath = path.data();
    parts.dwUrlPathLength = (DWORD)path.size();
    if (!WinHttpCrackUrl(wide.c_str(), 0, 0, &parts) ||
        parts.nScheme != INTERNET_SCHEME_HTTPS) {
      *error = "not an https URL: " + url;
      return failed;
    }
    Handle connection(WinHttpConnect(session_, host, parts.nPort, 0));
    if (!connection) {
      *error = Failure("WinHttpConnect");
      return failed;
    }
    Handle request(WinHttpOpenRequest(connection, L"GET", path.data(), nullptr,
                                      WINHTTP_NO_REFERER,
                                      WINHTTP_DEFAULT_ACCEPT_TYPES,
                                      WINHTTP_FLAG_SECURE));
    const Validators conditional = sent ? Sendable(*sent) : Validators();
    std::string conditions;
    if (!conditional.etag.empty())
      conditions += "If-None-Match: " + conditional.etag + "\r\n";
    if (!conditional.lastModified.empty())
      conditions += "If-Modified-Since: " + conditional.lastModified + "\r\n";
    const std::wstring headers = Widen(conditions);
    if (!request ||
        !WinHttpSendRequest(request,
                            headers.empty() ? WINHTTP_NO_ADDITIONAL_HEADERS
                                            : headers.c_str(),
                            headers.empty() ? 0 : (DWORD)-1L,
                            WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
        !WinHttpReceiveResponse(request, nullptr)) {
      *error = Failure("request");
      return failed;
    }
    DWORD status = 0, size = sizeof(status);
    if (!WinHttpQueryHeaders(
            request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
            WINHTTP_HEADER_NAME_BY_INDEX, &status, &size,
            WINHTTP_NO_HEADER_INDEX)) {
      *error = Failure("WinHttpQueryHeaders");
      return failed;
    }
    if (status == 304 && !conditional.empty()) return FetchStatus::NotModified;
    if (status != 200) {
      *error = "HTTP " + std::to_string(status) + " for " + url;
      return failed;
    }
    if (received) {
      received->etag = Header(request, WINHTTP_QUERY_ETAG);
      received->lastModified = Header(request, WINHTTP_QUERY_LAST_MODIFIED);
      *received = Sendable(*received);
    }
    std::uint64_t total = 0;
    char buffer[64 * 1024];
    for (;;) {
      DWORD read = 0;
      if (!WinHttpReadData(request, buffer, sizeof(buffer), &read)) {
        *error = Failure("WinHttpReadData");
        return failed;
      }
      if (read == 0) return FetchStatus::Fetched;
      total += read;
      if (total > maxBytes) {
        *error = "larger than expected: " + url;
        return failed;
      }
      if (!sink(buffer, read)) {
        if (error->empty()) *error = "transfer stopped: " + url;
        return failed;
      }
    }
  }

  Handle session_;
};

#else

#ifdef __APPLE__
// curl reads only the proxy environment variables; the V1 updater (URLSession)
// follows System Settings, so take its https proxy from there. PAC is not
// covered.
std::string SystemHTTPSProxy() {
  std::string proxy;
  CFDictionaryRef settings = CFNetworkCopySystemProxySettings();
  if (!settings) return proxy;
  int enabled = 0, port = 0;
  CFNumberRef number =
      (CFNumberRef)CFDictionaryGetValue(settings, kCFNetworkProxiesHTTPSEnable);
  CFStringRef host =
      (CFStringRef)CFDictionaryGetValue(settings, kCFNetworkProxiesHTTPSProxy);
  CFNumberRef portNumber =
      (CFNumberRef)CFDictionaryGetValue(settings, kCFNetworkProxiesHTTPSPort);
  char hostName[256] = {};
  if (number && CFGetTypeID(number) == CFNumberGetTypeID() &&
      CFNumberGetValue(number, kCFNumberIntType, &enabled) && enabled && host &&
      CFGetTypeID(host) == CFStringGetTypeID() &&
      CFStringGetCString(host, hostName, sizeof(hostName),
                         kCFStringEncodingUTF8) &&
      hostName[0]) {
    proxy = hostName;
    if (portNumber && CFGetTypeID(portNumber) == CFNumberGetTypeID() &&
        CFNumberGetValue(portNumber, kCFNumberIntType, &port) && port > 0)
      proxy += ":" + std::to_string(port);
  }
  CFRelease(settings);
  return proxy;
}
#endif

struct Transfer {
  const HttpFetcher::Sink* sink;
  std::uint64_t maxBytes;
  std::uint64_t received;
  bool tooLarge;
  Validators validators;
};

// Called per header line of every response, redirects included: a status line
// starts the final response's headers afresh.
size_t ReceiveHeader(char* data, size_t size, size_t count, void* context) {
  Transfer* transfer = static_cast<Transfer*>(context);
  const std::string line(data, size * count);
  if (line.compare(0, 5, "HTTP/") == 0) {
    transfer->validators = Validators();
    return size * count;
  }
  const std::size_t colon = line.find(':');
  if (colon == std::string::npos) return size * count;
  std::string name = line.substr(0, colon);
  for (char& c : name)
    if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
  if (name == "etag")
    transfer->validators.etag = Trimmed(line.substr(colon + 1));
  else if (name == "last-modified")
    transfer->validators.lastModified = Trimmed(line.substr(colon + 1));
  return size * count;
}

size_t Receive(char* data, size_t size, size_t count, void* context) {
  Transfer* transfer = static_cast<Transfer*>(context);
  const size_t length = size * count;
  transfer->received += length;
  if (transfer->received > transfer->maxBytes) {
    transfer->tooLarge = true;
    return 0;
  }
  return (*transfer->sink)(data, length) ? length : 0;
}

class CurlFetcher : public HttpFetcher {
 public:
  explicit CurlFetcher(const std::string& userAgent) : userAgent_(userAgent) {
    curl_global_init(CURL_GLOBAL_DEFAULT);
  }
  ~CurlFetcher() override { curl_global_cleanup(); }

  bool get(const std::string& url, std::uint64_t maxBytes, const Sink& sink,
           std::string* error) override {
    return perform(url, maxBytes, sink, nullptr, nullptr, error) ==
           FetchStatus::Fetched;
  }

  FetchStatus getIfChanged(const std::string& url, std::uint64_t maxBytes,
                           const Sink& sink, const Validators& sent,
                           Validators* received, std::string* error) override {
    *received = Validators();
    return perform(url, maxBytes, sink, &sent, received, error);
  }

 private:
  std::string userAgent_;

  FetchStatus perform(const std::string& url, std::uint64_t maxBytes,
                      const Sink& sink, const Validators* sent,
                      Validators* received, std::string* error) {
    CURL* curl = curl_easy_init();
    if (!curl) {
      *error = "curl_easy_init failed";
      return FetchStatus::Failed;
    }
    Transfer transfer = {&sink, maxBytes, 0, false, Validators()};
    const Validators conditional = sent ? Sendable(*sent) : Validators();
    struct curl_slist* headers = nullptr;
    if (!conditional.etag.empty())
      headers = curl_slist_append(
          headers, ("If-None-Match: " + conditional.etag).c_str());
    if (!conditional.lastModified.empty())
      headers = curl_slist_append(
          headers, ("If-Modified-Since: " + conditional.lastModified).c_str());
    char message[CURL_ERROR_SIZE] = {};
    curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
#if defined(__clang__) || defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wdeprecated-declarations"
#endif
    // The _STR forms need curl 7.85; macOS 12 ships an older one.
    curl_easy_setopt(curl, CURLOPT_PROTOCOLS, (long)CURLPROTO_HTTPS);
    curl_easy_setopt(curl, CURLOPT_REDIR_PROTOCOLS, (long)CURLPROTO_HTTPS);
#if defined(__clang__) || defined(__GNUC__)
#pragma GCC diagnostic pop
#endif
    curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(curl, CURLOPT_MAXREDIRS, (long)c_maxRedirects);
    curl_easy_setopt(curl, CURLOPT_FAILONERROR, 1L);
    curl_easy_setopt(curl, CURLOPT_USERAGENT, userAgent_.c_str());
    if (headers) curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
    curl_easy_setopt(curl, CURLOPT_HEADERFUNCTION, &ReceiveHeader);
    curl_easy_setopt(curl, CURLOPT_HEADERDATA, &transfer);
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 30L);
    // a stalled transfer rather than a slow one
    curl_easy_setopt(curl, CURLOPT_LOW_SPEED_LIMIT, 1024L);
    curl_easy_setopt(curl, CURLOPT_LOW_SPEED_TIME, 60L);
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(curl, CURLOPT_ERRORBUFFER, message);
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, &Receive);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &transfer);
#ifdef __APPLE__
    const std::string proxy = SystemHTTPSProxy();
    if (!proxy.empty()) curl_easy_setopt(curl, CURLOPT_PROXY, proxy.c_str());
#endif
    const CURLcode code = curl_easy_perform(curl);
    long status = 0;
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &status);
    curl_easy_cleanup(curl);
    curl_slist_free_all(headers);
    if (code == CURLE_OK && status == 304 && !conditional.empty())
      return FetchStatus::NotModified;
    if (code == CURLE_OK && status == 200) {
      if (received) *received = Sendable(transfer.validators);
      return FetchStatus::Fetched;
    }
    if (transfer.tooLarge)
      *error = "larger than expected: " + url;
    else if (code == CURLE_OK)
      *error = "HTTP " + std::to_string(status) + " for " + url;
    else if (error->empty())
      *error = std::string(message[0] ? message : curl_easy_strerror(code)) +
               ": " + url;
    return FetchStatus::Failed;
  }
};

#endif

}  // namespace

std::unique_ptr<HttpFetcher> CreatePlatformFetcher(
    const std::string& userAgent) {
#ifdef _WIN32
  return std::unique_ptr<HttpFetcher>(new WinHttpFetcher(userAgent));
#else
  return std::unique_ptr<HttpFetcher>(new CurlFetcher(userAgent));
#endif
}

}  // namespace LexiconV2
}  // namespace ChiaKey
