#pragma once

#include <string>

namespace ChiaKey {

// Shared by the macOS output filter and the Windows front end.
inline std::wstring ToFullWidth(std::wstring text) {
  for (wchar_t& character : text) {
    if (character == 0x20) {
      character = 0x3000;
    } else if (character >= 0x21 && character <= 0x7e) {
      character = static_cast<wchar_t>(character + 0xfee0);
    }
  }
  return text;
}

}  // namespace ChiaKey
