//
// OVOFFullWidthCharacter.cpp
//
// Copyright (c) 2004-2010 The OpenVanilla Project (http://openvanilla.org)
// All rights reserved.
//
// Permission is hereby granted, free of charge, to any person
// obtaining a copy of this software and associated documentation
// files (the "Software"), to deal in the Software without
// restriction, including without limitation the rights to use,
// copy, modify, merge, publish, distribute, sublicense, and/or sell
// copies of the Software, and to permit persons to whom the
// Software is furnished to do so, subject to the following
// conditions:
//
// The above copyright notice and this permission notice shall be
// included in all copies or substantial portions of the Software.
//
// THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND,
// EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES
// OF MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND
// NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT
// HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY,
// WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING
// FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR
// OTHER DEALINGS IN THE SOFTWARE.
//

#include "OVOFFullWidthCharacter.h"

#include "FullWidthText.h"

namespace OpenVanilla {

const string OVOFFullWidthCharacterContext::filterText(
    const string& inputText, OVLoaderService* loaderService) {
  return OVUTF8::FromUTF16(
      ChiaKey::ToFullWidth(OVUTF16::FromUTF8(inputText)));
}

// Works per character, so it keeps the words apart for later filters.
const vector<string> OVOFFullWidthCharacterContext::filterTextSegments(
    const vector<string>& segments, OVLoaderService* loaderService) {
  vector<string> output;
  for (size_t index = 0; index < segments.size(); ++index) {
    output.push_back(filterText(segments[index], loaderService));
  }
  return output;
}

const string OVOFFullWidthCharacter::identifier() const {
  return OVOFFULLWIDTHCHARACTER_IDENTIFIER;
}

};  // namespace OpenVanilla