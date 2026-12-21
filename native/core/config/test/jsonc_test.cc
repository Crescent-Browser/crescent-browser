// Copyright 2026 Crescent Authors. MIT License.
// Tests for the JSON-with-comments parser (jsonc.h): what it reads, what it refuses, and the line and column it names.
#include <cmath>
#include <cstdio>
#include <string>

#include "native/core/config/jsonc.h"

using namespace crescent::config;

namespace {

int g_checks = 0, g_failures = 0;
const char* g_section = "";

void Check(bool ok, const std::string& what) {
  ++g_checks;
  if (!ok) {
    ++g_failures;
    std::fprintf(stderr, "FAIL [%s] %s\n", g_section, what.c_str());
  }
}
void CheckEq(const std::string& got, const std::string& want, const std::string& what) { Check(got == want, what + ": got \"" + got + "\", want \"" + want + "\""); }

ParseResult Ok(const std::string& text, const std::string& what) {
  ParseResult r = ParseJsonc(text);
  Check(r.ok, what + (r.ok ? std::string() : " (" + std::to_string(r.error.line) + ":" + std::to_string(r.error.column) + " " + r.error.message + ")"));
  return r;
}

// A refusal at exactly this line and column, with a message that holds `part`.
void Bad(const std::string& text, size_t line, size_t column, const std::string& part, const std::string& what) {
  ParseResult r = ParseJsonc(text);
  if (r.ok) {
    Check(false, what + ": should be refused");
    return;
  }
  Check(r.error.line == line && r.error.column == column,
        what + ": at " + std::to_string(r.error.line) + ":" + std::to_string(r.error.column) + ", want " + std::to_string(line) + ":" + std::to_string(column) + " (" + r.error.message + ")");
  Check(r.error.message.find(part) != std::string::npos, what + ": message \"" + r.error.message + "\" should mention \"" + part + "\"");
}

void Plain() {
  g_section = "plain";
  ParseResult r = Ok(R"({"a": 1, "b": "two", "c": [true, false, 3.5], "d": {"e": {}}, "f": []})", "plain JSON");
  const Value& v = r.value;
  Check(v.IsTable() && v.size() == 5, "five keys");
  CheckEq(v.key(0) + v.key(1) + v.key(2) + v.key(3) + v.key(4), "abcdf", "keys keep the order written");
  Check(v.GetInteger({"a"}) == 1, "integer");
  CheckEq(v.GetString({"b"}).value_or("?"), "two", "string");
  const Value* c = v.Find("c");
  Check(c && c->IsArray() && c->size() == 3 && c->item(0).bool_value() && !c->item(1).bool_value() && c->item(2).IsFloat() && c->item(2).float_value() == 3.5, "array of a bool, a bool and a float");
  const Value* d = v.Find("d");
  Check(d && d->IsTable() && d->Find("e") && d->Find("e")->IsTable() && d->Find("e")->size() == 0, "nested empty object");
  Check(v.Find("f") && v.Find("f")->IsArray() && v.Find("f")->size() == 0, "empty array");

  Check(Ok("{}", "empty object").value.IsTable(), "{} is a table");
  Check(Ok("  \t\r\n{ }\r\n", "white space around").value.size() == 0, "white space around an empty object");
  Check(Ok("", "empty file").value.IsTable() && Ok("", "empty file").value.size() == 0, "an empty file is an empty object");
  Check(Ok("  \n\t ", "blank file").value.size() == 0, "a blank file is an empty object");
  Check(Ok("// nothing here\n/* or here */\n", "comments only").value.size() == 0, "a file of comments only is an empty object");
}

void Comments() {
  g_section = "comments";
  ParseResult r = Ok(
      "// first line\n"
      "{ // after the brace\n"
      "  /* before a key */ \"a\" /* before the colon */ : /* before the value */ 1 /* after */ ,\n"
      "  \"b\": [ // in a list\n"
      "    1, /* two */ 2, // three\n"
      "    3\n"
      "  ],\n"
      "  /* a multi\n"
      "     line comment */\n"
      "  \"c\": \"// not a comment /* neither */\"\n"
      "} // after the end\n"
      "/* and a last one */",
      "comments everywhere white space may be");
  Check(r.value.GetInteger({"a"}) == 1, "a read through comments");
  Check(r.value.Find("b") && r.value.Find("b")->size() == 3, "list read through comments");
  CheckEq(r.value.GetString({"c"}).value_or("?"), "// not a comment /* neither */", "comment markers inside a string are text");
  Check(Ok("{ /* a */ /* b */ // c\n // d\n }", "several comments in a row").value.size() == 0, "several comments in a row");
  Check(Ok("/**/{}", "empty block comment").ok, "an empty block comment");
  Check(Ok("{\"a\":1//x\n}", "comment right after a value").value.GetInteger({"a"}) == 1, "line comment right after a value, no space");
  Check(Ok("{\"a\":1}//no newline at the end", "line comment at the end of the file").ok, "a line comment on the last line without a newline");
  Bad("{\"a\":1}// cr only\r{}", 2, 1, "after the closing", "after a CR-ended comment, more text is still refused");
  Check(Ok("{// ends at CR\r\"a\":1}", "CR ends a line comment").ok, "a lone CR ends a line comment");
  Check(Ok("{/* * / ** */\"a\":1}", "stars in a comment").ok, "stars and slashes inside a block comment");
  Check(Ok("{/* ** */\"a\":1}", "double star").ok, "** before the closing */");
  Check(Ok("{/*/ */\"a\":1}", "slash star slash").ok, "/*/ does not close itself");
}

void TrailingCommas() {
  g_section = "commas";
  ParseResult r = Ok("{\"a\": [1, 2, 3,], \"b\": {\"c\": 1,},}", "trailing commas");
  Check(r.value.Find("a")->size() == 3, "list with a trailing comma has three items");
  Check(r.value.Find("b")->size() == 1, "object with a trailing comma has one member");
  Check(Ok("{\"a\": [1,\n // c\n],\n// c\n}", "comments after the trailing comma").ok, "trailing comma followed by comments");
  Bad("{,}", 1, 2, "expected a key", "a comma first in an object");
  Bad("{\"a\": [,]}", 1, 8, "expected a value", "a comma first in a list");
  Bad("{\"a\": 1,, \"b\": 2}", 1, 9, "expected a key", "two commas in an object");
  Bad("{\"a\": [1,,2]}", 1, 10, "expected a value", "two commas in a list");
  Bad("{\"a\": 1 \"b\": 2}", 1, 9, "expected , or }", "a missing comma in an object");
  Bad("{\"a\": [1 2]}", 1, 10, "expected , or ]", "a missing comma in a list");
}

void Strings() {
  g_section = "strings";
  ParseResult r = Ok(R"({"s": "a\"b\\c\/d\b\f\n\r\t e"})", "simple escapes");
  CheckEq(r.value.GetString({"s"}).value_or("?"), std::string("a\"b\\c/d\b\f\n\r\t e"), "every simple escape");
  r = Ok(R"({"s": "\u0041\u00e9\u20AC\u0000x"})", "\\u escapes");
  CheckEq(r.value.GetString({"s"}).value_or("?"), std::string("A\xC3\xA9\xE2\x82\xAC") + std::string(1, '\0') + "x", "\\u gives UTF-8 (A, e acute, euro sign, NUL)");
  r = Ok(R"({"s": "\uD83D\uDE00 \ud83d\ude00"})", "surrogate pair");
  CheckEq(r.value.GetString({"s"}).value_or("?"), "\xF0\x9F\x98\x80 \xF0\x9F\x98\x80", "a surrogate pair is one character (upper and lower case hex)");
  r = Ok("{\"s\": \"caf\xC3\xA9 \xE6\x97\xA5\xE6\x9C\xAC \xF0\x9F\x98\x80\"}", "raw UTF-8");
  CheckEq(r.value.GetString({"s"}).value_or("?"), "caf\xC3\xA9 \xE6\x97\xA5\xE6\x9C\xAC \xF0\x9F\x98\x80", "raw UTF-8 is kept");
  r = Ok(R"({"k\u0041": 1, "": 2})", "escaped and empty keys");
  Check(r.value.GetInteger({"kA"}) == 1 && r.value.GetInteger({""}) == 2, "an escape in a key, and an empty key");

  Bad("{\"a\": \"abc", 1, 7, "never closed", "a string that is never closed");
  Bad("{\"a\": \"abc\n\"}", 1, 7, "never closed", "a string with a line break");
  Bad("{\"a\": \"abc\r\"}", 1, 7, "never closed", "a string with a CR");
  Bad("{\"a\": \"ab\tc\"}", 1, 10, "control character", "a raw tab in a string");
  Bad(std::string("{\"a\": \"ab") + '\x01' + "c\"}", 1, 10, "\\u0001", "a raw control character names its escape");
  Bad(R"({"a": "\x41"})", 1, 8, "isn't an escape", "an unknown escape");
  Bad(R"({"a": "\'"})", 1, 8, "isn't an escape", "\\' is not an escape");
  Bad(R"({"a": "\u00G1"})", 1, 12, "four hex digits", "a bad hex digit");
  Bad(R"({"a": "\u00"})", 1, 12, "four hex digits", "too few hex digits");
  Bad(R"({"a": "\uD83D"})", 1, 8, "half of a pair", "a high surrogate alone");
  Bad(R"({"a": "\uD83Dx"})", 1, 8, "half of a pair", "a high surrogate then text");
  Bad(R"({"a": "\uD83D\u0041"})", 1, 8, "half of a pair", "a high surrogate then another escape");
  Bad(R"({"a": "\uDE00"})", 1, 8, "second half", "a low surrogate alone");
  Bad(R"({"a": "\uDE00\uD83D"})", 1, 8, "second half", "a low surrogate first");
  Bad("{\"a\": \"x\\", 1, 7, "never closed", "a backslash at the end of the file");
  Bad(R"({'a': 1})", 1, 2, "expected a key in quotes", "single quotes are not JSON");
  Bad(R"({a: 1})", 1, 2, "expected a key in quotes", "an unquoted key");
  Bad(R"({"a": 'x'})", 1, 7, "expected a value", "a single-quoted value");
}

void Numbers() {
  g_section = "numbers";
  ParseResult r = Ok(R"({"i": 42, "z": 0, "n": -7, "mz": -0, "f": 3.25, "e": 1e3, "E": 2E-2, "p": 5e+2, "nf": -0.5, "m": 9223372036854775807, "l": -9223372036854775808})", "numbers");
  Check(r.value.GetInteger({"i"}) == 42 && r.value.Find("i")->IsInteger(), "42 is an integer");
  Check(r.value.GetInteger({"z"}) == 0, "0");
  Check(r.value.GetInteger({"n"}) == -7, "-7");
  Check(r.value.Find("mz")->IsInteger() && r.value.GetInteger({"mz"}) == 0, "-0 is the integer 0");
  Check(r.value.Find("f")->IsFloat() && r.value.GetDouble({"f"}) == 3.25, "3.25 is a float");
  Check(r.value.Find("e")->IsFloat() && r.value.GetDouble({"e"}) == 1000.0, "1e3 is a float 1000");
  Check(r.value.GetDouble({"E"}) == 0.02, "2E-2");
  Check(r.value.GetDouble({"p"}) == 500.0, "5e+2");
  Check(r.value.GetDouble({"nf"}) == -0.5, "-0.5");
  Check(r.value.GetInteger({"m"}) == INT64_MAX, "the largest integer");
  Check(r.value.Find("l")->IsInteger() && r.value.GetInteger({"l"}) == INT64_MIN, "the smallest integer");
  r = Ok(R"({"big": 9223372036854775808, "neg": -9223372036854775809, "huge": 123456789012345678901234567890})", "integers too big for 64 bits");
  Check(r.value.Find("big")->IsFloat() && r.value.GetDouble({"big"}) == 9223372036854775808.0, "2^63 is read as a float");
  Check(r.value.Find("neg")->IsFloat() && r.value.GetDouble({"neg"}) < -9.2e18, "below -2^63 is read as a float");
  Check(r.value.Find("huge")->IsFloat(), "a 30-digit integer is a float");
  r = Ok(R"({"tiny": 1e-400, "small": 4.9e-324, "x": 0.1})", "underflow");
  Check(r.value.GetDouble({"tiny"}) == 0.0, "1e-400 underflows to zero");
  Check(r.value.GetDouble({"small"}) > 0.0, "the smallest subnormal is kept");
  Check(r.value.GetDouble({"x"}) == 0.1, "0.1 reads as the nearest double");

  Bad(R"({"a": 01})", 1, 7, "start with 0", "a leading zero");
  Bad(R"({"a": -01})", 1, 7, "start with 0", "a leading zero after a minus");
  Bad(R"({"a": 00})", 1, 7, "start with 0", "00");
  Bad(R"({"a": 1.})", 1, 9, "digit after the point", "a number ending in a point");
  Bad(R"({"a": .5})", 1, 7, "expected a value", "a number starting with a point");
  Bad(R"({"a": -})", 1, 8, "needs a digit", "a bare minus");
  Bad(R"({"a": +1})", 1, 7, "expected a value", "a plus sign");
  Bad(R"({"a": 1e})", 1, 9, "exponent", "an empty exponent");
  Bad(R"({"a": 1e+})", 1, 10, "exponent", "an empty signed exponent");
  Bad(R"({"a": 1.5.2})", 1, 10, "in a number", "two points");
  Bad(R"({"a": 12abc})", 1, 9, "in a number", "letters after digits");
  Bad(R"({"a": 0x10})", 1, 8, "in a number", "a hex number");
  Bad(R"({"a": NaN})", 1, 7, "expected a value", "NaN");
  Bad(R"({"a": Infinity})", 1, 7, "expected a value", "Infinity");
  Bad(R"({"a": 1e999})", 1, 7, "too large", "an overflowing float");
  Bad(R"({"a": -1e999})", 1, 7, "too large", "an overflowing negative float");
}

void Literals() {
  g_section = "literals";
  ParseResult r = Ok(R"({"t": true, "f": false, "n": null, "after": 1})", "literals");
  Check(r.value.Find("t") && r.value.Find("t")->bool_value() && r.value.Find("f") && !r.value.Find("f")->bool_value(), "true and false");
  Check(r.value.Find("n") == nullptr && r.value.size() == 3, "an object member that is null is left out");
  r = Ok(R"({"a": [1, null, "x", null]})", "null in a list");
  Check(r.value.Find("a") && r.value.Find("a")->size() == 4 && r.value.Find("a")->item(1).IsNull() && !r.value.Find("a")->item(1).IsTable() && r.value.Find("a")->item(2).IsString() &&
            r.value.Find("a")->item(3).IsNull() && !r.value.Find("a")->item(0).IsNull(),
        "a null list item stays in the list as a null, for the code that reads the list to refuse that one item");
  Check(Equivalent(Value::MakeNull(), Value::MakeNull()) && !Equivalent(Value::MakeNull(), Value::MakeTable()), "a null is not an empty table");
  Bad(R"({"a": nul})", 1, 7, "expected a value", "a cut-short null");
  Bad(R"({"a": trueish})", 1, 7, "expected a value", "true with letters after it");
  Bad(R"({"a": True})", 1, 7, "expected a value", "True is not true");
  Bad(R"({"a": undefined})", 1, 7, "expected a value", "undefined");
  Bad(R"({"a": null, "a": 1})", 1, 13, "written twice", "a null member still counts for the duplicate check");
}

void Documents() {
  g_section = "documents";
  Bad("[1, 2]", 1, 1, "one { } object", "an array at the top");
  Bad("\"text\"", 1, 1, "one { } object", "a string at the top");
  Bad("42", 1, 1, "one { } object", "a number at the top");
  Bad("// c\n  null", 2, 3, "one { } object", "null at the top, after a comment");
  Bad("{} {}", 1, 4, "after the closing", "two objects");
  Bad("{} x", 1, 4, "after the closing", "text after the object");
  Bad("{}\n]", 2, 1, "after the closing", "a bracket after the object");
  Bad("{\"a\": 1}}", 1, 9, "after the closing", "an extra closing brace");
  Bad("{\"a\": 1", 1, 1, "never closed", "an object that is never closed");
  Bad("{\"a\": [1, 2", 1, 7, "never closed", "a list that is never closed");
  Bad("{\"a\": 1,", 1, 1, "never closed", "the file ends after a comma");
  Bad("{\"a\":", 1, 6, "a value was expected", "the file ends after a colon");
  Bad("{\"a\"", 1, 1, "never closed", "the file ends after a key");
  Bad("{\"a\" 1}", 1, 6, "expected : after the key", "a missing colon");
  Bad("{\"a\": 1, \"a\": 2}", 1, 10, "written twice", "a duplicate key");
  Bad("{\"a\": {\"b\": 1, \"c\": 2, \"b\": 3}}", 1, 24, "written twice", "a duplicate key in a nested object");
  // The key in the message is cut between characters, and has no C1 control, bidirectional control or separator.
  {
    std::string wide;
    for (int i = 0; i < 30; ++i) wide += "\xE6\x97\xA5";
    ParseResult dup = ParseJsonc("{\"" + wide + "\": 1, \"" + wide + "\": 2}");
    bool whole = !dup.ok && dup.error.message.find("...") != std::string::npos;
    const std::string& m = dup.error.message;
    for (size_t i = 0; whole && i < m.size(); ++i) {
      if (static_cast<unsigned char>(m[i]) == 0xE6) {
        whole = i + 2 < m.size() && static_cast<unsigned char>(m[i + 1]) == 0x97 && static_cast<unsigned char>(m[i + 2]) == 0xA5;
        i += 2;
      }
    }
    Check(whole, "a long key in a message is cut at the end of a character: " + m);
    dup = ParseJsonc("{\"a\\u0085b\\u202Ec\\u2028d\\u200Fe\": 1, \"a\\u0085b\\u202Ec\\u2028d\\u200Fe\": 2}");
    Check(!dup.ok && dup.error.message.find("\xC2\x85") == std::string::npos && dup.error.message.find("\xE2\x80\xAE") == std::string::npos &&
              dup.error.message.find("\xE2\x80\xA8") == std::string::npos && dup.error.message.find("\xE2\x80\x8F") == std::string::npos,
          "a key in a message has no C1 control, bidirectional control or separator");
  }
  Ok("{\"a\": {\"x\": 1}, \"b\": {\"x\": 2}}", "the same key in different objects");
  Check(!ParseJsonc("{\"a\" 1").ok, "garbage");
}

void CommentErrors() {
  g_section = "comment errors";
  Bad("{} /* never closed", 1, 4, "never closed", "an unterminated block comment");
  Bad("{\n  \"a\": 1,\n  /* never\n closed\n}", 3, 3, "never closed", "an unterminated block comment on line 3");
  Bad("{\"a\": 1 / 2}", 1, 9, "must start a comment", "a lone slash");
  Bad("{\"a\": 1 /", 1, 9, "must start a comment", "a slash at the end of the file");
  Bad("/ {}", 1, 1, "must start a comment", "a slash before the object");
  Bad("{} /* a */ /* b", 1, 12, "never closed", "the second comment is the one that is never closed");
  Bad("# a hash comment\n{}", 1, 1, "one { } object", "a hash is not a comment");
  Bad("{ \"a\": 1 # note\n}", 1, 10, "expected , or }", "a hash comment inside");
}

void Depth() {
  g_section = "depth";
  auto nested = [](int levels) {
    std::string text;
    for (int i = 0; i < levels; ++i) text += i % 2 == 0 ? "{\"a\":" : "[";
    text += "1";
    for (int i = levels - 1; i >= 0; --i) text += i % 2 == 0 ? "}" : "]";
    return text;
  };
  Check(ParseJsonc(nested(64)).ok, "64 levels are fine");
  ParseResult r = ParseJsonc(nested(65));
  Check(!r.ok && r.error.message.find("64 levels") != std::string::npos, "65 levels are refused");
  ParseOptions shallow;
  shallow.max_depth = 3;
  Check(ParseJsonc(nested(3), shallow).ok && !ParseJsonc(nested(4), shallow).ok, "max_depth is honoured");
  // A hostile depth must be an error, not a crash.
  std::string deep(100000, '[');
  r = ParseJsonc("{\"a\":" + deep);
  Check(!r.ok, "100000 open brackets are refused without crashing");
  ParseOptions huge;
  huge.max_depth = 1000000;
  r = ParseJsonc("{\"a\":" + deep, huge);
  Check(!r.ok, "a huge max_depth is still bounded");
}

void BomAndUtf8() {
  g_section = "bom and utf-8";
  ParseResult r = Ok("\xEF\xBB\xBF{\"a\": 1}", "a BOM at the start");
  Check(r.value.GetInteger({"a"}) == 1, "the BOM is skipped");
  Check(Ok("\xEF\xBB\xBF", "a file of only a BOM").value.size() == 0, "a file of only a BOM is an empty object");
  Bad("\xEF\xBB\xBF{\"a\": x}", 1, 7, "expected a value", "columns do not count the BOM");
  Bad("\xEF\xBB\xBF\n\xEF\xBB\xBF{}", 2, 1, "one { } object", "a BOM after the start is not skipped");
  // The BOM is not a character of the first line when the error is in the bytes themselves.
  Bad("\xEF\xBB\xBF{\"a\": \"x\xFFy\"}", 1, 9, "invalid UTF-8", "invalid UTF-8 after a BOM is counted from after the BOM");
  Bad("{\"a\": 1}\xEF\xBB\xBF", 1, 9, "after the closing", "a BOM at the end");
  // Invalid UTF-8, anywhere.
  Bad("{\"a\": \"\xFF\"}", 1, 8, "invalid UTF-8", "a byte that is never UTF-8 (in a string)");
  Bad("{\"a\": \"\xC3\"}", 1, 8, "invalid UTF-8", "a cut-short sequence");
  Bad("{\"a\": \"\xC0\xAF\"}", 1, 8, "invalid UTF-8", "an overlong sequence");
  Bad("{\"a\": \"\xED\xA0\x80\"}", 1, 8, "invalid UTF-8", "a UTF-8 encoded surrogate");
  Bad("{\"a\": \"\xF4\x90\x80\x80\"}", 1, 8, "invalid UTF-8", "above U+10FFFF");
  Bad("// \xFF\n{}", 1, 4, "invalid UTF-8", "in a comment");
  Bad("{}\n\xFE", 2, 1, "invalid UTF-8", "after the object");
  Bad("{\"\xC3\xA9\xC3\": 1}", 1, 4, "invalid UTF-8", "in a key, after a valid character");
  // Columns count characters, not bytes.
  Bad("{\"caf\xC3\xA9\": x}", 1, 10, "expected a value", "a column after a two-byte character");
  Bad("{\"\xE6\x97\xA5\xE6\x9C\xAC\": x}", 1, 8, "expected a value", "a column after two three-byte characters");
  Bad("{\"\xF0\x9F\x98\x80\": x}", 1, 7, "expected a value", "a column after a four-byte character");
}

void Locations() {
  g_section = "locations";
  Bad("{\n  \"a\": 1,\n  \"b\": x\n}", 3, 8, "expected a value", "line 3, column 8");
  Bad("{\r\n  \"a\": 1,\r\n  \"b\": x\r\n}", 3, 8, "expected a value", "CRLF line ends");
  Bad("{\r  \"a\": 1,\r  \"b\": x\r}", 3, 8, "expected a value", "lone CR line ends");
  Bad("{\n\r  \"a\": x}", 3, 8, "expected a value", "LF then CR are two line ends");
  Bad("{\n\n\n\n\"a\" 1}", 5, 5, "expected : after the key", "blank lines count");
  Bad("// one\n// two\n/* three\nfour */ x", 4, 9, "one { } object", "a comment over several lines");
  Bad("{\"a\": 1}\n\n  junk", 3, 3, "after the closing", "text on a later line");
  Bad("{\t\"a\"\t:\tx}", 1, 9, "expected a value", "a tab is one column");
  ParseResult r = ParseJsonc("{\n  \"a\": x}");
  Check(!r.ok && r.error.offset == 9, "the byte offset is given too");
}

void Limits() {
  g_section = "limits";
  ParseOptions small;
  small.max_bytes = 20;
  Check(ParseJsonc("{\"a\": 1}", small).ok, "under the size limit");
  ParseResult r = ParseJsonc(std::string(21, ' ') + "{}", small);
  Check(!r.ok && r.error.message.find("20 bytes") != std::string::npos, "over the size limit is refused");
  std::string many = "{\"a\": [";
  for (int i = 0; i < 50000; ++i) many += "1,";
  many += "]}";
  r = ParseJsonc(many);
  Check(r.ok && r.value.Find("a")->size() == 50000, "50000 items are fine");
  std::string text = "{";
  for (int i = 0; i < 3000; ++i) text += "\"k" + std::to_string(i) + "\": " + std::to_string(i) + (i + 1 < 3000 ? "," : "");
  text += "}";
  r = ParseJsonc(text);
  Check(r.ok && r.value.size() == 3000 && r.value.GetInteger({"k2999"}) == 2999, "3000 keys are fine");
}

void Values() {
  g_section = "values";
  ParseOptions few;
  few.max_values = 5;
  Check(ParseJsonc(R"({"a": [1, 2, 3, 4, 5]})", few).ok == false && ParseJsonc(R"({"a": [1, 2, 3, 4]})", few).ok, "max_values is honoured: the list and its items count");
  ParseResult r = ParseJsonc(R"({"a": [1, 2, 3, 4, 5]})", few);
  Check(!r.ok && r.error.message == "the file has more than 5 values; remove some", "the message says what to do: " + r.error.message);
  Check(r.error.line == 1 && r.error.column > 1, "and where it ran over");
  // The default is 100,000: a small file of tiny items.
  auto items = [](int count) {
    std::string text = "{\"a\": [";
    for (int i = 0; i < count; ++i) text += "1,";
    return text + "]}";
  };
  Check(ParseJsonc(items(99998)).ok, "99,999 values are fine");
  r = ParseJsonc(items(100000));
  Check(!r.ok && r.error.message.find("100000 values") != std::string::npos, "a 200 KB file with 100,001 values is refused");
  std::string nulls = "{\"a\": [";
  for (int i = 0; i < 100000; ++i) nulls += "null,";
  Check(!ParseJsonc(nulls + "]}").ok, "null items count too");
  std::string members = "{";
  for (int i = 0; i < 100000; ++i) members += "\"k" + std::to_string(i) + "\":0,";
  Check(!ParseJsonc(members + "}").ok, "so do object members");
}

void Other() {
  g_section = "other";
  // Whitespace JSON does not allow.
  Bad(std::string("{") + '\f' + "}", 1, 2, "expected a key", "a form feed is not white space");
  Bad(std::string("{") + '\0' + "}", 1, 2, "expected a key", "a NUL is not white space");
  Bad("{\xC2\xA0}", 1, 2, "expected a key", "a no-break space is not white space");
  // A document that is the shipped default's shape.
  ParseResult r = Ok("{\n  \"commands\": [\n    // none\n  ],\n}\n", "an empty list with a comment and a trailing comma");
  Check(r.value.Find("commands") && r.value.Find("commands")->IsArray() && r.value.Find("commands")->size() == 0, "an empty commands list");
}

// ParseOptions::json_array_root: a program's answer may be one list. Off (the default, and commands.jsonc), a top-level list is refused as it always was.
void ArrayRoot() {
  g_section = "array root";
  ParseOptions array_root;
  array_root.json_array_root = true;
  const std::string list = R"([{"title": "One", "url": "https://example.com/1"}, {"url": "https://example.com/2"},])";

  // Off: refused, where it always was, with the message it always had.
  Bad(list, 1, 1, "one { } object, but it starts with \"[\"", "a list is refused by default");
  Bad("// c\n  [1]", 2, 3, "one { } object", "the place of the refusal is the list's");
  ParseResult off = ParseJsonc(list, ParseOptions());
  Check(!off.ok && off.error.message.find("[ ] list") == std::string::npos, "the default message does not offer a list");

  // On: the value is the array itself.
  ParseResult on = ParseJsonc(list, array_root);
  Check(on.ok && on.value.IsArray() && on.value.size() == 2, "a list is read as a list: " + on.error.message);
  Check(on.ok && on.value.item(0).IsTable() && on.value.item(0).GetString({"title"}) == "One" && on.value.item(1).GetString({"url"}) == "https://example.com/2", "its items are the objects");
  on = ParseJsonc("[]", array_root);
  Check(on.ok && on.value.IsArray() && on.value.size() == 0, "an empty list is an empty array, not an empty object");
  on = ParseJsonc("\xEF\xBB\xBF /* a */ [1, null, 3] // end\n", array_root);
  Check(on.ok && on.value.IsArray() && on.value.size() == 3 && on.value.item(1).IsNull(), "a BOM, comments and a null item are read as in an object");

  // On: an object is still an object, and nothing else about the parser changed.
  on = ParseJsonc(R"({"items": [1, 2]})", array_root);
  Check(on.ok && on.value.IsTable() && on.value.Find("items") && on.value.Find("items")->size() == 2, "an object still reads");
  on = ParseJsonc("", array_root);
  Check(on.ok && on.value.IsTable() && on.value.size() == 0, "an empty text is still an empty object");
  on = ParseJsonc("  // only a comment\n", array_root);
  Check(on.ok && on.value.IsTable() && on.value.size() == 0, "only comments is still an empty object");
  Check(!ParseJsonc("42", array_root).ok && !ParseJsonc("\"x\"", array_root).ok && !ParseJsonc("null", array_root).ok, "a bare value is refused");
  ParseResult text = ParseJsonc("42", array_root);
  Check(!text.ok && text.error.message.find("{ } object or one [ ] list") != std::string::npos, "and the message offers both: " + text.error.message);
  Check(!ParseJsonc("[1, 2] 3", array_root).ok, "a second value after the list is refused");
  ParseResult trailing = ParseJsonc("[1]\n  x", array_root);
  Check(!trailing.ok && trailing.error.line == 2 && trailing.error.column == 3 && trailing.error.message.find("after the closing") != std::string::npos, "text after the list is refused where it is");
  Check(!ParseJsonc("[1, 2", array_root).ok && !ParseJsonc("[1 2]", array_root).ok, "an unclosed list and a missing comma are refused");

  // On: the limits still hold for a list.
  std::string nested;
  for (int i = 0; i < 64; ++i) nested += "[";
  nested += "1";
  for (int i = 0; i < 64; ++i) nested += "]";
  Check(ParseJsonc(nested, array_root).ok, "64 levels of list are fine");
  Check(!ParseJsonc("[" + nested, array_root).ok, "65 are refused");
  ParseOptions few = array_root;
  few.max_values = 3;
  Check(ParseJsonc("[1, 2, 3]", few).ok && !ParseJsonc("[1, 2, 3, 4]", few).ok, "max_values counts the items of a list (the list itself is the root)");
  ParseOptions small = array_root;
  small.max_bytes = 8;
  Check(ParseJsonc("[1, 2]", small).ok && !ParseJsonc("[1, 2, 3, 4]", small).ok, "max_bytes holds for a list");
  Check(!ParseJsonc("[\"\xFF\"]", array_root).ok, "invalid UTF-8 inside a list is refused");
}

// ParseOptions::json_strict, for what a program prints: RFC 8259 and nothing more, and a null member is kept.
void Strict() {
  g_section = "strict";
  ParseOptions strict;
  strict.json_strict = true;
  const ParseResult kept = ParseJsonc("{\"a\": null, \"b\": [null], \"c\": 1}", strict);
  Check(kept.ok && kept.value.size() == 3 && kept.value.Find("a") && kept.value.Find("a")->IsNull() && kept.value.Find("b")->item(0).IsNull(), "a null member is kept");
  Check(ParseJsonc("{\"a\": null}").value.Find("a") == nullptr, "and left out without the option");
  for (const char* text : {"", "  ", "// x\n{}", "{} // x", "{/* x */}", "{\"a\": 1,}", "{\"a\": [1,]}"}) {
    Check(!ParseJsonc(text, strict).ok, std::string("strict refuses: ") + text);
    Check(ParseJsonc(text).ok, std::string("and JSON with comments reads it: ") + text);
  }
}

}  // namespace

int main() {
  Plain();
  Comments();
  TrailingCommas();
  Strings();
  Numbers();
  Literals();
  Documents();
  CommentErrors();
  Depth();
  BomAndUtf8();
  Locations();
  Limits();
  Values();
  Other();
  ArrayRoot();
  Strict();
  std::printf("jsonc_test: %d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
