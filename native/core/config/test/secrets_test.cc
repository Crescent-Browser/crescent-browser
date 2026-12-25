// Copyright 2026 Crescent Authors. MIT License.
// Tests for secrets.h, secret_uses.h and secret_scan.h: the names and the values, what an entry may ask for, the environment of its program, where each secret is used,
// and the scanner. Every token here is made up, and is put together from parts so that no file of the repository holds one.
#include <cstdio>
#include <map>
#include <string>
#include <vector>

#include "native/core/config/commands_map.h"
#include "native/core/config/jsonc.h"
#include "native/core/config/secret_scan.h"
#include "native/core/config/secret_uses.h"
#include "native/core/config/secrets.h"
#include "native/core/config/toml.h"

using namespace crescent::config;

namespace {

int g_checks = 0, g_failures = 0;

void Check(bool ok, const std::string& what) {
  ++g_checks;
  if (!ok) {
    ++g_failures;
    std::fprintf(stderr, "FAIL %s\n", what.c_str());
  }
}
void CheckEq(const std::string& got, const std::string& want, const std::string& what) { Check(got == want, what + ": got \"" + got + "\", want \"" + want + "\""); }

std::string Times(size_t count, const std::string& text) {
  std::string out;
  for (size_t i = 0; i < count; ++i) out += text;
  return out;
}

using Names = std::vector<std::string>;

void NamesAndValues() {
  for (const char* good : {"CALENDAR_ICS", "A", "_X", "X9", "A_B_C"}) Check(IsSecretName(good), std::string("a name: ") + good);
  for (const char* bad : {"", "9A", "a", "Cal", "A-B", "A B", "A}", "A:B", "A.B", "É"}) Check(!IsSecretName(bad), std::string("not a name: ") + bad);
  Check(IsSecretName(std::string(64, 'A')) && !IsSecretName(std::string(65, 'A')), "a name is at most 64 bytes");

  Check(SecretValueProblem("x").empty() && SecretValueProblem(std::string(4096, 'x')).empty(), "1 to 4096 bytes");
  Check(SecretValueProblem("a value with spaces, \"quotes\" and {secret:NAME}").empty(), "a value may look like a placeholder");
  Check(!SecretValueProblem("").empty(), "an empty value");
  Check(!SecretValueProblem(std::string(4097, 'x')).empty(), "4097 bytes");
  Check(!SecretValueProblem(std::string("a\0b", 3)).empty(), "a NUL");
  Check(!SecretValueProblem("a\nb").empty() && !SecretValueProblem("a\r").empty(), "a line break");
  Check(SecretValueProblem("hunter2\n").find("hunter2") == std::string::npos, "the value is not repeated");
}

bool ReadList(const std::string& toml, Names* names, std::string* problem) {
  const ParseResult parsed = Parse("secrets = " + toml);
  Check(parsed.ok, "parses: " + toml);
  const Value* list = parsed.value.Find("secrets");
  return list != nullptr && ReadSecretNames(*list, names, problem);
}

void Lists() {
  Names names;
  std::string problem;
  Check(ReadList("[\"A\", \"B\", \"A\"]", &names, &problem) && names == Names({"A", "B"}), "a name written twice counts once");
  std::string sixteen, seventeen;
  for (int i = 0; i < 17; ++i) {
    seventeen += (i > 0 ? ", " : "") + ("\"N" + std::to_string(i) + "\"");
    if (i == 15) sixteen = seventeen;
  }
  Check(ReadList("[" + sixteen + "]", &names, &problem) && names.size() == 16, "16 names");
  const std::string shape = "secrets must be a list of 1 to 16 names in quotes, such as [\"API_TOKEN\"]";
  for (const std::string& wrong : {"[" + seventeen + "]", std::string("[]"), std::string("\"A\""), std::string("true")}) {
    names = {"KEPT"};
    Check(!ReadList(wrong, &names, &problem), "refused: " + wrong);
    CheckEq(problem, shape, wrong);
    Check(names == Names({"KEPT"}), "nothing is written when it is refused");
  }
  Check(!ReadList("[\"A\", \"hunter2-hunter2\"]", &names, &problem), "a value in place of a name");
  CheckEq(problem, "secrets: item 2 is not a secret's name (A-Z, 0-9 and _, at most 64, not starting with a digit); write the name here and the value in Settings > Advanced > Secrets",
          "the place, and not what was written");
  Check(!ReadList("[1]", &names, &problem), "a number");
}

CommandsResolved Commands(const std::string& entries) {
  const ParseResult parsed = ParseJsonc("{\"commands\": [" + entries + "]}");
  Check(parsed.ok, "parses: " + entries);
  return ResolveCommands(parsed.value, {});
}

void OnCommands() {
  const CommandsResolved kept = Commands(R"({"id": "user.a", "title": "A", "run": ["/bin/echo"], "secrets": ["ONE"]},
    {"id": "user.b", "title": "B", "aliases": ["b"], "provider": {"run": ["/bin/echo", "{query}"]}, "secrets": ["ONE", "TWO"]},
    {"id": "user.c", "title": "C", "steps": [{"run": ["/bin/echo"]}], "secrets": ["TWO"]})");
  Check(kept.entries.size() == 3 && kept.warnings.empty(), "a run, a provider and a chain with a run step may have secrets");
  if (kept.entries.size() == 3) {
    Check(kept.entries[0].secrets == Names({"ONE"}) && kept.entries[1].secrets == Names({"ONE", "TWO"}) && kept.entries[2].secrets == Names({"TWO"}), "each its own names");
  }
  for (const char* wrong : {R"({"id": "user.a", "title": "A", "url": "https://example.com", "secrets": ["ONE"]})",
                            R"({"id": "user.a", "title": "A", "open": "https://example.com", "secrets": ["ONE"]})",
                            R"({"id": "user.a", "title": "A", "steps": [{"open": "https://example.com"}], "secrets": ["ONE"]})"}) {
    const CommandsResolved refused = Commands(wrong);
    Check(refused.entries.empty() && refused.warnings.size() == 1 && refused.warnings[0] == std::string("entry 1: ") + kSecretsNeedProgramMessage, std::string("runs nothing: ") + wrong);
  }
  const CommandsResolved lower = Commands(R"({"id": "user.a", "title": "A", "run": ["/bin/echo"], "secrets": ["one"]})");
  Check(lower.entries.empty() && lower.warnings.size() == 1 && lower.warnings[0].starts_with("entry 1: secrets: item 1 is not a secret's name"), "a name in lower case refuses the entry");
}

void Environment() {
  std::map<std::string, std::string> environment = {{"HOME", "/h"}};
  AddSecretsToEnvironment({"A", "MISSING"}, {{"A", "one"}, {"B", "two"}}, &environment);
  Check(environment == std::map<std::string, std::string>({{"HOME", "/h"}, {"CRESCENT_SECRET_A", "one"}}), "only the names that were asked for");
  SecretValues values = {{"A", "one"}};
  WipeSecrets(&values);
  Check(values.empty(), "wiped values are gone");
  std::string text = "one";
  WipeText(&text);
  Check(text.empty(), "a wiped text is empty");
}

void Missing() {
  CheckEq(MissingSecretsText({"A"}), "it needs the secret A, which is not set (Settings > Advanced > Secrets)", "one");
  CheckEq(MissingSecretsText({"A", "B"}), "it needs the secrets A and B, which are not set (Settings > Advanced > Secrets)", "two");
  CheckEq(MissingSecretsText({"A", "B", "C", "D", "E", "F"}), "it needs the secrets A, B, C, D and 2 more, which are not set (Settings > Advanced > Secrets)", "six");
}

void Uses() {
  std::vector<SecretUse> uses;
  AddCommandSecretUses(Commands(R"({"id": "user.a", "title": "Deploy", "run": ["/bin/echo"], "secrets": ["ONE", "TWO"]})"), &uses);
  AddLiveFolderSecretUses(ResolveLiveFolders(Parse("[live.r]\nname = \"Review\"\nspace = \"Work\"\nrun = [\"scripts/r\"]\nsecrets = [\"ONE\"]\n").value), &uses);
  AddLayoutSecretUses(ResolveLayout(Parse("[widget.b]\nslot = \"sidebar.top\"\ntitle = \"Build status\"\nexec = [\"scripts/b\"]\nsecrets = [\"ONE\"]\n"
                                          "[widget.c]\nslot = \"sidebar.top\"\nexec = [\"scripts/c\"]\nsecrets = [\"ONE\"]\n").value, {}), &uses);
  AddPageSecretUses(ReadPageFile("morning", "title = \"Morning\"\n[[section]]\nid = \"a\"\nkind = \"calendar\"\nics = \"{secret:CAL}\"\n"
                                            "[[section]]\nid = \"b\"\nkind = \"script\"\nrun = \"x\"\nsecrets = [\"ONE\"]\n"
                                            "[[section]]\nid = \"c\"\nkind = \"calendar\"\nics = \"{secret:CAL}\"\n"), &uses);
  const Names set = {"UNUSED", "ONE"};
  const std::vector<SecretRow> rows = SecretRows(set, uses);
  Check(rows.size() == 4, "one row for each name");
  if (rows.size() != 4) return;
  Check(rows[0].name == "CAL" && !rows[0].set && rows[1].name == "ONE" && rows[1].set && rows[2].name == "TWO" && !rows[2].set && rows[3].name == "UNUSED" && rows[3].set,
        "in order, and which are set");
  CheckEq(SecretUsedByText(rows[0]), "Used by the page Morning", "a page counts once");
  CheckEq(SecretUsedByText(rows[1]), "Used by the command Deploy, the Live Folder Review, the widget Build status and 2 more", "a name used in several files");
  CheckEq(SecretUsedByText(rows[2]), "Used by the command Deploy", "one use");
  CheckEq(SecretUsedByText(rows[3]), "Not used by a config file", "no use");
  CheckEq(SecretUsedByText({"A", true, {"the widget c", "the page Morning"}}), "Used by the widget c and the page Morning", "two");
}

// ---- A site that says a secret address again ----

void Echoes() {
  const Names address = {"https://Cal.example.org:8443/private-0a%201b/Basic.ics?key=x%2Fy#part"};
  for (const char* text : {"https://Cal.example.org:8443/private-0a%201b/Basic.ics?key=x%2Fy", "webcal://cal.example.org:8443/private-0a 1b/basic.ics?key=x/y", "GET /private-0a%201b/Basic.ics?key=x%2Fy",
                           "https%3A%2F%2Fcal.example.org%3A8443%2Fprivate-0a%25201b%2FBasic.ics%3Fkey%3Dx%252Fy", "/PRIVATE-0A%201B/BASIC.ICS?KEY=X%2fY#other"}) {
    Check(RepeatsSecretAddress(text, address), std::string("it says it: ") + text);
  }
  for (const char* text : {"", "Lunch", "https://cal.example.org:8443/", "private-0a 1b", "100%", "%zz %4", "100%25252525 off"}) Check(!RepeatsSecretAddress(text, address), std::string("it does not: ") + text);
  Check(!RepeatsSecretAddress("/private-0a%201b/Basic.ics?key=x%2Fy", {}), "with no secret address there is nothing to say again");
  Check(RepeatsSecretAddress("see /moved/to-another-place", {"https://a.example/first-place", "https://a.example/moved/to-another-place"}), "each of the addresses, such as where it redirected to");
  Check(!RepeatsSecretAddress("and/or", {"https://a.example/or"}) && RepeatsSecretAddress("on A.example/or", {"https://a.example/or"}), "a short path counts with its host only");
  // What a page's text is cleaned of is not missed: runs of space, a line break, a mark, a byte that is no character.
  const Names spaced = {"https://a.example/my%20%20own/a%0D%0Ab%E2%80%8Ec%E9d.ics"};
  for (const char* text : {"/my%20%20own/a%0D%0Ab%E2%80%8Ec%E9d.ics", "see /my  own/a\r\nb\xe2\x80\x8e" "c\xe9" "d.ics", "/my own/a bcd.ics", "/my%2520%2520own/a%250D%250Ab%25E2%2580%258Ec%25E9d.ics"}) {
    Check(RepeatsSecretAddress(text, spaced), std::string("cleaned, it says it: ") + text);
  }
  Check(!RepeatsSecretAddress("/myown/a bcd.ics", spaced), "a space is not nothing");
  std::string deep = "x";
  for (int i = 0; i < kMaxDecodings + 2; ++i) deep = "%" + std::string("25") + (i == 0 ? "41" : deep.substr(1));
  Check(RepeatsSecretAddress(deep, address), "what is encoded over and over is not let through");
}

// ---- The scanner ----

void Holds(const std::string& line, SecretKind kind, const std::string& what) {
  const std::vector<SecretFinding> found = LooksLikeSecret("# a comment\n" + line + "\nx = 1\n");
  Check(found == std::vector<SecretFinding>({{2, kind}}), what + (found.empty() ? ": nothing found" : std::string(": found ") + SecretKindText(found[0].kind)));
}
void Clean(const std::string& line) {
  const std::vector<SecretFinding> found = LooksLikeSecret(line);
  Check(found.empty(), "no secret in: " + line.substr(0, 200) + (found.empty() ? "" : std::string(" (") + SecretKindText(found[0].kind) + ")"));
}

void Scanner() {
  const std::string random = Times(4, "aB3dE6gH9k");
  Holds("t = \"gh" "p_" + random + "\"", SecretKind::kGitHubToken, "a GitHub token");
  Holds("run = [\"scripts/x\", \"github" "_pat_" + random + "\"]", SecretKind::kGitHubToken, "a fine-grained GitHub token, as an argument");
  Holds("t = \"s" "k-proj-" + random + "\"", SecretKind::kOpenAiKey, "an OpenAI key");
  Holds("t = \"xo" "xb-123456789012-" + random + "\"", SecretKind::kSlackToken, "a Slack token");
  Holds("t = \"AK" "IA" + Times(4, "AB12") + "\"", SecretKind::kAwsKey, "an AWS key");
  Holds("t = \"AI" "za" + Times(7, "aB3-x") + "\"", SecretKind::kGoogleKey, "a Google key");
  Holds("t = \"ey" "JhbGciOiJI.ey" "JzdWIiOiIx." + random + "\"", SecretKind::kJwt, "a JWT");
  Holds("# -----BEGIN OPENSSH PRIVATE" " KEY-----", SecretKind::kPrivateKey, "a private key, in a comment");
  Holds("run = [\"/usr/bin/curl\", \"-H\", \"Authorization: Basic dXNlcjpwYXNzMTIz\"]", SecretKind::kAuthorization, "an Authorization header");
  Holds("header = \"authorization: abcdefg1\"", SecretKind::kAuthorization, "a header's value with no scheme");
  Holds("x = \"Bearer abc123def\"", SecretKind::kAuthorization, "Bearer and a value");
  Holds("url = \"https://me:hunter2@example.com/x\"", SecretKind::kAddressPassword, "a user and a password in an address");
  for (const char* name : {"token", "key", "api_key", "accessToken", "client-secret", "password", "sig", "X-Amz-Signature", "auth"}) {
    Holds("feed = \"https://example.com/f?a=1&" + std::string(name) + "=abcdefghijklmnop\"", SecretKind::kAddressParameter, std::string("a parameter: ") + name);
  }
  Holds("api_key = \"9f8a7b6c5d4e3f2a1b0c9d8e7f6a5b4c\"", SecretKind::kAssignment, "an assignment in TOML");
  Holds("\"password\": \"" + random + "\"", SecretKind::kAssignment, "an assignment in JSON");
  Holds("secrets = [\"" + random + "\"]", SecretKind::kAssignment, "the value itself in place of its name");
  Holds("run = [\"scripts/x\", \"--token=" + random + "\"]", SecretKind::kAssignment, "an argument");

  Holds("ics = \"{secret:AK" "IA" + Times(4, "AB12") + "\"", SecretKind::kAwsKey, "a reference with no end is none");
  Holds("ics = \"{secret:gh" "p_" + random + "}\"", SecretKind::kGitHubToken, "nor is one whose name cannot be a name");
  Holds("run = [\"{secret:A}\", \"gh" "p_" + random + "\"]", SecretKind::kGitHubToken, "a token beside a reference");

  for (const char* line : {
           "ics = \"{secret:CALENDAR_ICS}\"",
           "ics = \"{secret:AKIA" "ABCDEFGH01234567}\"",
           "secrets = [\"GITHUB_TOKEN_2\", \"A_LONG_NAME_OF_A_SECRET_2026\"]",
           "url = \"https://example.com/?token={query}\"",
           "url = \"https://example.com/?key=short\"",
           "url = \"https://example.com/?keyword=abcdefghijklmnopqrstuvwxyz\"",
           "url = \"https://example.com/?author=abcdefghijklmnopqrstuvwxyz\"",
           "url = \"https://example.com/@alex/video\"",
           "url = \"https://example.com:8080/x@y\"",
           "to = \"https://alex@example.com/\"",
           "header = \"Authorization: Bearer $TOKEN\"",
           "header = \"Authorization: Bearer <token>\"",
           "# Authorization: see the manual page",
           "# The Bearer of this file is a person",
           "class = \"sk-folding-cube-container-of-dots\"",
           "key = \"scripts/2026-report-for-finance-v2\"",
           "\"cmd+shift+key\" = \"window.new_window_in_the_current_profile\"",
           "monkey = \"9f8a7b6c5d4e3f2a1b0c9d8e7f6a5b4c\"",
           "public_key = \"9f8a7b6c5d4e3f2a1b0c9d8e7f6a5b4c\"",
           "commit = \"9f8a7b6c5d4e3f2a1b0c9d8e7f6a5b4c\"",
       }) {
    Clean(line);
  }

  const std::vector<SecretFinding> last = LooksLikeSecret("a = 1\r\nb = 2\r\npassword = \"" + random + "\"");
  Check(last == std::vector<SecretFinding>({{3, SecretKind::kAssignment}}), "the last line, with no line break, in a file of another system");
  Check(LooksLikeSecret(Times(30, "password = \"" + random + "\"\n")).size() == kMaxSecretFindings, "at most ten lines are said");
  const std::string token = "ghp_" + std::string(36, 'a');
  Check(IdWithoutSecret("work.ci") == "work.ci" && IdWithoutSecret("").empty() && IdWithoutSecret("ghp_short") == "ghp_short", "an id that says nothing stays whole");
  Check(IdWithoutSecret(token) == "ghp_\u2026" && IdWithoutSecret("work." + token + ".ci") == "work.ghp_\u2026.ci" && IdWithoutSecret("eyJhbGciOiJI.eyJzdWIiOiIx.c2lnbmF0dXJl") == "eyJh\u2026", "of one that is a secret only the start is said");
  const std::string text = SecretFindingText({7, SecretKind::kGitHubToken});
  Check(text.starts_with("line 7 looks like it holds a secret (a GitHub token); put it in a secret"), "the sentence: " + text);
}

// A short text for a name that says it is a secret: held back from the history only.
void Literals() {
  for (const char* line : {
           "password = \"hunter2\"", "password = 'x'", "password=\"hunter2\"", "\"password\": \"hunter2\",", "{\"a\": 1, \"apiKey\": \"x\"}", "PASSPHRASE = \"open sesame\"", "const token = `abc`;", "let secret: string = \"x\"",
           "password: Optional[str] = \"x\"", "db.password = \"x\"", "config[\"password\"] = \"x\"", "os.environ['API_TOKEN'] = 'x'", "api_key = \"x\"", "API-Key: \"x\"", "dbPassword2 = \"x\"", "DBPASSWORD = \"x\"",
           "GITHUB_TOKEN_WORK=\"x\"", "export TOKEN='$X'", "password := \"x\"", "password ?" "?= \"x\"", ":password => \"x\"", "# password = \"x\"", "// don't tell: password = 'hunter2'", "password = b\"x\"",
           "password = f\"{user}1\"", "password = \"\"\"", "password = \"\"\"x\"\"\"", "password = \"pa$$word\"", "password = \"${user}1\"", "TOKEN=\"${TOKEN:-hunter2}\"", "run = \"PASSWORD=\\\"hunter2\\\" scripts/a\"",
           "\"{\\\"token\\\": \\\"x\\\"}\"", "const [token = \"x\"] = list", "[token=\"x\"]=list", "['password' => \"x\"]", "[password: \"x\"]", "[data-token=\"a\"] { } a { b: 1 } password = \"x\"", "<a data-token=\"accent\">",
           "\"secrets\": [\"\\u0068unter2\"]", "\"password\": \"\\u0078\"", "password = \"\\q\"", "sh -c 'PASSWORD=\"x\" run'", "passwords = [\"\", \"x\"]", "secrets = [\"NAME\", \"hunter2\"]", "secrets = \"hunter2\"", "password = (\"x\")", "--password=\"x\"", "password = \"{hunter2}\"",
           "password = \"{secret:not a name}\"", "password = \"{secret:NAME}1\"", "input.password.value = \"x\"", "a = \"b: c\"; password = \"x\"", "pwd = \"x\"", "  \tpassword\t=\t\"x\"\r",
       }) {
    Check(GivesSecretLiteral(std::string("a = 1\n") + line + "\nb = 2\n", true) && GivesSecretLiteral(line, false), std::string("a literal: ") + line);
  }
  for (const char* line : {
           "password = \"\"", "password = ''", "password = \"\"\"\"\"\"", "password = \"  \"", "password = \"{secret:NAME}\"", "token = \"Bearer {secret:NAME}\"", "password = getpass(\"Password: \")", "password = os.environ[\"PASSWORD\"]",
           "password = other", "password = \"${PASSWORD}\"", "password = \"${PASSWORD:-}\"", "password = \"${PASSWORD:-$OTHER}\"", "password = `${get()}`", "password=\"$(pass show \"my mail\")\"", "password=`security find-generic-password -s a`", "password = f\"{password}\"",
           "secrets = [\"NAME\", \"GIT_TOKEN\"]", "\"secrets\": [\"\\u0047IT_TOKEN\", \"\\u0041\"]", "\"token\": \"\\u007bsecret:NAME}\"",
           "[data-token=\"accent\"] { color: red }", "a[data-token='accent' i]::before, [ data-token = \"b\" s ] { }", "[data-token|=\"accent\"]", "[data-token~=\"accent\"]", "[token=\"accent\"][token=\"b\"]", "q('[data-token=\"accent\"]') === x", "q(\"[data-token=\\\"accent\\\"]\")", "token_type = \"bearer\"", "tokenUrl = \"https://example.com/\"", "password_field = \"#pw\"", "public_token = \"x\"", "keyword = \"x\"", "key = \"x\"", "tokens.color.primary = \"#fff\"",
           "if (token === \"x\") {", "if [ \"$token\" == \"x\" ]", "token != \"x\"", "label = \"Password: \"", "ask(\"Password: \", \"x\")", "ask('Password:' + \"x\")", "url = \"/?token=\" + t", "input[type=\"password\"] { color: red }",
           "type = \"password\"", "password_command = \"pass show mail\"", "std::password::Type = 1", "pass = \"yes\"", "tokens = [\"#a\"]", "\"title\" = \"Token\"",
       }) {
    Check(!GivesSecretLiteral(line, false) && !GivesSecretLiteral(line, true), std::string("no literal: ") + line);
  }
  // "$NAME" is a variable where a shell reads it, and not between single quotes; elsewhere it is a text.
  Check(!GivesSecretLiteral("TOKEN=\"$MY_TOKEN\"", true) && !GivesSecretLiteral("TOKEN=\"$1\"", true) && !GivesSecretLiteral("AUTH_TOKEN=\"Bearer $MY_TOKEN\"", true), "a variable in a script");
  Check(GivesSecretLiteral("token = \"$ecret\"", false) && GivesSecretLiteral("TOKEN='$ecret'", true), "a text that begins with a dollar sign");
  Holds("[data-token=\"gh" "p_" + Times(4, "aB3dE6gH9k") + "\"] { color: red }", SecretKind::kGitHubToken, "a token in a selector is still a token");
  Check(!LooksLikeSecret("password = \"" + Times(4, "aB3dE6gH9k") + "\"").empty() && LooksLikeSecret("password = \"hunter2\"").empty(), "the warning for a person is as it was");
}

// Each of these goes back over what it has read if a rule does: at a megabyte that takes minutes, and the test's own time limit ends it.
void Linear() {
  for (const char* part : {"key=", "key=key:", "?key=", "://a:b", "://", "bearer ", "authorization: ", "authorization", "eyJaaaaaaaa.", "a", "=", " ", "= ", "-----BEGIN ", "gh" "p_", "[\"", "&token=a", "\"key\" : ", "{secret:", "{secret:A}"}) {
    const std::string text = Times(2 * kMaxSecretScanBytes / std::string(part).size(), part);
    const std::vector<SecretFinding> found = LooksLikeSecret(text);
    Check(found.size() <= 1, std::string("one line has at most one finding: ") + part);
  }
  for (const char* part : {"token=", "token:", "token=\"", "token=\"$(", "token='$(token=\"$(token=`$(", "token=\\\"$(token=\"$(", "token=[\"\",", "token=[\"$(\",\"token=", "token: a ", "token: a|", "\"", "\\", "a.token.b.token_type=\"\"", "token=\"${", "token=\"$(((", "[token=\"a\"]", "[token=\"\\u0041\", ", "secrets=[\"\\u0041\",\"\\u0041\","}) {
    GivesSecretLiteral(Times(2 * kMaxSecretScanBytes / std::string(part).size(), part), true);
  }
  std::string far = std::string(kMaxSecretScanBytes, '\n') + "password = \"" + Times(4, "aB3dE6gH9k") + "\"";
  Check(LooksLikeSecret(far).empty(), "what is past the limit is not read");
}

}  // namespace

int main() {
  NamesAndValues();
  Lists();
  OnCommands();
  Environment();
  Missing();
  Uses();
  Echoes();
  Scanner();
  Literals();
  Linear();
  std::printf("%d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
