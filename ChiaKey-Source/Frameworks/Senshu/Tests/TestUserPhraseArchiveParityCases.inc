// What each implementation does with each file; included by
// TestUserPhraseArchiveParity.mm.

static void TestImports() {
  const string header = "MJSR version 1.0.0\n";
  const string one = "測試\tㄘㄜˋ,ㄕˋ\t-3.0\t0.5\n";
  Expect("plain", header + one,
         "ok / 測試|2|-3.0|0.5 / kept");
  Expect("two-fields", header + "測試 ㄘㄜˋ,ㄕˋ\n",
         "ok /  / kept",
         "ok / 測試|2|-1.0|0.0 / kept",
         "ok / 測試|2|-1.0|0.0 / kept");
  Expect("three-fields", header + "測試 ㄘㄜˋ,ㄕˋ -3.0\n",
         "ok /  / kept",
         "ok / 測試|2|-3.0|0.0 / kept",
         "ok / 測試|2|-3.0|0.0 / kept");
  Expect("comments", header + "# note\n#note\n#\n\n" + one,
         "ok / 測試|2|-3.0|0.5 / kept");
  Expect("hash-phrase", header + "#試\tㄅ,ㄕˋ\t-3.0\t0.0\n",
         "ok / #試|2|-3.0|0.0 / kept",
         "ok /  / kept",
         "ok /  / kept");
  Expect("hash-alone", header + "#\tㄅ\t-3.0\t0.0\n",
         "ok / #|1|-3.0|0.0 / kept",
         "ok /  / kept",
         "ok /  / kept");
  Expect("disabled-line", header + "#" + one,
         "ok /  / kept");
  Expect("old-weights", header + "測試\tㄘㄜˋ,ㄕˋ\t0.001\t0.0\n",
         "ok / 測試|2|0.001|0.0 / kept",
         "ok / 測試|2|-1.0|0.0 / kept",
         "ok / 測試|2|-1.0|0.0 / kept");
  Expect("duplicate", header + one + one,
         "ok / 測試|2|-3.0|0.5 / kept");
  Expect("bad-reading", header + "測試\tㄘㄜˋ\t-3.0\t0.0\n測試\tabc\t-3.0\t0.0\n",
         "ok /  / kept");
  Expect("crlf", Replace(header + one, "\n", "\r\n"),
         "ok / 測試|2|-3.0|0.5\r / kept",
         "ok / 測試|2|-3.0|0.5 / kept",
         "ok / 測試|2|-3.0|0.5 / kept");
  Expect("cr", Replace(header + one, "\n", "\r"),
         "ok /  / kept",
         "ok / 測試|2|-3.0|0.5 / kept",
         "ok /  / kept");
  Expect("wide-space", header + "測試　ㄘㄜˋ,ㄕˋ　-3.0　0.5\n",
         "ok /  / kept",
         "ok / 測試|2|-3.0|0.5 / kept",
         "ok /  / kept");
  Expect("space-in-phrase", header + "測 試\tㄘㄜˋ,ㄅ,ㄕˋ\t-3.0\t0.0\n",
         "ok /  / kept");
  Expect("wide-space-in-phrase", header + "測　試\tㄘㄜˋ,ㄅ,ㄕˋ\t-3.0\t0.0\n",
         "ok / 測　試|3|-3.0|0.0 / kept",
         "ok /  / kept",
         "ok / 測　試|3|-3.0|0.0 / kept");
  Expect("variation-selector", header + "測\U000E0100試\tㄘㄜˋ,ㄕˋ\t-3.0\t0.0\n",
         "ok /  / kept",
         "ok / 測󠄀試|2|-3.0|0.0 / kept",
         "ok /  / kept");
  Expect("variation-selector-read", header + "測\U000E0100試\tㄘㄜˋ,ㄅ,ㄕˋ\t-3.0\t0.0\n",
         "ok / 測󠄀試|3|-3.0|0.0 / kept",
         "ok /  / kept",
         "ok / 測󠄀試|3|-3.0|0.0 / kept");
  Expect("bom", "\xEF\xBB\xBF" + header + one,
         "ok / 測試|2|-3.0|0.5 / kept");
  Expect("lowercase-header", "mjsr version 1.0.0\n" + one,
         "ok / 測試|2|-3.0|0.5 / kept",
         "false /  / kept",
         "false /  / kept");
  Expect("no-header", "nothing\n" + one,
         "false /  / kept");
  Expect("empty", "",
         "false /  / kept");
  Expect("invalid-utf8-line", header + "\xB4\xFA\xB8\xD5\tㄘㄜˋ,ㄕˋ\t-3.0\t0.0\n" + one,
         "ok / 測試|2|-3.0|0.5 / kept",
         "false /  / kept",
         "ok / 測試|2|-3.0|0.5 / kept");
  Expect("invalid-utf8-only", header + "\xB4\xFA\xB8\xD5\t\xB4\xFA\n",
         "ok /  / kept",
         "false /  / kept",
         "ok /  / kept");
  Expect("no-final-newline", header + one.substr(0, one.size() - 1),
         "ok / 測試|2|-3.0|0.5 / kept");
  Expect("block", header + one + Block(kBigramBlock),
         "ok / 測試|2|-3.0|0.5 / imported");
  Expect("block-crlf", Replace(header + one + Block(kBigramBlock), "\n", "\r\n"),
         "ok / 測試|2|-3.0|0.5\r / kept",
         "ok / 測試|2|-3.0|0.5 / imported",
         "ok / 測試|2|-3.0|0.5 / imported");
  Expect("block-bad-schema", header + one + Block("CREATE TABLE user_bigram_cache (qstring);INSERT INTO user_bigram_cache VALUES ('x')"),
         "false / 測試|2|-3.0|0.5 / kept",
         "ok, learning lost / 測試|2|-3.0|0.5 / kept",
         "ok, learning lost / 測試|2|-3.0|0.5 / kept");
  Expect("block-garbage", header + one + "<database>\nzz00\n</database>\n",
         "ok / 測試|2|-3.0|0.5 / kept");
  Expect("block-odd-digit", header + one + Replace(Block(kBigramBlock), "\n</database>", "0\n</database>"),
         "ok / 測試|2|-3.0|0.5 / kept",
         "ok / 測試|2|-3.0|0.5 / imported",
         "ok / 測試|2|-3.0|0.5 / imported");
  Expect("block-truncated", header + one + Block(kBigramBlock).substr(0, 9000),
         "ok / 測試|2|-3.0|0.5 / NULL");
  const string block = Block(kBigramBlock);
  Expect("block-missing-line", header + one + block.substr(0, 71) + block.substr(132),
         "false / 測試|2|-3.0|0.5 / kept",
         "ok, learning lost / 測試|2|-3.0|0.5 / kept",
         "ok, learning lost / 測試|2|-3.0|0.5 / kept");
  ExpectPath("missing", g_root + "/absent",
         "false /  / kept",
         "false /  / kept",
         "false /  / kept");
  ExpectPath("directory", g_root,
         "false /  / kept",
         "false /  / kept",
         "false /  / kept");
}

static const char* const kExpectedExport[] = {
    "MJSR version 1.0.0\n"
    "測試	ㄘㄜˋ,ㄕˋ	-3.0	0.5\n"
    "側室	ㄘㄜˋ,ㄕˋ	-1.0	0.0\n"
    "#測試	ㄅ,ㄘㄜˋ,ㄕˋ	-1.5	0.0\n"
    "測 試	ㄅ,ㄘㄜˋ,ㄕˋ	-1.5	0.0\n"
    "測　試	ㄅ,ㄘㄜˋ,ㄕˋ	-1.5	0.0\n"
    "測󠄀試	ㄘㄜˋ,ㄕˋ	-1.5	0.0\n"
    "\n"
    "# What follows is the \"Automatic Learning\" database, do not remove this\n",

    "MJSR version 1.0.0\n"
    "測試	ㄘㄜˋ,ㄕˋ	-3.0	0.5\n"
    "側室	ㄘㄜˋ,ㄕˋ	-1.0	0.0\n"
    "無音		-3.0	0.0\n"
    "#測試	ㄅ,ㄘㄜˋ,ㄕˋ	-1.5	0.0\n"
    "測 試	ㄅ,ㄘㄜˋ,ㄕˋ	-1.5	0.0\n"
    "測　試	ㄅ,ㄘㄜˋ,ㄕˋ	-1.5	0.0\n"
    "測󠄀試	ㄘㄜˋ,ㄕˋ	-1.5	0.0\n"
    "\n"
    "# What follows is the \"Automatic Learning\" database, do not remove this\n",

    "MJSR version 1.0.0\n"
    "測試	ㄘㄜˋ,ㄕˋ	-3.0	0.5\n"
    "側室	ㄘㄜˋ,ㄕˋ	-1.0	0.0\n"
    "無音		-3.0	0.0\n"
    "#測試	ㄅ,ㄘㄜˋ,ㄕˋ	-1.5	0.0\n"
    "測 試	ㄅ,ㄘㄜˋ,ㄕˋ	-1.5	0.0\n"
    "測　試	ㄅ,ㄘㄜˋ,ㄕˋ	-1.5	0.0\n"
    "測󠄀試	ㄘㄜˋ,ㄕˋ	-1.5	0.0\n"
    "\n"
    "# What follows is the \"Automatic Learning\" database, do not remove this\n"};
static const char* const kExpectedCrossImport[] = {
    "測試;側室;#測試;測　試",
    "測試;側室;測󠄀試",
    "測試;側室;測　試"};
// [exporter][importer]
static const char* const kExpectedDamagedRow[][3] = {
    {"ok / 測試", "false / ", "ok / 測試"},
    {"ok / 測試", "ok / 測試", "ok / 測試"},
    {"ok / 測試", "false / ", "ok / 測試"}};
static const char* const kExpectedLocked[] = {"false / ", "ok / ", "false / "};
// Whether the same connection can import again afterwards.
static const bool kUsableAfterLock[] = {false, true, true};
