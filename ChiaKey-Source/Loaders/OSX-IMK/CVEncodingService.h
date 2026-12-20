// [AUTO_HEADER]

#ifndef CVEncodingService_h
#define CVEncodingService_h

#if defined(__APPLE__)
#include <OpenVanilla/OpenVanilla.h>
#else
#include "OpenVanilla.h"
#endif

#include <Cocoa/Cocoa.h>
#include <CoreFoundation/CoreFoundation.h>

#include <vector>

namespace OpenVanilla {
using namespace std;

class CVEncodingService : public OVEncodingService {
 public:
  CVEncodingService();
  virtual ~CVEncodingService();
  virtual bool codepointSupportedByEncoding(const string&, const string&);
  virtual bool codepointSupportedBySystem(const string&);
  virtual bool codepointDrawableByAnyFont(const string&);
  virtual const vector<string> supportedEncodings();
  virtual bool isEncodingSupported(const string& encoding);

  virtual bool isEncodingConversionSupported(const string& fromEncoding,
                                             const string& toEncoding);
  virtual const pair<bool, string> convertEncoding(const string& fromEncoding,
                                                   const string& toEncoding,
                                                   const string& text);

 protected:
  // One bit per code point below 0x30000: a std::set of the unsupported ones
  // held about 166,000 nodes, 5 MB of the input method's heap.
  vector<bool> m_systemFontSupportedCharacters;
  // 0 unknown, 1 yes, -1 no; Plane 2 only
  vector<signed char> m_planeTwoDrawable;
  CTFontRef m_fallbackBase;
};

};  // namespace OpenVanilla

#endif