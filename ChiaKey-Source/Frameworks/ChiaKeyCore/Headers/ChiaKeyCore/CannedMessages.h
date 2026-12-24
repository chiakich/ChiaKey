//
// CannedMessages.h
//
// What the macOS loader and ChiaKeyCore share in building the symbol table:
// which categories are current and what UserCannedMessages.txt holds. Each host
// turns those into its own form and decides what to do with malformed or empty
// ones. Header-only because the macOS app does not compile ChiaKeyCore.cpp.
//

#ifndef ChiaKeyCore_CannedMessages_h
#define ChiaKeyCore_CannedMessages_h

#include <cstddef>
#include <istream>
#include <string>
#include <vector>

// PVPlistValue.h needs OpenVanilla.h before it
#if defined(__APPLE__)
#include <OpenVanilla/OpenVanilla.h>
#include <PlainVanilla/PVPlistValue.h>
#else
#include "OpenVanilla.h"
#include "PVPlistValue.h"
#endif

namespace ChiaKey {

// Calls visit(PVPlistValue*) for each CannedMessages entry of root that now is
// not outside of; root keeps ownership. An entry may be of any plist type.
template <typename Visitor>
void ForEachCurrentCannedMessageCategory(OpenVanilla::PVPlistValue* root,
                                         const std::string& now,
                                         Visitor visit) {
  OpenVanilla::PVPlistValue* list =
      root ? root->valueForKey("CannedMessages") : nullptr;
  if (!list) return;
  for (std::size_t index = 0; index < list->arraySize(); ++index) {
    OpenVanilla::PVPlistValue* category = list->arrayElementAtIndex(index);
    if (!category) continue;
    const std::string notBefore = category->stringValueForKey("NotBefore");
    if (!notBefore.empty() && now < notBefore) continue;
    const std::string notAfter = category->stringValueForKey("NotAfter");
    if (!notAfter.empty() && now > notAfter) continue;
    visit(category);
  }
}

// The lines of UserCannedMessages.txt that are not empty, without the first,
// which holds the instructions. A CRLF file's lines keep their '\r'.
inline std::vector<std::string> ReadUserCannedMessageLines(
    std::istream& stream) {
  std::vector<std::string> lines;
  std::string line;
  std::getline(stream, line);
  while (std::getline(stream, line)) {
    if (!line.empty()) lines.push_back(line);
  }
  return lines;
}

}  // namespace ChiaKey

#endif
