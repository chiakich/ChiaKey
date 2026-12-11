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

const char* const c_userAgent = "ChiaKey-LexiconV2";
const int c_maxRedirects = 5;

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
  WinHttpFetcher()
      : session_(WinHttpOpen(Widen(c_userAgent).c_str(),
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
    if (!session_) {
      *error = Failure("WinHttpOpen");
      return false;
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
      return false;
    }
    Handle connection(WinHttpConnect(session_, host, parts.nPort, 0));
    if (!connection) {
      *error = Failure("WinHttpConnect");
      return false;
    }
    Handle request(WinHttpOpenRequest(connection, L"GET", path.data(), nullptr,
                                      WINHTTP_NO_REFERER,
                                      WINHTTP_DEFAULT_ACCEPT_TYPES,
                                      WINHTTP_FLAG_SECURE));
    if (!request ||
        !WinHttpSendRequest(request, WINHTTP_NO_ADDITIONAL_HEADERS, 0,
                            WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
        !WinHttpReceiveResponse(request, nullptr)) {
      *error = Failure("request");
      return false;
    }
    DWORD status = 0, size = sizeof(status);
    if (!WinHttpQueryHeaders(
            request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
            WINHTTP_HEADER_NAME_BY_INDEX, &status, &size,
            WINHTTP_NO_HEADER_INDEX) ||
        status != 200) {
      *error = "HTTP " + std::to_string(status) + " for " + url;
      return false;
    }
    std::uint64_t received = 0;
    char buffer[64 * 1024];
    for (;;) {
      DWORD read = 0;
      if (!WinHttpReadData(request, buffer, sizeof(buffer), &read)) {
        *error = Failure("WinHttpReadData");
        return false;
      }
      if (read == 0) return true;
      received += read;
      if (received > maxBytes) {
        *error = "larger than expected: " + url;
        return false;
      }
      if (!sink(buffer, read)) {
        if (error->empty()) *error = "transfer stopped: " + url;
        return false;
      }
    }
  }

 private:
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
};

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
  CurlFetcher() { curl_global_init(CURL_GLOBAL_DEFAULT); }
  ~CurlFetcher() override { curl_global_cleanup(); }

  bool get(const std::string& url, std::uint64_t maxBytes, const Sink& sink,
           std::string* error) override {
    CURL* curl = curl_easy_init();
    if (!curl) {
      *error = "curl_easy_init failed";
      return false;
    }
    Transfer transfer = {&sink, maxBytes, 0, false};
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
    curl_easy_setopt(curl, CURLOPT_USERAGENT, c_userAgent);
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
    if (code == CURLE_OK && status == 200) return true;
    if (transfer.tooLarge)
      *error = "larger than expected: " + url;
    else if (error->empty())
      *error = std::string(message[0] ? message : curl_easy_strerror(code)) +
               ": " + url;
    return false;
  }
};

#endif

}  // namespace

std::unique_ptr<HttpFetcher> CreatePlatformFetcher() {
#ifdef _WIN32
  return std::unique_ptr<HttpFetcher>(new WinHttpFetcher);
#else
  return std::unique_ptr<HttpFetcher>(new CurlFetcher);
#endif
}

}  // namespace LexiconV2
}  // namespace ChiaKey
