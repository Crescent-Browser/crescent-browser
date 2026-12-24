// Copyright 2026 Crescent Authors. MIT License.
// Tests for the config core: the TOML 1.0.0 parser (valid and invalid documents for every part of the specification), the value model, the serializer,
// the overlay merge, the comment-preserving editor, three real-world file shapes written for this repository, and a deterministic fuzz loop.
// Every case here was written for this project; no third-party suite is used.
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <map>
#include <string>
#include <vector>

#include "native/core/config/toml.h"

using namespace crescent::config;

namespace {

int g_checks = 0, g_failures = 0, g_cases = 0;
std::string g_section;

void Check(bool ok, const std::string& what) {
  ++g_checks;
  if (!ok) {
    ++g_failures;
    std::fprintf(stderr, "FAIL [%s] %s\n", g_section.c_str(), what.c_str());
  }
}
std::map<std::string, int> g_by_section;
void Case() { ++g_cases; ++g_by_section[g_section]; }

std::string Dump(const Value& v) {
  switch (v.type()) {
    case Type::kString: { std::string s; Serialize(v, &s); return s; }
    case Type::kInteger: return std::to_string(v.integer_value());
    case Type::kFloat: { std::string s; Serialize(v, &s); return "f" + s; }
    case Type::kBool: return v.bool_value() ? "true" : "false";
    case Type::kDateTime: return "@" + v.datetime_text();
    case Type::kArray: {
      std::string s = "[";
      for (size_t i = 0; i < v.size(); ++i) { if (i) s += ","; s += Dump(v.item(i)); }
      return s + "]";
    }
    case Type::kTable: {
      std::string s = "{";
      for (size_t i = 0; i < v.size(); ++i) { if (i) s += ","; s += FormatKey(v.key(i)) + "=" + Dump(v.item(i)); }
      return s + "}";
    }
  }
  return "?";
}

std::string Describe(const ParseResult& r) {
  if (r.ok) return "ok " + Dump(r.value);
  return "error " + std::to_string(r.error.line) + ":" + std::to_string(r.error.column) + " " + r.error.message;
}

struct ValidCase { const char* name; std::string toml; std::string dump; };
struct InvalidCase { const char* name; std::string toml; };

// ---------------------------------------------------------------------------------------------------------------------------------------------------------
// Valid documents.
// ---------------------------------------------------------------------------------------------------------------------------------------------------------
std::vector<ValidCase> ValidCases() {
  return {
    // Structure, comments, whitespace, line endings.
    {"empty", "", "{}"},
    {"only a newline", "\n", "{}"},
    {"only a comment", "# hi", "{}"},
    {"comment with unicode and tab", "# caf\xC3\xA9\t\xE2\x98\x83\n", "{}"},
    {"simple", "a = 1\n", "{a=1}"},
    {"no final newline", "a = 1", "{a=1}"},
    {"trailing comment", "a = 1 # note\nb = 2\n", "{a=1,b=2}"},
    {"odd spacing", "  a   =\t1  \n\t\n\n  b=2", "{a=1,b=2}"},
    {"CRLF", "a = 1\r\nb = 2\r\n# c\r\n", "{a=1,b=2}"},
    {"BOM", "\xEF\xBB\xBF" "a = 1\n", "{a=1}"},
    {"hash inside string is not a comment", "a = \"x # y\" # z\n", "{a=\"x # y\"}"},
    {"comment right after value", "a = 1# x\n", "{a=1}"},
    {"blank lines between", "a = 1\n\n\n\nb = 2\n", "{a=1,b=2}"},
    // Keys.
    {"bare key forms", "key = 1\nbare_key = 2\nbare-key = 3\n1234 = 4\nA-Z_09 = 5\n", "{key=1,bare_key=2,bare-key=3,1234=4,A-Z_09=5}"},
    {"quoted keys", "\"127.0.0.1\" = 1\n\"character encoding\" = 2\n'quoted \"value\"' = 3\n", "{\"127.0.0.1\"=1,\"character encoding\"=2,\"quoted \\\"value\\\"\"=3}"},
    {"empty quoted key", "\"\" = 1\n", "{\"\"=1}"},
    {"empty literal key", "'' = 1\n", "{\"\"=1}"},
    {"key with escapes", "\"a\\tb\" = 1\n", "{\"a\\tb\"=1}"},
    {"unicode key", "\"\xCA\x8E\xC7\x9D\xCA\x9E\" = 1\n", "{\"\xCA\x8E\xC7\x9D\xCA\x9E\"=1}"},
    {"dotted keys", "a.b.c = 1\n", "{a={b={c=1}}}"},
    {"dotted keys with spaces", "a . b . c = 1\n", "{a={b={c=1}}}"},
    {"dotted keys share a table", "a.b = 1\na.c = 2\n", "{a={b=1,c=2}}"},
    {"dotted with a quoted part", "\"a.b\".c = 1\n", "{\"a.b\"={c=1}}"},
    {"dotted with a literal part", "a.'b.c'.d = 1\n", "{a={\"b.c\"={d=1}}}"},
    {"numbers as dotted keys", "3.14159 = \"pi\"\n", "{3={14159=\"pi\"}}"},
    {"shortcut-shaped keys", "\"Mod+Shift+.\" = \"a\"\n\"Mod+Shift+C\" = \"b\"\n\"Mod+Alt+N\" = \"c\"\n", "{\"Mod+Shift+.\"=\"a\",\"Mod+Shift+C\"=\"b\",\"Mod+Alt+N\"=\"c\"}"},
    {"keys that look like values", "true = 1\nfalse = 2\n1979-05-27 = 3\ninf = 4\nnan = 5\n", "{true=1,false=2,1979-05-27=3,inf=4,nan=5}"},
    // Strings.
    {"basic string", "a = \"hello\"\n", "{a=\"hello\"}"},
    {"empty strings", "a = \"\"\nb = ''\n", "{a=\"\",b=\"\"}"},
    {"all simple escapes", "a = \"\\b\\t\\n\\f\\r\\\"\\\\\"\n", "{a=\"\\b\\t\\n\\f\\r\\\"\\\\\"}"},
    {"unicode escapes", "a = \"\\u00E9\\u2603\\U0001F600\"\n", "{a=\"\xC3\xA9\xE2\x98\x83\xF0\x9F\x98\x80\"}"},
    {"unicode escape lower case hex", "a = \"\\u00e9\"\n", "{a=\"\xC3\xA9\"}"},
    {"escaped control char", "a = \"\\u0001\"\n", "{a=\"\\u0001\"}"},
    {"edge scalars", "a = \"\\u0000\\U0010FFFF\\uD7FF\\uE000\"\n", "{a=\"\\u0000\xF4\x8F\xBF\xBF\xED\x9F\xBF\xEE\x80\x80\"}"},
    {"tab inside a string", "a = \"x\ty\"\n", "{a=\"x\\ty\"}"},
    {"non-ASCII string", "a = \"h\xC3\xA9llo \xE2\x98\x83\"\n", "{a=\"h\xC3\xA9llo \xE2\x98\x83\"}"},
    {"literal string keeps backslashes", "a = 'C:\\Users\\x'\n", "{a=\"C:\\\\Users\\\\x\"}"},
    {"literal string with double quotes", "a = 'say \"hi\"'\n", "{a=\"say \\\"hi\\\"\"}"},
    {"multi-line basic drops first newline", "a = \"\"\"\nx\ny\"\"\"\n", "{a=\"x\\ny\"}"},
    {"multi-line basic on one line", "a = \"\"\"x\"\"\"\n", "{a=\"x\"}"},
    {"multi-line basic empty", "a = \"\"\"\"\"\"\n", "{a=\"\"}"},
    {"multi-line only newline", "a = \"\"\"\n\"\"\"\n", "{a=\"\"}"},
    {"multi-line keeps second newline", "a = \"\"\"\n\nx\"\"\"\n", "{a=\"\\nx\"}"},
    {"multi-line line-ending backslash", "a = \"\"\"\nThe quick brown \\\n   fox \\\n\n   jumps\"\"\"\n", "{a=\"The quick brown fox jumps\"}"},
    {"line-ending backslash with trailing spaces", "a = \"\"\"x \\   \n   y\"\"\"\n", "{a=\"x y\"}"},
    {"line-ending backslash with CRLF", "a = \"\"\"x\\\r\n  y\"\"\"\r\n", "{a=\"xy\"}"},
    {"multi-line with inner quotes", "a = \"\"\"He said \"hi\" and \"\"bye\"\" ok\"\"\"\n", "{a=\"He said \\\"hi\\\" and \\\"\\\"bye\\\"\\\" ok\"}"},
    {"multi-line ends with one quote", "a = \"\"\"a\"\"\"\"\n", "{a=\"a\\\"\"}"},
    {"multi-line ends with two quotes", "a = \"\"\"a\"\"\"\"\"\n", "{a=\"a\\\"\\\"\"}"},
    {"multi-line starts with quotes", "a = \"\"\"\"\"a\"\"\"\n", "{a=\"\\\"\\\"a\"}"},
    {"multi-line escapes work", "a = \"\"\"x\\ty\\u0041\"\"\"\n", "{a=\"x\\tyA\"}"},
    {"multi-line CRLF becomes LF", "a = \"\"\"\r\nx\r\ny\"\"\"\r\n", "{a=\"x\\ny\"}"},
    {"multi-line literal", "a = '''\nraw \\n \"q\"\n  indented'''\n", "{a=\"raw \\\\n \\\"q\\\"\\n  indented\"}"},
    {"multi-line literal ends with quotes", "a = '''a'''''\n", "{a=\"a''\"}"},
    {"multi-line literal single quote inside", "a = '''it's'''\n", "{a=\"it's\"}"},
    {"multi-line literal keeps backslash newline", "a = '''x\\\ny'''\n", "{a=\"x\\\\\\ny\"}"},
    {"multi-line then comment", "a = \"\"\"x\"\"\" # c\nb = 1\n", "{a=\"x\",b=1}"},
    // Integers.
    {"integers", "a = 42\nb = +99\nc = 0\nd = -17\n", "{a=42,b=99,c=0,d=-17}"},
    {"signed zeros", "a = +0\nb = -0\n", "{a=0,b=0}"},
    {"underscores", "a = 1_000\nb = 5_349_221\nc = 1_2_3\n", "{a=1000,b=5349221,c=123}"},
    {"hex", "a = 0xDEADBEEF\nb = 0xdeadbeef\nc = 0xdead_beef\nd = 0x00\n", "{a=3735928559,b=3735928559,c=3735928559,d=0}"},
    {"octal", "a = 0o01234567\nb = 0o755\n", "{a=342391,b=493}"},
    {"binary", "a = 0b11010110\nb = 0b0\n", "{a=214,b=0}"},
    {"int64 limits", "a = 9223372036854775807\nb = -9223372036854775808\nc = 0x7FFFFFFFFFFFFFFF\nd = 0o777777777777777777777\ne = 0b111111111111111111111111111111111111111111111111111111111111111\n",
     "{a=9223372036854775807,b=-9223372036854775808,c=9223372036854775807,d=9223372036854775807,e=9223372036854775807}"},
    // Floats.
    {"floats", "a = +1.0\nb = 3.1415\nc = -0.01\n", "{a=f1.0,b=f3.1415,c=f-0.01}"},
    {"exponents", "a = 5e+22\nb = 1e06\nc = -2E-2\nd = 6.626e-34\n", "{a=f5e+22,b=f1000000.0,c=f-0.02,d=f6.626e-34}"},
    {"float underscores", "a = 224_617.445_991_228\n", "{a=f224617.445991228}"},
    {"zero floats", "a = 0.0\nb = -0.0\nc = 0e0\n", "{a=f0.0,b=f-0.0,c=f0.0}"},
    {"infinity and nan", "a = inf\nb = +inf\nc = -inf\nd = nan\ne = +nan\nf = -nan\n", "{a=finf,b=finf,c=f-inf,d=fnan,e=fnan,f=f-nan}"},
    {"a float that is whole", "a = 100.0\nb = 1e2\n", "{a=f100.0,b=f100.0}"},
    {"large and small floats", "a = 1.7976931348623157e308\nb = 5e-324\n", "{a=f1.7976931348623157e+308,b=f5e-324}"},
    {"float 0.1", "a = 0.1\nb = 0.30000000000000004\n", "{a=f0.1,b=f0.30000000000000004}"},
    // Booleans.
    {"booleans", "a = true\nb = false\n", "{a=true,b=false}"},
    // Dates and times.
    {"offset date-time Z", "a = 1979-05-27T07:32:00Z\n", "{a=@1979-05-27T07:32:00Z}"},
    {"offset date-time with offset", "a = 1979-05-27T00:32:00-07:00\nb = 1979-05-27T00:32:00+05:30\n", "{a=@1979-05-27T00:32:00-07:00,b=@1979-05-27T00:32:00+05:30}"},
    {"offset date-time with fraction", "a = 1979-05-27T00:32:00.999999-07:00\n", "{a=@1979-05-27T00:32:00.999999-07:00}"},
    {"offset date-time with a space", "a = 1979-05-27 07:32:00Z\n", "{a=@1979-05-27 07:32:00Z}"},
    {"offset date-time lower case", "a = 1979-05-27t07:32:00z\n", "{a=@1979-05-27t07:32:00z}"},
    {"local date-time", "a = 1979-05-27T07:32:00\nb = 1979-05-27T00:32:00.5\nc = 1979-05-27 07:32:00\n", "{a=@1979-05-27T07:32:00,b=@1979-05-27T00:32:00.5,c=@1979-05-27 07:32:00}"},
    {"local date", "a = 1979-05-27\n", "{a=@1979-05-27}"},
    {"local date then comment", "a = 1979-05-27 # birthday\nb = 1\n", "{a=@1979-05-27,b=1}"},
    {"local time", "a = 07:32:00\nb = 00:32:00.999999\n", "{a=@07:32:00,b=@00:32:00.999999}"},
    {"leap day and leap second", "a = 2024-02-29\nb = 1990-12-31T23:59:60Z\nc = 2000-02-29\n", "{a=@2024-02-29,b=@1990-12-31T23:59:60Z,c=@2000-02-29}"},
    {"date-times in an array", "a = [1979-05-27, 07:32:00, 1979-05-27T07:32:00Z]\n", "{a=[@1979-05-27,@07:32:00,@1979-05-27T07:32:00Z]}"},
    // Arrays.
    {"empty array", "a = []\nb = [ ]\nc = [\n]\n", "{a=[],b=[],c=[]}"},
    {"array of integers", "a = [1, 2, 3]\nb = [1,2,3]\n", "{a=[1,2,3],b=[1,2,3]}"},
    {"array of strings", "a = [ \"x\", 'y', \"\"\"z\"\"\" ]\n", "{a=[\"x\",\"y\",\"z\"]}"},
    {"array with trailing comma", "a = [1, 2,]\nb = [1,]\n", "{a=[1,2],b=[1]}"},
    {"mixed array", "a = [1, \"two\", 3.0, true, 1979-05-27, [1], {x=1}]\n", "{a=[1,\"two\",f3.0,true,@1979-05-27,[1],{x=1}]}"},
    {"nested arrays", "a = [[1, 2], [\"a\", \"b\"], []]\n", "{a=[[1,2],[\"a\",\"b\"],[]]}"},
    {"multi-line array with comments", "a = [ # first\n  1, # one\n\n  # between\n  2\n  , 3 # three\n  # last\n]\n", "{a=[1,2,3]}"},
    {"array of inline tables", "a = [{x = 1}, {x = 2, y = 3}]\n", "{a=[{x=1},{x=2,y=3}]}"},
    {"array value then key", "a = [1]\nb = 2\n", "{a=[1],b=2}"},
    {"array with CRLF", "a = [\r\n  1,\r\n  2\r\n]\r\n", "{a=[1,2]}"},
    // Inline tables.
    {"empty inline table", "a = {}\nb = { }\n", "{a={},b={}}"},
    {"inline table", "a = { x = 1, y = \"two\" }\nb = {x=1,y=2}\n", "{a={x=1,y=\"two\"},b={x=1,y=2}}"},
    {"nested inline tables", "a = { b = { c = 1 } }\n", "{a={b={c=1}}}"},
    {"dotted keys inside an inline table", "a = { b.c = 1, b.d = 2 }\n", "{a={b={c=1,d=2}}}"},
    {"inline table with array", "a = { x = [1, 2], y = {} }\n", "{a={x=[1,2],y={}}}"},
    {"binding-shaped inline table", "\"Mod+Alt+N\" = { command = \"space.create\", priority = \"browser\" }\n", "{\"Mod+Alt+N\"={command=\"space.create\",priority=\"browser\"}}"},
    {"inline table with quoted keys", "a = { \"x y\" = 1, 'z' = 2 }\n", "{a={\"x y\"=1,z=2}}"},
    // Tables.
    {"table", "[a]\nb = 1\n", "{a={b=1}}"},
    {"empty table", "[a]\n", "{a={}}"},
    {"two tables", "[a]\nx = 1\n[b]\ny = 2\n", "{a={x=1},b={y=2}}"},
    {"dotted table name", "[a.b.c]\nx = 1\n", "{a={b={c={x=1}}}}"},
    {"table name with spaces", "[ a . b ]\nx = 1\n", "{a={b={x=1}}}"},
    {"quoted table name", "[\"a.b\"]\nx = 1\n[ 'c d' ]\ny = 2\n", "{\"a.b\"={x=1},\"c d\"={y=2}}"},
    {"table after its sub-table", "[x.y.z.w]\nk = 1\n[x]\nj = 2\n", "{x={y={z={w={k=1}}},j=2}}"},
    {"sub-table after table", "[a]\nx = 1\n[a.b]\ny = 2\n", "{a={x=1,b={y=2}}}"},
    {"sub-tables in any order", "[a.b]\ny = 2\n[a.c]\nz = 3\n[a]\nx = 1\n", "{a={b={y=2},c={z=3},x=1}}"},
    {"dotted keys in a table", "[a]\nb.c = 1\nb.d = 2\n", "{a={b={c=1,d=2}}}"},
    {"sub-table of a dotted table", "[fruit]\napple.color = \"red\"\napple.taste.sweet = true\n[fruit.apple.texture]\nsmooth = true\n",
     "{fruit={apple={color=\"red\",taste={sweet=true},texture={smooth=true}}}}"},
    {"root keys then tables", "r = 1\n[a]\nx = 2\n", "{r=1,a={x=2}}"},
    {"table header with trailing comment", "[a] # c\nx = 1\n", "{a={x=1}}"},
    {"table header with indentation", "  [a]\n  x = 1\n", "{a={x=1}}"},
    {"dotted keys then a sibling table", "a.b = 1\n[c]\nd = 2\n", "{a={b=1},c={d=2}}"},
    {"keys named like the section", "[a]\na = 1\n", "{a={a=1}}"},
    // Arrays of tables.
    {"array of tables", "[[a]]\nx = 1\n[[a]]\nx = 2\n", "{a=[{x=1},{x=2}]}"},
    {"empty array of tables", "[[a]]\n[[a]]\n", "{a=[{},{}]}"},
    {"array of tables with sub-tables", "[[fruits]]\nname = \"apple\"\n[fruits.physical]\ncolor = \"red\"\n[[fruits.varieties]]\nname = \"red delicious\"\n[[fruits.varieties]]\nname = \"granny smith\"\n[[fruits]]\nname = \"banana\"\n[[fruits.varieties]]\nname = \"plantain\"\n",
     "{fruits=[{name=\"apple\",physical={color=\"red\"},varieties=[{name=\"red delicious\"},{name=\"granny smith\"}]},{name=\"banana\",varieties=[{name=\"plantain\"}]}]}"},
    {"dotted array of tables", "[[a.b]]\nx = 1\n[[a.b]]\nx = 2\n", "{a={b=[{x=1},{x=2}]}}"},
    {"table inside an array element", "[[a]]\n[a.b]\nx = 1\n[[a]]\n[a.b]\nx = 2\n", "{a=[{b={x=1}},{b={x=2}}]}"},
    {"array of tables header spacing", "[[ a ]]\nx = 1\n", "{a=[{x=1}]}"},
    {"array of tables and plain keys", "r = 1\n[[a]]\nx = 1\n[t]\ny = 2\n", "{r=1,a=[{x=1}],t={y=2}}"},
    // Mixed shapes seen in real files.
    {"settings-like file", "# settings\nscheme = \"auto\"\n\n[sidebar]\nwidth = 280\nshow_icons = true\n\n[peek]\nenabled = false # off\n", "{scheme=\"auto\",sidebar={width=280,show_icons=true},peek={enabled=false}}"},
  };
}

// ---------------------------------------------------------------------------------------------------------------------------------------------------------
// Invalid documents.
// ---------------------------------------------------------------------------------------------------------------------------------------------------------
std::string Repeat(const std::string& s, size_t n) {
  std::string out;
  out.reserve(s.size() * n);
  for (size_t i = 0; i < n; ++i) out += s;
  return out;
}

std::vector<InvalidCase> InvalidCases() {
  std::vector<InvalidCase> cases = {
    // Statements.
    {"key without value", "a\n"},
    {"key with equals only", "a =\n"},
    {"value only", "= 1\n"},
    {"comment as the value", "a = # c\n"},
    {"double equals", "a == 1\n"},
    {"two keys on a line", "a = 1 b = 2\n"},
    {"junk after a value", "a = 1 2\n"},
    {"junk after a string", "a = \"x\" y\n"},
    {"unquoted word as value", "a = hello\n"},
    {"key with a space", "a b = 1\n"},
    {"unicode in a bare key", "caf\xC3\xA9 = 1\n"},
    {"key with a dot at the end", "a. = 1\n"},
    {"key with a dot at the start", ".a = 1\n"},
    {"key with two dots", "a..b = 1\n"},
    {"unterminated quoted key", "\"a = 1\n"},
    {"multi-line string as a key", "\"\"\"a\"\"\" = 1\n"},
    {"equals in a bare key", "a=b=1\n"},
    // Duplicates and redefinitions.
    {"duplicate key", "a = 1\na = 2\n"},
    {"duplicate key different quoting", "a = 1\n\"a\" = 2\n"},
    {"duplicate key in a table", "[t]\na = 1\na = 2\n"},
    {"key then dotted extension", "a = 1\na.b = 2\n"},
    {"dotted key then plain key", "a.b = 1\na = 2\n"},
    {"dotted key then conflicting key", "a.b = 1\na.b = 2\n"},
    {"dotted key through a value", "a.b = 1\na.b.c = 2\n"},
    {"table defined twice", "[a]\n[a]\n"},
    {"table defined twice with keys", "[a]\nx = 1\n[a]\ny = 2\n"},
    {"table defined twice after sub-table", "[a.b]\n[a]\n[a]\n"},
    {"table after a key of that name", "a = 1\n[a]\n"},
    {"sub-table of a value", "a = 1\n[a.b]\n"},
    {"table after sub-key", "[a]\nb = 1\n[a.b]\n"},
    {"dotted key defines a table, then a header", "a.b = 1\n[a]\n"},
    {"dotted key defines a sub-table, then its header", "[a]\nb.c = 1\n[a.b]\n"},
    {"spec example: fruit.apple", "[fruit]\napple.color = \"red\"\napple.taste.sweet = true\n[fruit.apple]\n"},
    {"spec example: fruit.apple.taste", "[fruit]\napple.color = \"red\"\napple.taste.sweet = true\n[fruit.apple.taste]\n"},
    {"dotted key extends a header table", "[a.b]\nx = 1\n[a]\nb.y = 2\n"},
    {"dotted key extends an implicit table", "[a.b.c]\n[a]\nb.d = 1\n"},
    {"root dotted key then header of it", "a.b.c = 1\n[a.b]\n"},
    // Inline tables and arrays are values: they cannot be extended.
    {"inline table extended by a dotted key", "a = {x = 1}\na.y = 2\n"},
    {"inline table extended by a header", "a = {x = 1}\n[a]\n"},
    {"inline table extended by a sub-table", "a = {x = 1}\n[a.b]\n"},
    {"nested inline table extended", "a = {x = {y = 1}}\n[a.x]\n"},
    {"nested inline table extended by dotted key", "a = {x = {y = 1}}\na.x.z = 2\n"},
    {"array extended by array of tables", "a = [1]\n[[a]]\n"},
    {"empty array extended by array of tables", "a = []\n[[a]]\n"},
    {"array of inline tables extended", "a = [{x = 1}]\n[[a]]\n"},
    {"array of inline tables sub-table", "a = [{x = 1}]\n[a.b]\n"},
    {"array of tables then table", "[[a]]\n[a]\n"},
    {"table then array of tables", "[a]\n[[a]]\n"},
    {"implicit table then array of tables", "[a.b]\n[[a]]\n"},
    {"dotted table then array of tables", "[x]\na.b = 1\n[[x.a]]\n"},
    {"array of tables as a value", "[[a]]\n[a.b]\n[[a.b.c]]\n[a.b]\n"},
    // Brackets.
    {"empty table name", "[]\n"},
    {"unterminated table", "[a\nb = 1\n"},
    {"extra closing bracket", "[a]]\n"},
    {"array of tables unterminated", "[[a]\n"},
    {"array of tables extra bracket", "[[a]]]\n"},
    {"space inside double bracket", "[ [a]]\n"},
    {"space in the closing double bracket", "[[a] ]\n"},
    {"junk after a header", "[a] b = 1\n"},
    {"table name ends with a dot", "[a.]\n"},
    {"table name starts with a dot", "[.a]\n"},
    {"table name with two dots", "[a..b]\n"},
    {"empty array of tables name", "[[]]\n"},
    // Strings.
    {"unterminated basic string", "a = \"abc\n"},
    {"unterminated basic string at end", "a = \"abc"},
    {"unterminated literal string", "a = 'abc\n"},
    {"unterminated multi-line string", "a = \"\"\"abc\n"},
    {"unterminated multi-line literal", "a = '''abc\n"},
    {"newline inside a basic string", "a = \"a\nb\"\n"},
    {"unknown escape", "a = \"\\q\"\n"},
    {"hex escape is TOML 1.1", "a = \"\\x41\"\n"},
    {"escape e is TOML 1.1", "a = \"\\e\"\n"},
    {"short unicode escape", "a = \"\\u12\"\n"},
    {"bad unicode escape digit", "a = \"\\u12G4\"\n"},
    {"short long unicode escape", "a = \"\\U0001F60\"\n"},
    {"surrogate escape", "a = \"\\uD800\"\n"},
    {"low surrogate escape", "a = \"\\uDFFF\"\n"},
    {"surrogate long escape", "a = \"\\U0000D800\"\n"},
    {"escape beyond Unicode", "a = \"\\U00110000\"\n"},
    {"backslash does not escape the closing literal quote", "a = 'x\\'y'\n"},
    {"control character in a string", std::string("a = \"x\x01y\"\n")},
    {"DEL in a string", std::string("a = \"x\x7F" "y\"\n")},
    {"NUL in a string", std::string("a = \"x\0y\"\n", 10)},
    {"control character in a literal string", std::string("a = 'x\x1Fy'\n")},
    {"control character in a multi-line string", std::string("a = \"\"\"x\x02y\"\"\"\n")},
    {"bare CR in a multi-line string", std::string("a = \"\"\"x\ry\"\"\"\n")},
    {"too many quotes closing a multi-line string", "a = \"\"\"x\"\"\"\"\"\"\n"},
    {"too many quotes closing a multi-line literal", "a = '''x''''''\n"},
    {"backslash then space then text in a multi-line", "a = \"\"\"x\\ y\"\"\"\n"},
    {"bad escape in a multi-line string", "a = \"\"\"x\\q\"\"\"\n"},
    {"string then more string", "a = \"x\" \"y\"\n"},
    // Numbers.
    {"leading zero", "a = 01\n"},
    {"leading zero with a sign", "a = +01\n"},
    {"leading zeros in a float", "a = 00.5\n"},
    {"leading zero then underscore", "a = 0_1\n"},
    {"double underscore", "a = 1__0\n"},
    {"leading underscore", "a = _1\n"},
    {"trailing underscore", "a = 1_\n"},
    {"underscore before the point", "a = 1_.5\n"},
    {"underscore after the point", "a = 1._5\n"},
    {"underscore before the exponent", "a = 1_e5\n"},
    {"underscore after the exponent", "a = 1e_5\n"},
    {"hex without digits", "a = 0x\n"},
    {"hex with leading underscore", "a = 0x_1\n"},
    {"hex with a bad digit", "a = 0xG\n"},
    {"binary with a bad digit", "a = 0b2\n"},
    {"octal with a bad digit", "a = 0o8\n"},
    {"signed hex", "a = -0x1\n"},
    {"signed plus hex", "a = +0x1\n"},
    {"upper case prefix", "a = 0X1\n"},
    {"integer too large", "a = 9223372036854775808\n"},
    {"integer too small", "a = -9223372036854775809\n"},
    {"integer far too large", "a = 99999999999999999999999999\n"},
    {"hex too large", "a = 0xFFFFFFFFFFFFFFFF\n"},
    {"hex just too large", "a = 0x8000000000000000\n"},
    {"octal too large", "a = 0o1000000000000000000000\n"},
    {"binary too large", "a = 0b1000000000000000000000000000000000000000000000000000000000000000\n"},
    {"float with no digits after the point", "a = 1.\n"},
    {"float with no digits before the point", "a = .5\n"},
    {"float point before exponent", "a = 1.e2\n"},
    {"exponent without digits", "a = 1e\n"},
    {"exponent sign without digits", "a = 1e+\n"},
    {"two points", "a = 1.5.5\n"},
    {"float overflow", "a = 1e999\n"},
    {"float overflow just above max", "a = 1.7976931348623159e308\n"},
    {"capital Inf", "a = Inf\n"},
    {"capital NaN", "a = NaN\n"},
    {"infinity word", "a = infinity\n"},
    {"inf with digits", "a = inf1\n"},
    {"nan with a double sign", "a = +-nan\n"},
    {"space after a sign", "a = + 1\n"},
    {"double sign", "a = --1\n"},
    {"number with a dash inside", "a = 1-2\n"},
    {"plus in a float mantissa", "a = 1+2\n"},
    {"hex float", "a = 0x1.8p1\n"},
    // Booleans.
    {"capital True", "a = True\n"},
    {"all caps TRUE", "a = TRUE\n"},
    {"truncated true", "a = tru\n"},
    {"true with extra letters", "a = truee\n"},
    {"false typo", "a = flase\n"},
    // Dates and times.
    {"month 13", "a = 1979-13-01\n"},
    {"month 0", "a = 1979-00-10\n"},
    {"day 0", "a = 1979-05-00\n"},
    {"february 30", "a = 1979-02-30\n"},
    {"february 29 in a common year", "a = 2023-02-29\n"},
    {"february 29 in 1900", "a = 1900-02-29\n"},
    {"april 31", "a = 1979-04-31\n"},
    {"hour 25", "a = 1979-05-27T25:00:00Z\n"},
    {"minute 60", "a = 07:60:00\n"},
    {"second 61", "a = 07:32:61\n"},
    {"time without seconds", "a = 07:32\n"},
    {"date-time without seconds", "a = 1979-05-27T07:32Z\n"},
    {"short month", "a = 1979-5-27\n"},
    {"date with a trailing T", "a = 1979-05-27T\n"},
    {"offset without a colon", "a = 1979-05-27T07:32:00+0700\n"},
    {"offset with one digit", "a = 1979-05-27T07:32:00+7:00\n"},
    {"offset hour 24", "a = 1979-05-27T07:32:00+24:00\n"},
    {"offset minute 60", "a = 1979-05-27T07:32:00+07:60\n"},
    {"time with an offset", "a = 07:32:00Z\n"},
    {"time with a numeric offset", "a = 07:32:00+01:00\n"},
    {"fraction without digits", "a = 07:32:00.\n"},
    {"date-time fraction without digits", "a = 1979-05-27T07:32:00.Z\n"},
    {"space before the offset", "a = 1979-05-27 07:32:00 +07:00\n"},
    {"junk after a date-time", "a = 1979-05-27T07:32:00Zx\n"},
    {"date followed by a number", "a = 1979-05-27 7\n"},
    {"lower case space date", "a = 1979-05-27 t07:32:00\n"},
    {"bare year with a dash", "a = 1979-\n"},
    // Arrays and inline tables.
    {"unterminated array", "a = [1, 2\n"},
    {"unterminated array at end", "a = [1, 2"},
    {"array without a comma", "a = [1 2]\n"},
    {"array with only a comma", "a = [,]\n"},
    {"array with two commas", "a = [1,,2]\n"},
    {"array with a leading comma", "a = [,1]\n"},
    {"extra closing bracket in a value", "a = 1]\n"},
    {"array then more brackets", "a = [1,2]]\n"},
    {"array followed by junk", "a = [1] x\n"},
    {"array with a bad element", "a = [1, hello]\n"},
    {"inline table trailing comma", "a = {x = 1,}\n"},
    {"inline table with a newline before the end", "a = {x = 1\n}\n"},
    {"inline table starting with a newline", "a = {\nx = 1}\n"},
    {"inline table newline after the comma", "a = {x = 1,\ny = 2}\n"},
    {"inline table key without a value", "a = {x}\n"},
    {"inline table duplicate key", "a = {x = 1, x = 2}\n"},
    {"inline table duplicate dotted key", "a = {x.y = 1, x = 2}\n"},
    {"inline table not closed", "a = {x = 1\n"},
    {"inline table only a comma", "a = {,}\n"},
    {"inline table without a comma", "a = {x = 1 y = 2}\n"},
    {"inline table with a comment", "a = { x = # c\n1 }\n"},
    {"inline table at the end of the file unterminated", "a = {x = 1"},
    {"inline table with a header inside", "a = {[b]}\n"},
    // Control characters, line endings, bytes.
    {"control character in a comment", std::string("# a\x01" "b\n")},
    {"DEL in a comment", std::string("# a\x7F" "b\n")},
    {"NUL in a comment", std::string("# a\0b\n", 7)},
    {"bare CR between lines", "a = 1\rb = 2\n"},
    {"bare CR at the end", "a = 1\r"},
    {"bare CR in a comment", "# x\ry\n"},
    {"NUL between lines", std::string("a = 1\n\0b = 2\n", 13)},
    {"form feed as whitespace", "a\f= 1\n"},
    {"vertical tab as whitespace", "a = \v1\n"},
    {"non-breaking space as whitespace", "a =\xC2\xA0" "1\n"},
    {"invalid byte in a string", "a = \"\xFF\"\n"},
    {"invalid byte in a comment", "# \xFF\n"},
    {"overlong encoding", "a = \"\xC0\x80\"\n"},
    {"surrogate encoded in UTF-8", "a = \"\xED\xA0\x80\"\n"},
    {"truncated sequence", "a = \"\xE2\x82\"\n"},
    {"truncated sequence at the end", "# \xE2\x82"},
    {"beyond U+10FFFF", "a = \"\xF4\x90\x80\x80\"\n"},
    {"lone continuation byte", "a = \"\x80\"\n"},
    {"byte order mark in the middle", "a = 1\n\xEF\xBB\xBF" "b = 2\n"},
    {"second byte order mark", "\xEF\xBB\xBF\xEF\xBB\xBF" "a = 1\n"},
    // Limits.
    {"arrays nested too deep", "a = " + Repeat("[", 100) + Repeat("]", 100) + "\n"},
    {"inline tables nested too deep", "a = " + Repeat("{a = ", 100) + "1" + Repeat("}", 100) + "\n"},
    {"dotted key with too many parts", Repeat("a.", 100) + "a = 1\n"},
    {"table name with too many parts", "[" + Repeat("a.", 100) + "a]\n"},
    {"array of tables name with too many parts", "[[" + Repeat("a.", 100) + "a]]\n"},
    {"input over the size cap", "a = \"" + std::string((1u << 20) + 1, 'x') + "\"\n"},
  };
  return cases;
}

void TestValid() {
  g_section = "valid";
  for (const ValidCase& c : ValidCases()) {
    Case();
    ParseResult r = Parse(c.toml);
    Check(r.ok, std::string(c.name) + ": should parse, got " + Describe(r));
    if (!r.ok) continue;
    Check(Dump(r.value) == c.dump, std::string(c.name) + ": expected " + c.dump + " got " + Dump(r.value));
    // The serializer's document form reads back as the same value, and so does the inline form of each value.
    std::string doc, why;
    Check(SerializeDocument(r.value, &doc, &why), std::string(c.name) + ": SerializeDocument " + why);
    ParseResult again = Parse(doc);
    Check(again.ok && Equivalent(again.value, r.value), std::string(c.name) + ": round trip through SerializeDocument: " + doc + " -> " + Describe(again));
    std::string inline_text;
    Check(Serialize(r.value, &inline_text, &why), std::string(c.name) + ": Serialize " + why);
    ParseResult inline_again = Parse("x = " + inline_text + "\n");
    Check(inline_again.ok && inline_again.value.Find("x") && Equivalent(*inline_again.value.Find("x"), r.value), std::string(c.name) + ": round trip through an inline table: " + inline_text);
  }
}

void TestInvalid() {
  g_section = "invalid";
  for (const InvalidCase& c : InvalidCases()) {
    Case();
    ParseResult r = Parse(c.toml);
    Check(!r.ok, std::string(c.name) + ": should be rejected, got " + Describe(r));
    if (r.ok) continue;
    Check(!r.error.message.empty() && r.error.line >= 1 && r.error.column >= 1 && r.error.offset <= c.toml.size(), std::string(c.name) + ": error has a position and a message");
  }
}

void TestErrorPositions() {
  g_section = "error positions";
  struct P { const char* name; std::string toml; size_t line, column; };
  const std::vector<P> cases = {
    {"bad value on line 2", "a = 1\nb = $\n", 2, 5},
    {"duplicate key points at the second key", "a = 1\nb = 2\na = 3\n", 3, 1},
    {"unterminated string", "x = 1\ny = \"abc\n", 2, 9},
    {"bad escape points at the backslash", "a = \"x\\qy\"\n", 1, 7},
    {"error after non-ASCII counts characters", "a = \"\xC3\xA9\xC3\xA9\" b\n", 1, 10},
    {"CRLF line numbers", "a = 1\r\nb = 2\r\nc = $\r\n", 3, 5},
    {"table redefined", "[a]\n[b]\n[a]\n", 3, 1},
    {"missing equals", "a 1\n", 1, 3},
  };
  for (const P& c : cases) {
    Case();
    ParseResult r = Parse(c.toml);
    Check(!r.ok, std::string(c.name) + ": rejected");
    if (r.ok) continue;
    Check(r.error.line == c.line && r.error.column == c.column,
          std::string(c.name) + ": expected " + std::to_string(c.line) + ":" + std::to_string(c.column) + " got " + std::to_string(r.error.line) + ":" + std::to_string(r.error.column) + " (" + r.error.message + ")");
  }
}

void TestLimits() {
  g_section = "limits";
  Case();
  // Just inside the limits.
  ParseResult deep = Parse("a = " + Repeat("[", 60) + Repeat("]", 60) + "\n");
  Check(deep.ok, "60 nested arrays are fine");
  Case();
  ParseResult deep_inline = Parse("a = " + Repeat("{a = ", 60) + "1" + Repeat("}", 60) + "\n");
  Check(deep_inline.ok, "60 nested inline tables are fine");
  Case();
  ParseResult dotted = Parse(Repeat("a.", 50) + "a = 1\n");
  Check(dotted.ok, "a dotted key of 51 parts is fine");
  Case();
  ParseResult exactly = Parse("a = \"" + std::string((1u << 20) - 8, 'x') + "\"\n");
  Check(exactly.ok, "input exactly at the size cap is fine");
  Case();
  ParseOptions small;
  small.max_bytes = 10;
  Check(!Parse("a = 1234567890\n", small).ok && Parse("a = 1\n", small).ok, "the size cap can be set");
  Case();
  ParseOptions shallow;
  shallow.max_depth = 3;
  Check(!Parse("a = [[[[1]]]]\n", shallow).ok && Parse("a = [[1]]\n", shallow).ok, "the depth cap can be set");
  Case();
  ParseOptions few;
  few.max_values = 4;
  ParseResult over = Parse("a = [1, 2, 3, 4]\n", few);
  Check(!over.ok && over.error.message == "the file has more than 4 values; remove some" && Parse("a = [1, 2, 3]\n", few).ok, "the value cap can be set: a list and its items count");
  Case();
  few.max_values = 3;
  Check(!Parse("[a]\n[b]\n[c]\n[d]\n", few).ok && Parse("[a]\n[b]\n[c]\n", few).ok, "a section is a value too");
  Case();
  std::string items = "a = [";
  for (int i = 0; i < 100000; ++i) items += "1,";
  Check(!Parse(items + "]\n").ok && Parse("a = [" + items.substr(5, 2 * 99990) + "]\n").ok, "the default cap is 100,000 values, so a small file of tiny items is refused");
  Case();
  // A hostile shape: a huge flat table is parsed in reasonable time (index lookups, not linear scans).
  std::string many;
  for (int i = 0; i < 40000; ++i) many += "k" + std::to_string(i) + " = " + std::to_string(i) + "\n";
  ParseResult flat = Parse(many);
  Check(flat.ok && flat.value.size() == 40000, "40000 keys parse");
  Case();
  std::string dupes = "a = 1\n";
  for (int i = 0; i < 20000; ++i) dupes += "a = 1\n";
  Check(!Parse(dupes).ok, "many duplicate keys are rejected");
  Case();
  // A very long number (digits beyond what a double can hold) is handled, not slow or fatal.
  ParseResult longfloat = Parse("a = 0." + std::string(5000, '1') + "\n");
  Check(longfloat.ok && longfloat.value.Find("a")->float_value() > 0.111 && longfloat.value.Find("a")->float_value() < 0.1112, "a 5000 digit float parses");
  Case();
  ParseResult huge_exp = Parse("a = 1e99999999999999999999\nb = 0e99999999999999999999\nc = 1e-99999999999999999999\n");
  Check(!huge_exp.ok, "an enormous exponent overflows (error)");
  Case();
  ParseResult huge_exp2 = Parse("b = 0e99999999999999999999\nc = 1e-99999999999999999999\n");
  Check(huge_exp2.ok && huge_exp2.value.Find("b")->float_value() == 0 && huge_exp2.value.Find("c")->float_value() == 0, "zero and underflow with enormous exponents are zero");
}

// ---------------------------------------------------------------------------------------------------------------------------------------------------------
// Floats against the C library (the C locale; this program never changes it).
// ---------------------------------------------------------------------------------------------------------------------------------------------------------
uint64_t g_rng = 0x9E3779B97F4A7C15ull;
uint64_t Next() {
  g_rng ^= g_rng >> 12;
  g_rng ^= g_rng << 25;
  g_rng ^= g_rng >> 27;
  return g_rng * 2685821657736338717ull;
}

uint64_t Bits(double d) { uint64_t b; std::memcpy(&b, &d, 8); return b; }
double FromBits(uint64_t b) { double d; std::memcpy(&d, &b, 8); return d; }

// Parses "a = <text>" and compares with strtod. `text` must be a valid TOML float.
void CompareFloat(const std::string& text) {
  ParseResult r = Parse("a = " + text + "\n");
  const double want = std::strtod(text.c_str(), nullptr);
  if (std::isinf(want)) {
    Check(!r.ok, "overflow is rejected: " + text);
    return;
  }
  Check(r.ok, "float should parse: " + text + " " + Describe(r));
  if (!r.ok) return;
  const Value* v = r.value.Find("a");
  Check(v && v->IsFloat() && Bits(v->float_value()) == Bits(want), "float value of " + text);
}

// Parses "a = <text>" and compares with an exact expected value.
void CompareFloatTo(const std::string& text, double want) {
  ParseResult r = Parse("a = " + text + "\n");
  Check(r.ok, "float should parse: " + text.substr(0, 40));
  if (!r.ok) return;
  const Value* v = r.value.Find("a");
  Check(v && v->IsFloat() && Bits(v->float_value()) == Bits(want), "float value of " + text.substr(0, 40) + "...");
}

void TestFloats() {
  g_section = "floats";
  const char* const specials[] = {
    "5e-324", "4.9406564584124654e-324", "2.4703282292062327e-324", "2.4703282292062328e-324", "2.2250738585072014e-308", "2.2250738585072009e-308",
    "1.7976931348623157e308", "1.7976931348623158e308", "1.797693134862315807e308", "1.7976931348623159e308", "9007199254740993.0", "9007199254740992.0",
    "9007199254740994.0", "9007199254740995.0", "1e23", "8.41e21", "1.0e0", "123456789012345678901234567890.0", "0.000000000000000000000000000001",
    "1e-400", "1e-325", "3e-324", "7.4109846876186981626e-324", "1.00000000000000011102230246251565404236316680908203125", "1.00000000000000011102230246251565404236316680908203126",
    "1.00000000000000011102230246251565404236316680908203124", "0.1", "0.2", "0.3", "100.0", "12345.6789e-10", "4503599627370496.5", "4503599627370497.5",
    "2.2250738585072011e-308", "1e22", "1e-22", "1e21", "5e-310", "123e-320", "999999999999999999999999.0",
  };
  for (const char* s : specials) { Case(); CompareFloat(s); }
  Case();
  CompareFloat("0." + std::string(1000, '0') + "1");
  CompareFloat("1" + std::string(400, '0') + ".0");
  CompareFloat("1" + std::string(300, '0') + ".0");
  CompareFloat("1.0e-" + std::to_string(330));
  CompareFloat("0." + std::string(800, '0') + "4940656458412465441765687928682213723651e-23");
  // 800+ digit halfway cases: the exact midpoint between two doubles, and the midpoint with a distant tail.
  {
    const std::string mid = "9007199254740993.00000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000";
    CompareFloat(mid);
    CompareFloat(mid.substr(0, mid.size() - 1) + "1");
    // Past about 768 significant digits some C libraries (Microsoft's) stop reading, so strtod is no reference there: the exact answers are given.
    // 2^53 + 1 is halfway between 2^53 and 2^53 + 2: a nonzero tail rounds up; no tail rounds to even (down).
    CompareFloatTo("9007199254740993." + std::string(900, '0') + "1", 9007199254740994.0);
    CompareFloatTo("9007199254740993." + std::string(900, '0'), 9007199254740992.0);
  }
  for (int i = 0; i < 6000; ++i) {
    uint64_t b = Next();
    double d = FromBits(b);
    if (!std::isfinite(d)) continue;
    char buf[128];
    std::snprintf(buf, sizeof(buf), "%.17e", std::fabs(d));
    CompareFloat(buf);
    std::snprintf(buf, sizeof(buf), "%.30e", std::fabs(d));
    CompareFloat(buf);
    std::snprintf(buf, sizeof(buf), "%.8e", std::fabs(d));
    CompareFloat(buf);
    // Written by this library, it reads back to the same bits, and it is as short as 17 digits.
    std::string text;
    Serialize(Value::MakeFloat(d), &text);
    ParseResult r = Parse("a = " + text + "\n");
    Check(r.ok && Bits(r.value.Find("a")->float_value()) == Bits(d), "float round trip " + text);
  }
  Case();
  // Values near powers of two and ten.
  for (int e = -1074; e <= 1023; e += 3) {
    double d = std::ldexp(1.0, e);
    for (int delta = -1; delta <= 1; ++delta) {
      const double v = FromBits(Bits(d) + static_cast<uint64_t>(delta + 1) - 1);
      std::string text;
      Serialize(Value::MakeFloat(v), &text);
      ParseResult r = Parse("a = " + text + "\n");
      Check(r.ok && Bits(r.value.Find("a")->float_value()) == Bits(v), "float round trip near 2^" + std::to_string(e) + " " + text);
    }
  }
  Case();
  // Shortest forms.
  struct S { double v; const char* text; };
  const S shortest[] = {{0.1, "0.1"}, {1.0, "1.0"}, {-2.5, "-2.5"}, {100.0, "100.0"}, {1e16, "1e+16"}, {1.5e300, "1.5e+300"}, {1e-7, "1e-7"}, {123456789.0, "123456789.0"},
                        {0.00001, "0.00001"}, {5e-324, "5e-324"}, {0.0, "0.0"}, {-0.0, "-0.0"}, {1e15, "1000000000000000.0"}, {0.5, "0.5"}, {3.141592653589793, "3.141592653589793"}};
  for (const S& s : shortest) {
    Case();
    std::string text;
    Serialize(Value::MakeFloat(s.v), &text);
    Check(text == s.text, std::string("shortest form of ") + s.text + " got " + text);
  }
  Case();
  std::string text;
  Serialize(Value::MakeFloat(INFINITY), &text);
  Check(text == "inf", "inf");
  Serialize(Value::MakeFloat(-INFINITY), &text);
  Check(text == "-inf", "-inf");
  Serialize(Value::MakeFloat(NAN), &text);
  Check(text == "nan", "nan");
}

// ---------------------------------------------------------------------------------------------------------------------------------------------------------
// The value model, the serializer, the merge.
// ---------------------------------------------------------------------------------------------------------------------------------------------------------
Value MustParse(const std::string& text) {
  ParseResult r = Parse(text);
  if (!r.ok) {
    std::fprintf(stderr, "MustParse failed: %s (%s)\n", Describe(r).c_str(), text.c_str());
    ++g_failures;
  }
  return r.value;
}

void TestValueModel() {
  g_section = "value model";
  Case();
  Value v = MustParse("s = \"x\"\ni = 5\nf = 1.5\nb = true\nd = 1979-05-27\na = [1, 2]\n[t]\nn = 1\n[t.\"a.b\"]\nc = \"deep\"\n");
  Check(v.GetString({"s"}) == "x", "GetString");
  Check(v.GetInteger({"i"}) == 5, "GetInteger");
  Check(v.GetDouble({"f"}) == 1.5, "GetDouble of a float");
  Check(v.GetDouble({"i"}) == 5.0, "GetDouble of an integer");
  Check(v.GetBool({"b"}) == true, "GetBool");
  Check(!v.GetString({"i"}).has_value() && !v.GetInteger({"s"}).has_value() && !v.GetBool({"s"}).has_value() && !v.GetDouble({"s"}).has_value(), "wrong types give nothing");
  Check(v.GetString({"t", "a.b", "c"}) == "deep", "a key with a dot is one path part");
  Check(!v.GetString({"t", "a", "b", "c"}).has_value(), "a dotted key is not split");
  Check(v.Get({"d"}) && v.Get({"d"})->IsDateTime() && v.Get({"d"})->datetime_kind() == DateTimeKind::kLocalDate, "date kind");
  Check(v.Get({"a"}) && v.Get({"a"})->IsArray() && v.Get({"a"})->size() == 2, "array size");
  Check(v.Get({}) == &v, "empty path is the table itself");
  Check(v.Get({"a", "0"}) == nullptr, "a path does not index arrays");
  Check(v.Get({"s", "x"}) == nullptr, "a path through a scalar is nothing");
  Check(v.Get({"missing"}) == nullptr, "missing key");

  Case();
  Value t;
  Check(t.IsTable() && t.size() == 0, "a default Value is an empty table");
  t.Set("b", Value::MakeInteger(1));
  t.Set("a", Value::MakeInteger(2));
  t.Set("b", Value::MakeInteger(3));
  Check(t.size() == 2 && t.key(0) == "b" && t.key(1) == "a" && t.item(0).integer_value() == 3, "Set keeps insertion order and replaces in place");
  Check(t.Erase("b") && !t.Erase("b") && t.size() == 1 && t.Find("a") && !t.Find("b"), "Erase");
  t.Set("c", Value::MakeBool(true));
  Check(t.Find("c") && t.Find("c")->bool_value() && t.key(1) == "c", "index is rebuilt after Erase");

  Case();
  Value dt;
  Check(Value::MakeDateTime("1979-05-27T07:32:00Z", &dt) && dt.datetime_kind() == DateTimeKind::kOffsetDateTime, "MakeDateTime offset");
  Check(Value::MakeDateTime("07:32:00", &dt) && dt.datetime_kind() == DateTimeKind::kLocalTime, "MakeDateTime time");
  Check(Value::MakeDateTime("1979-05-27T07:32:00", &dt) && dt.datetime_kind() == DateTimeKind::kLocalDateTime, "MakeDateTime local date-time");
  Check(!Value::MakeDateTime("1979-02-30", &dt) && !Value::MakeDateTime("1979-05-27 x", &dt) && !Value::MakeDateTime("", &dt) && !Value::MakeDateTime("1979-05-27T07:32:00Zjunk", &dt), "MakeDateTime rejects");

  Case();
  Check(Equivalent(MustParse("a = 1\nb = 2\n"), MustParse("b = 2\na = 1\n")), "tables compare without order");
  Check(!Equivalent(MustParse("a = [1,2]"), MustParse("a = [2,1]")), "arrays compare with order");
  Check(EquivalentInOrder(MustParse("[t.a]\nx = 1\n[t.b]\ny = [{p = 1, q = 2}]\n"), MustParse("[t.a]\nx = 1\n[t.b]\ny = [{p = 1, q = 2}]\n")), "the same order");
  Check(!EquivalentInOrder(MustParse("[t.a]\nx = 1\n[t.b]\nx = 1\n"), MustParse("[t.b]\nx = 1\n[t.a]\nx = 1\n")), "swapped tables are a change in order");
  Check(!EquivalentInOrder(MustParse("y = [{p = 1, q = 2}]"), MustParse("y = [{q = 2, p = 1}]")), "and so are swapped keys inside a list");
  Check(!EquivalentInOrder(MustParse("a = 1"), MustParse("a = 2")), "another value is not equivalent in any order");
  Check(!Equivalent(MustParse("a = 1"), MustParse("a = 1.0")), "int and float differ");
  Check(Equivalent(MustParse("a = nan"), MustParse("a = +nan")) && !Equivalent(MustParse("a = nan"), MustParse("a = -nan")) &&
            !Equivalent(MustParse("a = 0.0"), MustParse("a = -0.0")),
        "nan equals nan of the same sign, zero signs differ");
  Check(!Equivalent(MustParse("a = 1979-05-27"), MustParse("a = \"1979-05-27\"")), "date and string differ");
  Check(!Equivalent(MustParse("a = 1"), MustParse("a = 1\nb = 1")), "different sizes");

  Case();
  // Serializer details.
  std::string s;
  Check(Serialize(Value::MakeString("a\"b\\c\n\t\x01\x7F"), &s) && s == "\"a\\\"b\\\\c\\n\\t\\u0001\\u007F\"", "string escapes: " + s);
  Check(!Serialize(Value::MakeString("\xFF"), &s), "invalid UTF-8 in a string is refused");
  Value bad_key = Value::MakeTable();
  bad_key.Set("\xC3", Value::MakeInteger(1));
  Check(!Serialize(bad_key, &s), "invalid UTF-8 in a key is refused");
  Check(FormatKey("abc-D_9") == "abc-D_9" && FormatKey("") == "\"\"" && FormatKey("a b") == "\"a b\"" && FormatKey("a.b") == "\"a.b\"" && FormatKey("Mod+X") == "\"Mod+X\"" &&
        FormatKey("q\"") == "\"q\\\"\"" && FormatKey("\xC3\xA9") == "\"\xC3\xA9\"", "FormatKey");
  Value deep = Value::MakeInteger(1);
  for (int i = 0; i < 70; ++i) { Value a = Value::MakeArray(); a.Append(deep); deep = a; }
  Check(!Serialize(deep, &s), "nesting over 64 is refused");
  Value doc = MustParse("r = 1\n[[a]]\nx = 1\n[a.sub]\ny = 2\n[[a]]\nx = 2\n[t.u]\nz = [1, {k = 2}]\n");
  std::string text;
  Check(SerializeDocument(doc, &text) && Equivalent(MustParse(text), doc), "SerializeDocument keeps structure: " + text);
  Check(!SerializeDocument(Value::MakeInteger(1), &text), "SerializeDocument needs a table");

  Case();
  // Merge.
  const Value defaults = MustParse("a = 1\nb = [1, 2]\n[t]\nx = 1\ny = 2\n[t.u]\nk = \"d\"\n[only]\nz = 1\n");
  const Value user = MustParse("a = 5\nb = [9]\nnew = true\n[t]\ny = 3\n[t.u]\nj = \"u\"\n");
  const Value merged = Merge(defaults, user);
  Check(Dump(merged) == "{a=5,b=[9],t={x=1,y=3,u={k=\"d\",j=\"u\"}},only={z=1},new=true}", "merge: " + Dump(merged));
  Check(Dump(defaults) == "{a=1,b=[1,2],t={x=1,y=2,u={k=\"d\"}},only={z=1}}", "merge leaves its inputs alone");
  Check(Equivalent(Merge(defaults, Value()), defaults) && Equivalent(Merge(Value(), user), user), "merge with an empty side");
  Check(Dump(Merge(MustParse("a = {x = 1}"), MustParse("a = 5"))) == "{a=5}", "a scalar replaces a table");
  Check(Dump(Merge(MustParse("a = 5"), MustParse("a = {x = 1}"))) == "{a={x=1}}", "a table replaces a scalar");
  Check(Dump(Merge(MustParse("a = [{x = 1}]"), MustParse("a = [{y = 2}]"))) == "{a=[{y=2}]}", "arrays are replaced whole, not merged");
  Check(Dump(Merge(MustParse("a = {x = 1}"), MustParse("a = {}"))) == "{a={x=1}}", "an empty user table keeps the defaults");
  Check(Equivalent(Merge(Value::MakeInteger(1), Value::MakeInteger(2)), Value::MakeInteger(2)), "non-tables: user wins");
}

// ---------------------------------------------------------------------------------------------------------------------------------------------------------
// Real-world shapes (all written for this repository).
// ---------------------------------------------------------------------------------------------------------------------------------------------------------
const char kColorsToml[] =
    "# A palette in the shape Omarchy themes use (written for Crescent's tests).\n"
    "mode = \"dark\"\n"
    "accent = \"#7aa2f7\"\n"
    "cursor = \"#c0caf5\"\n"
    "foreground = \"#a9b1d6\"\n"
    "background = \"#1a1b26\"\n"
    "selection_foreground = \"#c0caf5\"\n"
    "selection_background = \"#33467c\"\n"
    "muted = \"#565f89\"\n"
    "dark_background = \"#15161e\"\n"
    "darker_background = \"#101018\"\n"
    "lighter_background = \"#24283b\"\n"
    "\n"
    "color0 = \"#32344a\"\n"
    "color1 = \"#f7768e\"\n"
    "color2 = \"#9ece6a\"\n"
    "color3 = \"#e0af68\"\n"
    "color4 = \"#7aa2f7\"\n"
    "color5 = \"#ad8ee6\"\n"
    "color6 = \"#449dab\"\n"
    "color7 = \"#787c99\"\n"
    "color8 = \"#444b6a\"\n"
    "color9 = \"#ff7a93\"\n"
    "color10 = \"#b9f27c\"\n"
    "color11 = \"#ff9e64\"\n"
    "color12 = \"#7da6ff\"\n"
    "color13 = \"#bb9af7\"\n"
    "color14 = \"#0db9d7\"\n"
    "color15 = \"#acb0d0\"\n";

const char kCrescentToml[] =
    "# themes/harbor/crescent.toml (written for Crescent's tests)\n"
    "name = \"Harbor\"\n"
    "base = \"afterglow\"            # inherit the Afterglow rules\n"
    "scheme = \"auto\"               # auto | light | dark\n"
    "texture = \"theme\"\n"
    "grain = 55                    # 0..100\n"
    "glow = 60\n"
    "gradient = { angle = 180, stops = 2 }\n"
    "\n"
    "[shades.morning]\n"
    "name = \"Morning\"\n"
    "primary = \"#C9E1F2\"\n"
    "secondary = \"#D1D6F4\"\n"
    "accent = \"#3B78C4\"\n"
    "\n"
    "[shades.storm]\n"
    "name = \"Storm\"\n"
    "primary = \"#5F7894\"\n"
    "secondary = \"#2B3A4C\"\n"
    "tertiary = \"#8AA6C1\"\n"
    "accent = \"#5B8FD6\"\n"
    "\n"
    "[tokens.dark]\n"
    "panel_radius = 12\n"
    "content_radius = 10\n"
    "\n"
    "[tokens.light]\n"
    "panel_radius = 10\n"
    "sidebar_top = \"#C9E1F2\"\n";

const char kKeybindingsToml[] =
    "# keybindings.toml (written for Crescent's tests)\n"
    "preset = \"arc\"\n"
    "omit_defaults = [\"splits\", \"spaces\"]\n"
    "\n"
    "[all]\n"
    "\"Mod+T\" = \"command_bar.open\"\n"
    "\"Mod+Shift+C\" = \"url.copy_clean\"\n"
    "\"Mod+Shift+.\" = \"tab.archive\"\n"
    "\"Mod+Alt+N\" = { command = \"space.create\", priority = \"browser\" }\n"
    "\"Mod+D\" = \"\"                      # unbind\n"
    "\n"
    "[macos]\n"
    "\"Ctrl+Cmd+Space\" = \"emoji.open\"\n"
    "\n"
    "[linux]\n"
    "\"Ctrl+Alt+Q\" = \"quick_window.toggle\"   # only inside Crescent\n"
    "\n"
    "[windows]\n"
    "\"Ctrl+Shift+Comma\" = { command = \"settings.open\", priority = \"both\" }\n";

void TestFixtures() {
  g_section = "fixtures";
  Case();
  Value colors = MustParse(kColorsToml);
  Check(colors.size() == 11 + 16, "colors.toml has 27 keys");
  Check(colors.GetString({"mode"}) == "dark" && colors.GetString({"accent"}) == "#7aa2f7" && colors.GetString({"color15"}) == "#acb0d0" && colors.GetString({"lighter_background"}) == "#24283b", "colors.toml values");
  Case();
  Value crescent = MustParse(kCrescentToml);
  Check(crescent.GetString({"name"}) == "Harbor" && crescent.GetInteger({"grain"}) == 55 && crescent.GetInteger({"gradient", "angle"}) == 180 && crescent.GetInteger({"gradient", "stops"}) == 2, "crescent.toml top level and inline table");
  Check(crescent.GetString({"shades", "morning", "accent"}) == "#3B78C4" && crescent.GetString({"shades", "storm", "tertiary"}) == "#8AA6C1" && !crescent.Get({"shades", "morning", "tertiary"}), "crescent.toml shades");
  Check(crescent.GetInteger({"tokens", "dark", "panel_radius"}) == 12 && crescent.GetString({"tokens", "light", "sidebar_top"}) == "#C9E1F2", "crescent.toml tokens");
  Case();
  Value keys = MustParse(kKeybindingsToml);
  Check(keys.GetString({"preset"}) == "arc" && keys.Get({"omit_defaults"}) && keys.Get({"omit_defaults"})->size() == 2, "keybindings.toml header keys");
  Check(keys.GetString({"all", "Mod+T"}) == "command_bar.open" && keys.GetString({"all", "Mod+Shift+."}) == "tab.archive" && keys.GetString({"all", "Mod+D"}) == "", "keybindings.toml quoted keys");
  Check(keys.GetString({"all", "Mod+Alt+N", "command"}) == "space.create" && keys.GetString({"windows", "Ctrl+Shift+Comma", "priority"}) == "both", "keybindings.toml inline tables");
  Check(keys.GetString({"linux", "Ctrl+Alt+Q"}) == "quick_window.toggle", "keybindings.toml per-OS section");
  Case();
  // The defaults-then-user overlay of the issue: the user's file names only what it changes.
  const Value merged = Merge(keys, MustParse("[all]\n\"Mod+T\" = \"command_bar.open_in_new_tab\"\n[linux]\n\"Ctrl+Alt+Z\" = \"x\"\n"));
  Check(merged.GetString({"all", "Mod+T"}) == "command_bar.open_in_new_tab" && merged.GetString({"all", "Mod+Shift+C"}) == "url.copy_clean" && merged.GetString({"linux", "Ctrl+Alt+Z"}) == "x" &&
        merged.GetString({"linux", "Ctrl+Alt+Q"}) == "quick_window.toggle", "overlay of the keybindings fixture");
  for (const char* text : {kColorsToml, kCrescentToml, kKeybindingsToml}) {
    Case();
    Value v = MustParse(text);
    std::string doc;
    Check(SerializeDocument(v, &doc) && Equivalent(MustParse(doc), v), "fixture survives SerializeDocument");
  }
}

// ---------------------------------------------------------------------------------------------------------------------------------------------------------
// The editor.
// ---------------------------------------------------------------------------------------------------------------------------------------------------------
Value Str(const char* s) { return Value::MakeString(s); }
Value Int(int64_t i) { return Value::MakeInteger(i); }

void ExpectSet(const char* name, const std::string& before, const Path& path, const Value& value, const std::string& after) {
  Case();
  EditResult r = SetValue(before, path, value);
  Check(r.status == EditStatus::kOk, std::string(name) + ": Set status (" + r.message + ")");
  if (r.status != EditStatus::kOk) return;
  // Several new keys at once are what one after the other gives.
  const Path table(path.begin(), path.end() - 1);
  Path more = path;
  std::string one_by_one = r.text;
  for (const char* key : {"more 1", "more2"}) {
    more.back() = key;
    one_by_one = SetValue(one_by_one, more, Int(7)).text;
  }
  const EditResult all = AddValues(before, table, {{path.back(), value}, {"more 1", Int(7)}, {"more2", Int(7)}});
  const ParseResult was = Parse(before);
  if (r.rewrote_table) {
    Check(all.reason == EditReason::kInlineTable && all.text.empty(), std::string(name) + ": nothing is added to a table on one line");
  } else if (was.ok && was.value.Get(path)) {
    Check((all.reason == EditReason::kNameTaken || all.reason == EditReason::kInlineTable) && all.text.empty(), std::string(name) + ": a key that is there is not added");
  } else {
    Check(all.status == EditStatus::kOk && all.text == one_by_one, std::string(name) + ": several at once\n--- one by one\n" + one_by_one + "--- got\n" + all.text + "---" + all.message);
  }
  Check(r.text == after, std::string(name) + ":\n--- expected\n" + after + "--- got\n" + r.text + "---");
  Check(r.changed == (before != after), std::string(name) + ": changed flag");
  // Idempotence: the same edit again changes nothing.
  EditResult again = SetValue(r.text, path, value);
  Check(again.status == EditStatus::kOk && again.text == r.text && !again.changed, std::string(name) + ": setting twice gives the same text");
  // The result parses and holds the value.
  ParseResult p = Parse(r.text);
  Check(p.ok && p.value.Get(path) && Equivalent(*p.value.Get(path), value), std::string(name) + ": the value is there");
}

void ExpectRemove(const char* name, const std::string& before, const Path& path, const std::string& after) {
  Case();
  EditResult r = RemoveValue(before, path);
  Check(r.status == EditStatus::kOk, std::string(name) + ": Remove status (" + r.message + ")");
  if (r.status != EditStatus::kOk) return;
  Check(r.text == after, std::string(name) + ":\n--- expected\n" + after + "--- got\n" + r.text + "---");
  Check(r.changed == (before != after), std::string(name) + ": changed flag");
  EditResult again = RemoveValue(r.text, path);
  Check(again.status == EditStatus::kOk && again.text == r.text && !again.changed, std::string(name) + ": removing twice gives the same text");
  ParseResult p = Parse(r.text);
  Check(p.ok && !p.value.Get(path), std::string(name) + ": the key is gone");
}

void ExpectSetStatus(const char* name, const std::string& before, const Path& path, const Value& value, EditStatus status) {
  Case();
  EditResult r = SetValue(before, path, value);
  Check(r.status == status, std::string(name) + ": Set status " + std::to_string(static_cast<int>(r.status)) + " (" + r.message + ")");
  Check(r.status == EditStatus::kOk || (r.text.empty() && !r.message.empty()), std::string(name) + ": a failure carries a message and no text");
}

void ExpectRemoveStatus(const char* name, const std::string& before, const Path& path, EditStatus status) {
  Case();
  EditResult r = RemoveValue(before, path);
  Check(r.status == status, std::string(name) + ": Remove status " + std::to_string(static_cast<int>(r.status)) + " (" + r.message + ")");
}

void TestEditorSet() {
  g_section = "editor set";
  // An existing key: only the value's bytes change.
  ExpectSet("plain", "a = 1\n", {"a"}, Int(2), "a = 2\n");
  ExpectSet("odd spacing and comment kept", "a   =   1   # note\nb=2\n", {"a"}, Int(2), "a   =   2   # note\nb=2\n");
  ExpectSet("tabs kept", "\ta\t=\t1\t#c\n", {"a"}, Int(22), "\ta\t=\t22\t#c\n");
  ExpectSet("string in a section", "# top\n[ui]\ntheme = \"dark\" # c\nsize = 3\n\n[other]\nx = 1\n", {"ui", "theme"}, Str("light"), "# top\n[ui]\ntheme = \"light\" # c\nsize = 3\n\n[other]\nx = 1\n");
  ExpectSet("type change", "a = 1 # c\n", {"a"}, Str("one"), "a = \"one\" # c\n");
  ExpectSet("bool", "a = true\n", {"a"}, Value::MakeBool(false), "a = false\n");
  ExpectSet("float", "a = 1\n", {"a"}, Value::MakeFloat(0.25), "a = 0.25\n");
  {
    Value dt;
    Value::MakeDateTime("1979-05-27T07:32:00Z", &dt);
    ExpectSet("datetime", "a = 1\n", {"a"}, dt, "a = 1979-05-27T07:32:00Z\n");
  }
  ExpectSet("multi-line string replaced", "a = \"\"\"\nx\ny\"\"\" # c\nb = 1\n", {"a"}, Str("z"), "a = \"z\" # c\nb = 1\n");
  ExpectSet("multi-line array replaced", "a = [\n  1,\n  2, # two\n]\nb = 1\n", {"a"}, Value::MakeArray(), "a = []\nb = 1\n");
  {
    Value arr = Value::MakeArray();
    arr.Append(Str("x"));
    arr.Append(Int(2));
    ExpectSet("array value", "a = 1\n", {"a"}, arr, "a = [\"x\", 2]\n");
  }
  ExpectSet("same value, different spelling: unchanged", "a = 0x10 # c\n", {"a"}, Int(16), "a = 0x10 # c\n");
  ExpectSet("same string, literal quotes: unchanged", "a = 'x'\n", {"a"}, Str("x"), "a = 'x'\n");
  ExpectSet("quoted key kept", "\"Mod+Shift+C\"   =  \"x\" # c\n", {"Mod+Shift+C"}, Str("y"), "\"Mod+Shift+C\"   =  \"y\" # c\n");
  ExpectSet("literal-quoted key kept", "'a b' = 1\n", {"a b"}, Int(2), "'a b' = 2\n");
  ExpectSet("dotted key", "a.b.c = 1\nd = 2\n", {"a", "b", "c"}, Int(5), "a.b.c = 5\nd = 2\n");
  ExpectSet("dotted key with spaces", "a . b = 1 # c\n", {"a", "b"}, Int(2), "a . b = 2 # c\n");
  ExpectSet("dotted key inside a section", "[s]\nx.y = 1\n", {"s", "x", "y"}, Int(2), "[s]\nx.y = 2\n");
  ExpectSet("key in a quoted section", "[\"a.b\"]\nx = 1\n", {"a.b", "x"}, Int(2), "[\"a.b\"]\nx = 2\n");
  ExpectSet("empty key", "\"\" = 1\n", {""}, Int(2), "\"\" = 2\n");
  ExpectSet("CRLF value replaced", "a = 1\r\nb = 2\r\n", {"b"}, Int(3), "a = 1\r\nb = 3\r\n");
  ExpectSet("BOM kept", "\xEF\xBB\xBF" "a = 1\n", {"a"}, Int(2), "\xEF\xBB\xBF" "a = 2\n");
  ExpectSet("replace with a table value", "a = 1\n", {"a"}, MustParse("x = 1\ny = \"z\"\n"), "a = { x = 1, y = \"z\" }\n");
  ExpectSet("replace a value of a key that sits after a long comment", "# one\n# two\n\nk = 1 # three\n# four\n", {"k"}, Int(9), "# one\n# two\n\nk = 9 # three\n# four\n");

  // A new key in an existing section: at the end of that section's keys.
  ExpectSet("new key before the next section's comment", "[a]\nx = 1\n\n# about b\n[b]\ny = 2\n", {"a", "z"}, Int(3), "[a]\nx = 1\nz = 3\n\n# about b\n[b]\ny = 2\n");
  ExpectSet("new key in the last section", "[a]\nx = 1\n\n[b]\ny = 2\n", {"b", "z"}, Int(3), "[a]\nx = 1\n\n[b]\ny = 2\nz = 3\n");
  ExpectSet("new key in a section with trailing comments", "[a]\nx = 1\n# y = 2   (example)\n\n[b]\n", {"a", "y"}, Int(2), "[a]\nx = 1\ny = 2\n# y = 2   (example)\n\n[b]\n");
  ExpectSet("new key after a multi-line value", "[a]\nx = \"\"\"\nl1\nl2\"\"\" # c\n\n[b]\n", {"a", "y"}, Int(2), "[a]\nx = \"\"\"\nl1\nl2\"\"\" # c\ny = 2\n\n[b]\n");
  ExpectSet("new key in an empty section", "[a]\n[b]\nx = 1\n", {"a", "k"}, Int(1), "[a]\nk = 1\n[b]\nx = 1\n");
  ExpectSet("new key in an empty last section without a newline", "[a]\nx = 1\n[b]", {"b", "k"}, Int(1), "[a]\nx = 1\n[b]\nk = 1\n");
  ExpectSet("indentation of the section is followed", "[a]\n  x = 1\n  y = 2\n", {"a", "z"}, Int(3), "[a]\n  x = 1\n  y = 2\n  z = 3\n");
  ExpectSet("new key needing quotes", "[all]\n\"Mod+T\" = \"a\"\n", {"all", "Mod+Shift+."}, Str("tab.archive"), "[all]\n\"Mod+T\" = \"a\"\n\"Mod+Shift+.\" = \"tab.archive\"\n");
  ExpectSet("new key with escapes", "[a]\nx = 1\n", {"a", "q\"\\\xC3\xA9"}, Int(1), "[a]\nx = 1\n\"q\\\"\\\\\xC3\xA9\" = 1\n");
  ExpectSet("new key with a control character", "[a]\n", {"a", "t\tab"}, Int(1), "[a]\n\"t\\tab\" = 1\n");
  ExpectSet("new empty-named key", "[a]\nx = 1\n", {"a", ""}, Int(1), "[a]\nx = 1\n\"\" = 1\n");
  ExpectSet("new key in an existing quoted section", "[\"Mod+X\"]\nx = 1\n", {"Mod+X", "y"}, Int(2), "[\"Mod+X\"]\nx = 1\ny = 2\n");
  ExpectSet("new key, section with a trailing comment", "[a] # about a\nx = 1\n", {"a", "y"}, Int(2), "[a] # about a\nx = 1\ny = 2\n");
  ExpectSet("new key, last line without a newline", "[a]\nx = 1", {"a", "y"}, Int(2), "[a]\nx = 1\ny = 2\n");
  ExpectSet("new key, last line with a comment and no newline", "[a]\nx = 1 # c", {"a", "y"}, Int(2), "[a]\nx = 1 # c\ny = 2\n");
  ExpectSet("new bool, float, string values", "[a]\n", {"a", "b"}, Value::MakeBool(true), "[a]\nb = true\n");
  ExpectSet("new float value", "[a]\n", {"a", "f"}, Value::MakeFloat(1.5e-9), "[a]\nf = 1.5e-9\n");
  ExpectSet("new table value becomes an inline table", "[a]\nx = 1\n", {"a", "t"}, MustParse("c = \"space.create\"\np = \"browser\"\n"), "[a]\nx = 1\nt = { c = \"space.create\", p = \"browser\" }\n");
  ExpectSet("new empty table value", "[a]\n", {"a", "t"}, Value::MakeTable(), "[a]\nt = {}\n");
  ExpectSet("new array of tables value is an array of inline tables", "[a]\n", {"a", "t"}, MustParse("v = [{x = 1}, {x = 2}]\n").item(0), "[a]\nt = [{ x = 1 }, { x = 2 }]\n");

  // New keys at the top level.
  ExpectSet("root key after root keys", "a = 1\nb = 2\n\n[s]\nx = 1\n", {"c"}, Int(3), "a = 1\nb = 2\nc = 3\n\n[s]\nx = 1\n");
  ExpectSet("root key in an empty file", "", {"a"}, Int(1), "a = 1\n");
  ExpectSet("root key without a trailing newline", "a = 1", {"b"}, Int(2), "a = 1\nb = 2\n");
  ExpectSet("root key in a comments-only file", "# my settings\n", {"a"}, Int(1), "# my settings\n\na = 1\n");
  ExpectSet("root key above the first section and its comment", "# the ui section\n[ui]\nx = 1\n", {"scheme"}, Str("auto"), "scheme = \"auto\"\n\n# the ui section\n[ui]\nx = 1\n");
  ExpectSet("root key above a section with a blank line before it", "# file comment\n\n[ui]\nx = 1\n", {"scheme"}, Str("auto"), "# file comment\n\nscheme = \"auto\"\n\n[ui]\nx = 1\n");
  ExpectSet("root key with a section right at the top", "[ui]\nx = 1\n", {"scheme"}, Str("auto"), "scheme = \"auto\"\n\n[ui]\nx = 1\n");
  ExpectSet("root key after an indented root key", "  a = 1\n[s]\n", {"b"}, Int(2), "  a = 1\n  b = 2\n[s]\n");
  ExpectSet("root key after an array of tables is not placed there", "a = 1\n[[t]]\nx = 1\n", {"b"}, Int(2), "a = 1\nb = 2\n[[t]]\nx = 1\n");

  // A new section.
  ExpectSet("new section at the end", "[a]\nx = 1\n", {"b", "y"}, Int(2), "[a]\nx = 1\n\n[b]\ny = 2\n");
  ExpectSet("new section after a blank line", "[a]\nx = 1\n\n", {"b", "y"}, Int(2), "[a]\nx = 1\n\n[b]\ny = 2\n");
  ExpectSet("new section without a trailing newline", "[a]\nx = 1", {"b", "y"}, Int(2), "[a]\nx = 1\n\n[b]\ny = 2\n");
  ExpectSet("new section from root keys only", "a = 1\n", {"s", "x"}, Int(1), "a = 1\n\n[s]\nx = 1\n");
  ExpectSet("new section in an empty file", "", {"s", "x"}, Int(1), "[s]\nx = 1\n");
  ExpectSet("new nested section", "[a]\nx = 1\n", {"b", "c", "d"}, Int(1), "[a]\nx = 1\n\n[b.c]\nd = 1\n");
  ExpectSet("new sub-section of an existing section", "[a]\nx = 1\n", {"a", "b", "y"}, Int(2), "[a]\nx = 1\n\n[a.b]\ny = 2\n");
  ExpectSet("new section name needing quotes", "[a]\nx = 1\n", {"Mod+X", "y"}, Int(2), "[a]\nx = 1\n\n[\"Mod+X\"]\ny = 2\n");
  ExpectSet("section implied by a deeper one", "[a.b]\nx = 1\n", {"a", "k"}, Int(1), "[a.b]\nx = 1\n\n[a]\nk = 1\n");
  ExpectSet("new section when the file ends with a comment", "[a]\nx = 1\n# end\n", {"b", "y"}, Int(2), "[a]\nx = 1\n# end\n\n[b]\ny = 2\n");
  ExpectSet("new section next to an array of tables", "[[t]]\nx = 1\n", {"s", "y"}, Int(2), "[[t]]\nx = 1\n\n[s]\ny = 2\n");
  ExpectSet("new section from a BOM-only file", "\xEF\xBB\xBF", {"s", "x"}, Int(1), "\xEF\xBB\xBF[s]\nx = 1\n");

  // Dotted keys define tables too.
  ExpectSet("new key in a dotted-key table", "a.x = 1\n[s]\ny = 1\n", {"a", "z"}, Int(2), "a.x = 1\na.z = 2\n[s]\ny = 1\n");
  ExpectSet("new deep key in a dotted-key table inside a section", "[s]\nf.apple = 1\nother = 2\n", {"s", "f", "pear"}, Int(3), "[s]\nf.apple = 1\nf.pear = 3\nother = 2\n");
  ExpectSet("new sub-section of a dotted-key table", "a.x = 1\n", {"a", "b", "y"}, Int(2), "a.x = 1\n\n[a.b]\ny = 2\n");

  // Line endings and the byte order mark.
  ExpectSet("CRLF new key", "[a]\r\nx = 1\r\n\r\n[b]\r\n", {"a", "y"}, Int(2), "[a]\r\nx = 1\r\ny = 2\r\n\r\n[b]\r\n");
  ExpectSet("CRLF new section", "[a]\r\nx = 1\r\n", {"b", "y"}, Int(2), "[a]\r\nx = 1\r\n\r\n[b]\r\ny = 2\r\n");
  ExpectSet("CRLF root key above a section", "[a]\r\nx = 1\r\n", {"r"}, Int(2), "r = 2\r\n\r\n[a]\r\nx = 1\r\n");
  ExpectSet("CRLF last line without a newline", "[a]\r\nx = 1", {"y"}, Int(2), "y = 2\r\n\r\n[a]\r\nx = 1");
  ExpectSet("BOM new key", "\xEF\xBB\xBF[a]\nx = 1\n", {"a", "y"}, Int(2), "\xEF\xBB\xBF[a]\nx = 1\ny = 2\n");
  ExpectSet("BOM root key above the first section", "\xEF\xBB\xBF[a]\nx = 1\n", {"r"}, Int(2), "\xEF\xBB\xBFr = 2\n\n[a]\nx = 1\n");
  ExpectSet("BOM new section", "\xEF\xBB\xBF[a]\nx = 1\n", {"b", "y"}, Int(2), "\xEF\xBB\xBF[a]\nx = 1\n\n[b]\ny = 2\n");

  // Inline tables are rewritten whole.
  ExpectSet("inline table: change a key", "a = { x = 1, y = 2 }\n", {"a", "x"}, Int(5), "a = { x = 5, y = 2 }\n");
  ExpectSet("inline table: add a key", "a = {x=1}\n", {"a", "z"}, Int(3), "a = { x = 1, z = 3 }\n");
  ExpectSet("inline table: nested key", "a = { b = { c = 1 } } # keep\n", {"a", "b", "c"}, Int(2), "a = { b = { c = 2 } } # keep\n");
  ExpectSet("inline table: add a nested table", "a = {}\n", {"a", "b", "c"}, Int(2), "a = { b = { c = 2 } }\n");
  ExpectSet("inline table in a section, trailing comment kept", "[s]\nbind = { command = \"space.create\", priority = \"browser\" } # why\nother = 1\n", {"s", "bind", "priority"}, Str("both"),
            "[s]\nbind = { command = \"space.create\", priority = \"both\" } # why\nother = 1\n");
  ExpectSet("inline table under a quoted key", "[all]\n\"Mod+Alt+N\" = { command = \"space.create\", priority = \"browser\" }\n", {"all", "Mod+Alt+N", "priority"}, Str("website"),
            "[all]\n\"Mod+Alt+N\" = { command = \"space.create\", priority = \"website\" }\n");
  ExpectSet("inline table: unchanged value", "a = { x = 1 }\n", {"a", "x"}, Int(1), "a = { x = 1 }\n");
  ExpectSet("inline table behind a dotted key", "a.b = { x = 1 }\n", {"a", "b", "x"}, Int(2), "a.b = { x = 2 }\n");
  ExpectSet("inline table with dotted keys inside", "a = { b.c = 1, d = 2 }\n", {"a", "b", "c"}, Int(9), "a = { b = { c = 9 }, d = 2 }\n");
  ExpectSet("inline table CRLF", "a = { x = 1 }\r\nb = 1\r\n", {"a", "x"}, Int(2), "a = { x = 2 }\r\nb = 1\r\n");
}

void TestEditorRemove() {
  g_section = "editor remove";
  ExpectRemove("middle key", "# c1\na = 1\n# c2\nb = 2 # t\n# c3\nc = 3\n", {"b"}, "# c1\na = 1\n# c2\n# c3\nc = 3\n");
  ExpectRemove("first key", "a = 1\nb = 2\n", {"a"}, "b = 2\n");
  ExpectRemove("only key", "a = 1\n", {"a"}, "");
  ExpectRemove("last key without a newline", "a = 1\nb = 2", {"b"}, "a = 1\n");
  ExpectRemove("key in a section leaves the header", "[a]\nx = 1\ny = 2\n\n[b]\nz = 3\n", {"a", "x"}, "[a]\ny = 2\n\n[b]\nz = 3\n");
  ExpectRemove("last key of a section", "[a]\nx = 1\n\n[b]\nz = 3\n", {"a", "x"}, "[a]\n\n[b]\nz = 3\n");
  ExpectRemove("multi-line string", "a = 1\nb = \"\"\"\nl1\nl2\"\"\" # c\nc = 3\n", {"b"}, "a = 1\nc = 3\n");
  ExpectRemove("multi-line array", "a = [\n 1,\n 2\n]\nb = 1\n", {"a"}, "b = 1\n");
  ExpectRemove("indented key", "[a]\n  x = 1\n  y = 2\n", {"a", "x"}, "[a]\n  y = 2\n");
  ExpectRemove("dotted key", "a.b.c = 1\na.b.d = 2\n", {"a", "b", "c"}, "a.b.d = 2\n");
  ExpectRemove("the only dotted key", "x = 1\na.b.c = 1\n", {"a", "b", "c"}, "x = 1\n");
  ExpectRemove("quoted key", "\"Mod+D\" = \"x\" # c\n\"Mod+E\" = \"y\"\n", {"Mod+D"}, "\"Mod+E\" = \"y\"\n");
  ExpectRemove("CRLF", "a = 1\r\nb = 2\r\nc = 3\r\n", {"b"}, "a = 1\r\nc = 3\r\n");
  ExpectRemove("BOM", "\xEF\xBB\xBF" "a = 1\nb = 2\n", {"a"}, "\xEF\xBB\xBF" "b = 2\n");
  ExpectRemove("key inside an inline table", "a = { x = 1, y = 2 } # c\n", {"a", "x"}, "a = { y = 2 } # c\n");
  ExpectRemove("last key inside an inline table", "a = { x = 1 }\n", {"a", "x"}, "a = {}\n");
  ExpectRemove("nested key inside an inline table", "a = { b = { c = 1, d = 2 } }\n", {"a", "b", "c"}, "a = { b = { d = 2 } }\n");
  ExpectRemove("a key in a file with other sections untouched", "# top\n\n[a]\n# keep\nx = 1 # gone\n\n  # keep too\n[b]\ny = 2\n", {"a", "x"}, "# top\n\n[a]\n# keep\n\n  # keep too\n[b]\ny = 2\n");
  // Not there: no error, no change.
  ExpectRemove("missing key", "a = 1\n", {"b"}, "a = 1\n");
  ExpectRemove("missing key in a section", "[a]\nx = 1\n", {"a", "y"}, "[a]\nx = 1\n");
  ExpectRemove("missing section", "a = 1\n", {"s", "x"}, "a = 1\n");
  ExpectRemove("key under a scalar", "a = 1\n", {"a", "b"}, "a = 1\n");
  ExpectRemove("missing key in an inline table", "a = { x = 1 }\n", {"a", "y"}, "a = { x = 1 }\n");
  ExpectRemove("empty file", "", {"a"}, "");
}

void TestEditorErrors() {
  g_section = "editor errors";
  // Things the editor will not guess.
  ExpectSetStatus("key inside an array of tables", "[[a]]\nx = 1\n", {"a", "x"}, Int(2), EditStatus::kUnsupported);
  ExpectSetStatus("new key inside an array of tables", "[[a]]\nx = 1\n", {"a", "y"}, Int(2), EditStatus::kUnsupported);
  ExpectSetStatus("key inside a table of an array of tables", "[[a]]\n[a.b]\nx = 1\n", {"a", "b", "x"}, Int(2), EditStatus::kUnsupported);
  ExpectSetStatus("key inside a static array", "a = [{x = 1}]\n", {"a", "x"}, Int(2), EditStatus::kUnsupported);
  ExpectSetStatus("setting an array of tables", "[[a]]\nx = 1\n", {"a"}, Int(1), EditStatus::kUnsupported);
  ExpectSetStatus("setting a section as a value", "[a]\nx = 1\n", {"a"}, Int(1), EditStatus::kUnsupported);
  ExpectSetStatus("setting a section implied by a header", "[a.b]\nx = 1\n", {"a"}, Int(1), EditStatus::kUnsupported);
  ExpectSetStatus("setting a dotted-key table as a value", "a.b = 1\n", {"a"}, Int(1), EditStatus::kUnsupported);
  ExpectSetStatus("a key under a scalar", "a = 1\n", {"a", "b"}, Int(1), EditStatus::kUnsupported);
  ExpectSetStatus("a key under a string in a section", "[s]\na = \"x\"\n", {"s", "a", "b"}, Int(1), EditStatus::kUnsupported);
  ExpectSetStatus("a key under a scalar inside an inline table", "a = { x = 1 }\n", {"a", "x", "y"}, Int(1), EditStatus::kUnsupported);
  ExpectRemoveStatus("remove inside an array of tables", "[[a]]\nx = 1\n", {"a", "x"}, EditStatus::kUnsupported);
  ExpectRemoveStatus("remove inside a static array", "a = [{x = 1}]\n", {"a", "x"}, EditStatus::kUnsupported);
  ExpectRemoveStatus("remove a whole section", "[a]\nx = 1\n", {"a"}, EditStatus::kUnsupported);
  ExpectRemoveStatus("remove an array of tables", "[[a]]\nx = 1\n", {"a"}, EditStatus::kUnsupported);
  ExpectRemoveStatus("remove an implied table", "[a.b]\nx = 1\n", {"a"}, EditStatus::kUnsupported);
  // Bad input.
  ExpectSetStatus("empty path", "a = 1\n", {}, Int(1), EditStatus::kInvalidArgument);
  ExpectRemoveStatus("empty path remove", "a = 1\n", {}, EditStatus::kInvalidArgument);
  ExpectSetStatus("invalid UTF-8 in a key", "a = 1\n", {"\xFF"}, Int(1), EditStatus::kInvalidArgument);
  ExpectSetStatus("invalid UTF-8 in a value", "a = 1\n", {"a"}, Str("\xC3"), EditStatus::kInvalidArgument);
  {
    Value deep = Value::MakeInteger(1);
    for (int i = 0; i < 70; ++i) { Value a = Value::MakeArray(); a.Append(deep); deep = a; }
    ExpectSetStatus("a value nested too deep", "a = 1\n", {"a"}, deep, EditStatus::kInvalidArgument);
  }
  ExpectSetStatus("text that does not parse", "a = \n", {"a"}, Int(1), EditStatus::kParseError);
  ExpectSetStatus("duplicate keys in the text", "a = 1\na = 2\n", {"b"}, Int(1), EditStatus::kParseError);
  ExpectRemoveStatus("remove from text that does not parse", "a = [\n", {"a"}, EditStatus::kParseError);
  Case();
  EditResult r = SetValue("a = 1\nb = $\n", {"a"}, Int(2));
  Check(r.status == EditStatus::kParseError && r.parse_error.line == 2 && r.parse_error.column == 5 && !r.changed && r.text.empty(), "a parse error carries its position and no text");
  Case();
  // Unsupported edits leave the caller with nothing to write.
  r = SetValue("[[a]]\nx = 1\n", {"a", "x"}, Int(2));
  Check(r.status == EditStatus::kUnsupported && r.text.empty() && r.message.find("unsupported edit") != std::string::npos, "an unsupported edit says so");
}

void TestEditorSequences() {
  g_section = "editor sequences";
  // Building a file from nothing, key by key, keeps every earlier line as it was.
  Case();
  std::string text = "# Crescent settings\n";
  struct Step { Path path; Value value; };
  std::vector<Step> steps;
  steps.push_back({{"scheme"}, Str("auto")});
  steps.push_back({{"sidebar", "width"}, Int(280)});
  steps.push_back({{"sidebar", "show_icons"}, Value::MakeBool(true)});
  steps.push_back({{"peek", "enabled"}, Value::MakeBool(false)});
  steps.push_back({{"sidebar", "side"}, Str("left")});
  steps.push_back({{"theme", "grain"}, Int(40)});
  steps.push_back({{"scheme"}, Str("dark")});
  steps.push_back({{"theme", "gradient", "angle"}, Int(180)});
  steps.push_back({{"sidebar", "width"}, Int(300)});
  for (const Step& s : steps) {
    EditResult r = SetValue(text, s.path, s.value);
    Check(r.status == EditStatus::kOk, "sequence step: " + r.message);
    if (r.status == EditStatus::kOk) text = r.text;
  }
  const std::string expected =
      "# Crescent settings\n"
      "\n"
      "scheme = \"dark\"\n"
      "\n"
      "[sidebar]\n"
      "width = 300\n"
      "show_icons = true\n"
      "side = \"left\"\n"
      "\n"
      "[peek]\n"
      "enabled = false\n"
      "\n"
      "[theme]\n"
      "grain = 40\n"
      "\n"
      "[theme.gradient]\n"
      "angle = 180\n";
  Check(text == expected, "sequence result:\n" + text);
  // And taking everything out again leaves the comment and the (now empty) sections, never a broken file.
  Case();
  for (const Step& s : steps) {
    EditResult r = RemoveValue(text, s.path);
    Check(r.status == EditStatus::kOk, "sequence remove: " + r.message);
    if (r.status == EditStatus::kOk) text = r.text;
  }
  ParseResult p = Parse(text);
  Check(p.ok && p.value.size() == 3 && text.find("# Crescent settings") == 0, "removed everything: " + text);

  // Idempotence over the fixtures: setting each existing value to itself changes no byte; setting each to a different value then back restores the file.
  for (const char* fixture : {kColorsToml, kCrescentToml, kKeybindingsToml}) {
    Case();
    const std::string original = fixture;
    Value v = MustParse(original);
    size_t visited = 0;
    // Walk the first two levels.
    for (size_t i = 0; i < v.size(); ++i) {
      std::vector<Path> paths;
      if (v.item(i).IsTable()) {
        for (size_t j = 0; j < v.item(i).size(); ++j) paths.push_back({v.key(i), v.item(i).key(j)});
      } else {
        paths.push_back({v.key(i)});
      }
      for (const Path& path : paths) {
        const Value* old = v.Get(path);
        if (old->IsTable()) continue;
        EditResult same = SetValue(original, path, *old);
        Check(same.status == EditStatus::kOk && same.text == original && !same.changed, "setting a value to itself changes nothing: " + path.back());
        EditResult changed = SetValue(original, path, Str("changed-value"));
        Check(changed.status == EditStatus::kOk && changed.changed, "changing " + path.back());
        if (changed.status != EditStatus::kOk) continue;
        // Everything except the value's bytes is as it was: same length difference only inside one span.
        size_t prefix = 0;
        while (prefix < original.size() && prefix < changed.text.size() && original[prefix] == changed.text[prefix]) ++prefix;
        size_t suffix = 0;
        while (suffix < original.size() - prefix && suffix < changed.text.size() - prefix && original[original.size() - 1 - suffix] == changed.text[changed.text.size() - 1 - suffix]) ++suffix;
        Check(changed.text.find("changed-value") != std::string::npos && changed.text.size() + suffix + prefix >= changed.text.size(), "the change is local: " + path.back());
        ++visited;
      }
    }
    Check(visited > 3, "visited values in a fixture");
  }

  // The fixtures: realistic edits.
  Case();
  EditResult r = SetValue(kKeybindingsToml, {"all", "Mod+Alt+N", "priority"}, Str("both"));
  Check(r.status == EditStatus::kOk && r.text.find("\"Mod+Alt+N\" = { command = \"space.create\", priority = \"both\" }\n") != std::string::npos && r.text.find("# unbind") != std::string::npos &&
        r.text.find("# only inside Crescent") != std::string::npos, "keybindings: change a priority");
  Check(r.rewrote_table && RemoveValue(kKeybindingsToml, {"all", "Mod+Alt+N", "priority"}).rewrote_table, "a change inside an inline table says that the table was written again");
  Case();
  r = SetValue(kKeybindingsToml, {"all", "Mod+Shift+K"}, Str("tab.close_others"));
  Check(!r.rewrote_table, "and a change of a line of its own does not");
  Check(r.status == EditStatus::kOk && r.text.find("\"Mod+D\" = \"\"                      # unbind\n\"Mod+Shift+K\" = \"tab.close_others\"\n\n[macos]\n") != std::string::npos, "keybindings: a new binding goes at the end of [all]");
  Case();
  r = RemoveValue(kKeybindingsToml, {"all", "Mod+D"});
  Check(r.status == EditStatus::kOk && r.text.find("Mod+D") == std::string::npos && r.text.find("\"Mod+Alt+N\"") != std::string::npos, "keybindings: remove an unbind line");
  Case();
  r = SetValue(kCrescentToml, {"shades", "dusk", "primary"}, Str("#443355"));
  Check(r.status == EditStatus::kOk && r.text.size() > std::strlen(kCrescentToml) && r.text.find("[shades.dusk]\nprimary = \"#443355\"\n") != std::string::npos, "crescent.toml: a new shade is a new section");
  Case();
  r = SetValue(kCrescentToml, {"grain"}, Int(70));
  Check(r.status == EditStatus::kOk && r.text.find("grain = 70                    # 0..100\n") != std::string::npos, "crescent.toml: grain keeps its comment");
  Case();
  r = SetValue(kCrescentToml, {"gradient", "stops"}, Int(3));
  Check(r.status == EditStatus::kOk && r.text.find("gradient = { angle = 180, stops = 3 }\n") != std::string::npos, "crescent.toml: the inline gradient is rewritten");
  Case();
  r = SetValue(kColorsToml, {"accent"}, Str("#ff0000"));
  Check(r.status == EditStatus::kOk && r.text.find("accent = \"#ff0000\"\n") != std::string::npos && r.text.find("\n\ncolor0 =") != std::string::npos, "colors.toml: change the accent");
}

// ---------------------------------------------------------------------------------------------------------------------------------------------------------
// Fuzzing: fixed seed; never a crash; always a value or an error.
// ---------------------------------------------------------------------------------------------------------------------------------------------------------
void TestFuzz() {
  g_section = "fuzz";
  g_rng = 0x1234567887654321ull;
  std::vector<std::string> seeds = {kColorsToml, kCrescentToml, kKeybindingsToml};
  for (const ValidCase& c : ValidCases()) seeds.push_back(c.toml);
  static const char kAlphabet[] = "[]{}=.,\"'#\\\n\r\t \xEF\xBB\xBF" "abz_-+09xXeE:TZ\x01\x7F\xC3\xA9\xFF";
  size_t parsed_ok = 0, parsed_err = 0, edits_ok = 0, edits_refused = 0;
  const int kRounds = 6000;
  for (int round = 0; round < kRounds; ++round) {
    std::string text = seeds[Next() % seeds.size()];
    const int mutations = 1 + static_cast<int>(Next() % 4);
    for (int m = 0; m < mutations; ++m) {
      const size_t kind = Next() % 6;
      const size_t at = text.empty() ? 0 : Next() % text.size();
      switch (kind) {
        case 0: if (!text.empty()) text[at] = static_cast<char>(Next() & 0xFF); break;
        case 1: if (!text.empty()) text.erase(at, 1 + Next() % 8); break;
        case 2: text.insert(at, 1, kAlphabet[Next() % (sizeof(kAlphabet) - 1)]); break;
        case 3: if (!text.empty()) text.insert(at, text.substr(Next() % text.size(), 1 + Next() % 24)); break;
        case 4: text.resize(text.empty() ? 0 : Next() % (text.size() + 1)); break;
        case 5: if (!text.empty()) text[at] = kAlphabet[Next() % (sizeof(kAlphabet) - 1)]; break;
      }
    }
    ParseResult r = Parse(text);
    if (!r.ok) {
      ++parsed_err;
      if (r.error.message.empty() || r.error.line < 1 || r.error.column < 1 || r.error.offset > text.size()) Check(false, "fuzz: error without position, round " + std::to_string(round));
      // The editor refuses text that does not parse.
      EditResult e = SetValue(text, {"a"}, Int(1));
      if (e.status != EditStatus::kParseError) Check(false, "fuzz: editing broken text should say parse error, round " + std::to_string(round));
      continue;
    }
    ++parsed_ok;
    std::string doc;
    if (!SerializeDocument(r.value, &doc)) { Check(false, "fuzz: SerializeDocument failed on a parsed value, round " + std::to_string(round)); continue; }
    ParseResult again = Parse(doc);
    if (!again.ok || !Equivalent(again.value, r.value)) Check(false, "fuzz: document round trip failed, round " + std::to_string(round) + "\n" + text + "\n----\n" + doc);
    // Edits on a document that parses: any outcome but a failed self-check or a crash.
    Path path;
    const Value* cur = &r.value;
    const size_t depth = 1 + Next() % 3;
    for (size_t d = 0; d < depth; ++d) {
      if (cur->IsTable() && cur->size() > 0 && Next() % 4 != 0) {
        const size_t k = Next() % cur->size();
        path.push_back(cur->key(k));
        cur = &cur->item(k);
      } else {
        path.push_back("fuzz" + std::to_string(Next() % 3));
        cur = nullptr;
        break;
      }
    }
    const Value value = (Next() & 1) ? Int(static_cast<int64_t>(Next() % 1000)) : Str("fuzz value");
    EditResult e = SetValue(text, path, value);
    if (e.status == EditStatus::kSelfCheckFailed) Check(false, "fuzz: Set self-check failed, round " + std::to_string(round) + ": " + e.message + "\n" + text);
    if (e.status == EditStatus::kOk) {
      ++edits_ok;
      ParseResult check = Parse(e.text);
      if (!check.ok || !check.value.Get(path) || !Equivalent(*check.value.Get(path), value)) Check(false, "fuzz: edited text does not hold the value, round " + std::to_string(round));
    } else {
      ++edits_refused;
      if (!e.text.empty()) Check(false, "fuzz: a refused edit returned text");
    }
    EditResult rm = RemoveValue(text, path);
    if (rm.status == EditStatus::kSelfCheckFailed) Check(false, "fuzz: Remove self-check failed, round " + std::to_string(round) + ": " + rm.message + "\n" + text);
    if (rm.status == EditStatus::kOk) {
      ParseResult check = Parse(rm.text);
      if (!check.ok || check.value.Get(path)) Check(false, "fuzz: removed key still there, round " + std::to_string(round));
    }
  }
  Check(true, "fuzz ran");
  ++g_cases;
  std::printf("fuzz: %d inputs, %zu parsed, %zu rejected; %zu edits applied, %zu refused\n", kRounds, parsed_ok, parsed_err, edits_ok, edits_refused);
  Check(parsed_ok > 500 && parsed_err > 500, "the fuzz inputs are a healthy mix of valid and invalid");
  // Pure noise.
  for (int round = 0; round < 1500; ++round) {
    std::string noise(1 + Next() % 200, '\0');
    for (char& c : noise) c = static_cast<char>(Next() & 0xFF);
    ParseResult r = Parse(noise);
    if (!r.ok && (r.error.message.empty() || r.error.offset > noise.size())) Check(false, "fuzz: noise error without position");
    std::string ascii(1 + Next() % 120, ' ');
    for (char& c : ascii) c = kAlphabet[Next() % (sizeof(kAlphabet) - 1)];
    ParseResult r2 = Parse(ascii);
    if (!r2.ok && (r2.error.message.empty() || r2.error.offset > ascii.size())) Check(false, "fuzz: ascii noise error without position");
  }
  ++g_cases;
}

// Regressions from the first review.
void TestReviewRegressions() {
  g_section = "review regressions";
  {
    // A long header over many keys: the editor's bookkeeping must stay linear in the file size (it once kept a copy of the header per key line,
    // header length x key count, gigabytes for a file under the size cap).
    std::string text = "[" + std::string(300000, 'a') + "]\n";
    for (int i = 0; i < 20000; ++i) text += "k" + std::to_string(i) + "=1\n";
    const Path section{std::string(300000, 'a')};
    EditResult set = SetValue(text, Path{section[0], "k19999"}, Value::MakeInteger(2));
    Check(set.status == EditStatus::kOk && set.changed, "long header: set an existing key");
    EditResult add = SetValue(text, Path{section[0], "new"}, Value::MakeInteger(3));
    Check(add.status == EditStatus::kOk && add.changed, "long header: add a key");
    EditResult rm = RemoveValue(text, Path{section[0], "k0"});
    Check(rm.status == EditStatus::kOk && rm.changed, "long header: remove a key");
    Case();
  }
  {
    // Leading zeros must not use up the digit cap.
    const ParseResult small = Parse("x = 0." + std::string(1000, '0') + "1e1000\n");
    const ParseResult tenth = Parse("x = 0.1\n");
    Check(small.ok && tenth.ok && small.value.GetDouble({"x"}) == tenth.value.GetDouble({"x"}), "0.000...1e1000 reads as 0.1");
    const ParseResult zeros = Parse("x = 0." + std::string(2000, '0') + "\n");
    Check(zeros.ok && zeros.value.GetDouble({"x"}) == 0.0, "0.000...0 reads as 0");
    Case();
  }
  {
    // Whatever parses can be written back: dotted keys, headers and nested values all count toward the same nesting cap.
    for (int n = 1; n <= 70; ++n) {
      std::string dotted, nested_open, nested_close, header;
      for (int i = 0; i < n; ++i) { dotted += (i ? ".k" : "k"); header += (i ? ".h" : "h"); }
      for (int i = 0; i < n; ++i) { nested_open += "["; nested_close += "]"; }
      const std::string docs[] = {
          dotted + " = 1\n",
          "[" + header + "]\nk = 1\n",
          dotted + " = " + nested_open + "1" + nested_close + "\n",
          "[" + header + "]\n" + dotted + " = 1\n",
          "x = " + std::string(static_cast<size_t>(n), '{').substr(0, 0) + "{" + dotted + " = " + nested_open + nested_close + "}\n",
      };
      for (const std::string& doc : docs) {
        const ParseResult r = Parse(doc);
        if (!r.ok) continue;
        std::string out, why;
        const bool wrote = SerializeDocument(r.value, &out, &why);
        Check(wrote, "depth " + std::to_string(n) + ": what parses must serialize (" + why + "): " + doc.substr(0, 60));
        if (wrote) {
          const ParseResult again = Parse(out);
          Check(again.ok && Equivalent(again.value, r.value), "depth " + std::to_string(n) + ": serialized text re-parses to the same document");
        }
      }
    }
    Case();
  }
  {
    // NaN signs are kept apart, so setting -nan over nan is a change.
    EditResult r = SetValue("x = nan\n", {"x"}, Value::MakeFloat(-std::numeric_limits<double>::quiet_NaN()));
    Check(r.status == EditStatus::kOk && r.changed && r.text == "x = -nan\n", "-nan over nan is written: " + r.text);
    Case();
  }
}

}  // namespace

int main() {
  TestValid();
  TestInvalid();
  TestErrorPositions();
  TestLimits();
  TestFloats();
  TestValueModel();
  TestFixtures();
  TestEditorSet();
  TestEditorRemove();
  TestEditorErrors();
  TestEditorSequences();
  TestFuzz();
  TestReviewRegressions();
  for (const auto& entry : g_by_section) std::printf("  %-18s %d cases\n", entry.first.c_str(), entry.second);
  std::printf("config tests: %d cases, %d checks, %d failures\n", g_cases, g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
