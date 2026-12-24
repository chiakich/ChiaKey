// What the macOS loader and ChiaKeyCore share in building the symbol table.
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

#include "ChiaKeyCore/CannedMessages.h"

using OpenVanilla::PVPlistValue;
using Strings = std::vector<std::string>;

static int failures = 0;
#define CHECK(condition) do { if (!(condition)) { \
  std::cerr << "FAIL " << __LINE__ << ": " << #condition << std::endl; \
  ++failures; } } while (0)

static void Add(PVPlistValue* list, const std::string& name,
                const std::string& notBefore, const std::string& notAfter) {
  PVPlistValue category(PVPlistValue::Dictionary);
  category.setKeyValue("Name", name);
  if (!notBefore.empty()) category.setKeyValue("NotBefore", notBefore);
  if (!notAfter.empty()) category.setKeyValue("NotAfter", notAfter);
  list->addArrayElement(&category);
}

static Strings Visited(PVPlistValue* root, const std::string& now) {
  Strings names;
  ChiaKey::ForEachCurrentCannedMessageCategory(
      root, now, [&](PVPlistValue* category) {
        names.push_back(category->type() == PVPlistValue::Dictionary
                            ? category->stringValueForKey("Name")
                            : "not a dictionary");
      });
  return names;
}

static Strings Lines(const std::string& text) {
  std::istringstream stream(text);
  return ChiaKey::ReadUserCannedMessageLines(stream);
}

int main() {
  const std::string now = "2026-12-24 12:00:00";
  PVPlistValue list(PVPlistValue::Array);
  Add(&list, "always", "", "");
  Add(&list, "started", "2026-12-24 11:59:59", "");
  Add(&list, "starts now", now, "");
  Add(&list, "not started", "2026-12-24 12:00:01", "");
  Add(&list, "ends now", "", now);
  Add(&list, "ended", "", "2026-12-24 11:59:59");
  Add(&list, "within", "2026-12-01 00:00:00", "2026-12-31 23:59:59");
  Add(&list, "", "", "");
  PVPlistValue text("text");
  list.addArrayElement(&text);

  PVPlistValue root(PVPlistValue::Dictionary);
  CHECK(Visited(&root, now).empty());
  root.setKeyValue("CannedMessages", "not a list");
  CHECK(Visited(&root, now).empty());
  root.setKeyValue("CannedMessages", &list);
  // unnamed and malformed entries are for the host to judge
  CHECK((Visited(&root, now) == Strings{"always", "started", "starts now", "ends now",
                                        "within", "", "not a dictionary"}));
  CHECK(Visited(nullptr, now).empty());

  CHECK(Lines("").empty());
  CHECK(Lines("instructions").empty());
  CHECK(Lines("instructions\n").empty());
  CHECK((Lines("instructions\none\n\n two \nlast") == Strings{"one", " two ", "last"}));
  CHECK((Lines("\none\n") == Strings{"one"}));
  CHECK((Lines("instructions\r\none\r\n\r\n") == Strings{"one\r", "\r"}));
  std::istringstream unreadable("instructions\none\n");
  unreadable.setstate(std::ios::failbit);
  CHECK(ChiaKey::ReadUserCannedMessageLines(unreadable).empty());

  if (failures) return 1;
  std::cout << "Canned message tests passed." << std::endl;
  return 0;
}
