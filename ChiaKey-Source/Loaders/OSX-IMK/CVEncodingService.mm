// [AUTO_HEADER]

#include "CVEncodingService.h"

namespace OpenVanilla {

static const UTF32Char kCheckedCodepoints = 0x30000;

// a font installed or removed since may change the answer
static void CVPlaneTwoFontsChanged(CFNotificationCenterRef, void* observer,
                                   CFNotificationName, const void*,
                                   CFDictionaryRef) {
  vector<signed char>& known = *static_cast<vector<signed char>*>(observer);
  fill(known.begin(), known.end(), 0);
}

CVEncodingService::CVEncodingService()
    : m_systemFontSupportedCharacters(kCheckedCodepoints, false),
      m_planeTwoDrawable(0x10000, 0),
      m_fallbackBase(CTFontCreateWithName(CFSTR("PingFangTC-Regular"), 13, NULL)) {
  NSFont* font = [NSFont fontWithName:@"STHeiti" size:[NSFont systemFontSize]];
  if (!font) {
    font = [NSFont fontWithName:@"AppleGothic" size:[NSFont systemFontSize]];
  }

  if (!font) {
    font = [NSFont systemFontOfSize:[NSFont systemFontSize]];
  }

  NSCharacterSet* charset = [font coveredCharacterSet];
  for (UTF32Char c = 0; c < kCheckedCodepoints; c++) {
    if (CFCharacterSetIsLongCharacterMember((CFCharacterSetRef)charset, c))
      m_systemFontSupportedCharacters[c] = true;
  }

  // NSLog(@"Of %d UTF-32 chars, the number of unsupported chars is %d",
  // 0x2ffff, m_systemFontUnsupportedCharacters.size());

  // Font Book installs post on the distributed center, in-process ones locally
  CFNotificationCenterRef centers[] = {CFNotificationCenterGetLocalCenter(),
                                       CFNotificationCenterGetDistributedCenter()};
  for (CFNotificationCenterRef center : centers)
    CFNotificationCenterAddObserver(
        center, &m_planeTwoDrawable, CVPlaneTwoFontsChanged,
        kCTFontManagerRegisteredFontsChangedNotification, NULL,
        CFNotificationSuspensionBehaviorDeliverImmediately);
}

CVEncodingService::~CVEncodingService() {
  CFNotificationCenterRemoveEveryObserver(CFNotificationCenterGetLocalCenter(),
                                          &m_planeTwoDrawable);
  CFNotificationCenterRemoveEveryObserver(
      CFNotificationCenterGetDistributedCenter(), &m_planeTwoDrawable);
  if (m_fallbackBase) CFRelease(m_fallbackBase);
}

bool CVEncodingService::codepointDrawableByAnyFont(const string& codepoint) {
  UTF32Char u32 =
      (UTF32Char)OVUTF8Helper::CodePointFromSingleUTF8String(codepoint);
  if (u32 < 0x20000 || u32 >= 0x30000) return codepointSupportedBySystem(codepoint);
  signed char& known = m_planeTwoDrawable[u32 - 0x20000];
  if (!known) {
    NSString* text = [NSString stringWithUTF8String:codepoint.c_str()];
    CTFontRef font =
        m_fallbackBase ? CTFontCreateForString(m_fallbackBase, (CFStringRef)text,
                                               CFRangeMake(0, [text length]))
                       : NULL;
    CFStringRef name = font ? CTFontCopyPostScriptName(font) : NULL;
    // with no font for it, fallback lands on LastResort, which draws a box
    known = (name && !CFEqual(name, CFSTR("LastResort"))) ? 1 : -1;
    if (name) CFRelease(name);
    if (font) CFRelease(font);
  }
  return known > 0;
}

bool CVEncodingService::codepointSupportedByEncoding(const string& codepoint,
                                                     const string& encoding) {
  if (encoding == "BIG-5") {
    NSString* nstr = [NSString stringWithUTF8String:codepoint.c_str()];
    return [nstr
        canBeConvertedToEncoding:CFStringConvertEncodingToNSStringEncoding(
                                     kCFStringEncodingBig5_HKSCS_1999)];
  } else if (encoding == "UTF-8") {
    return true;
  }

  return codepointSupportedBySystem(codepoint);
}

bool CVEncodingService::codepointSupportedBySystem(const string& codepoint) {
  UTF32Char u32 =
      (UTF32Char)OVUTF8Helper::CodePointFromSingleUTF8String(codepoint);
  if (u32 < kCheckedCodepoints && !m_systemFontSupportedCharacters[u32])
    return false;

  // filter out many private-use sections; they are definitely not supported!
  if (u32 >= 0xe000 && u32 < 0xf900) return false;

  if (u32 >= 0xfff0 && u32 < 0x10000) return false;

  if (u32 > 0x2ffff) return false;

  return true;
}

const vector<string> CVEncodingService::supportedEncodings() {
  vector<string> results;
  results.push_back("UTF-8");
  results.push_back("BIG-5");
  return results;
}

bool CVEncodingService::isEncodingSupported(const string& encoding) {
  if (encoding == "BIG-5" || encoding == "UTF-8") return true;

  return false;
}

bool CVEncodingService::isEncodingConversionSupported(
    const string& fromEncoding, const string& toEncoding) {
  if (fromEncoding == "UTF-8" && toEncoding == "BIG-5") return true;

  return false;
}

const pair<bool, string> CVEncodingService::convertEncoding(
    const string& fromEncoding, const string& toEncoding, const string& text) {
  if (fromEncoding == "UTF-8" && toEncoding == "BIG-5") {
    NSString* nstr = [NSString stringWithUTF8String:text.c_str()];
    NSData* data =
        [nstr dataUsingEncoding:CFStringConvertEncodingToNSStringEncoding(
                                    kCFStringEncodingBig5_HKSCS_1999)
            allowLossyConversion:NO];

    if (data) {
      return pair<bool, string>(true,
                                string((char*)[data bytes], 0, [data length]));
    }
  }

  return pair<bool, string>(false, string());
}

};
