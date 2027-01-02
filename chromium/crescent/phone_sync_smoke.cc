// Copyright 2026 Crescent Authors. MIT License.
// The pure parts of phone sync in Settings: what the Hub service's answers are read as, the words for each refusal, and the pairing code's QR matrix (a code that a phone's
// camera can read: three finder patterns, a quiet zone, the module count of the standard). Synthetic answers.
#include <stdio.h>

#include <set>
#include <string>
#include <vector>

#include "base/at_exit.h"
#include "base/command_line.h"
#include "base/strings/string_util.h"
#include "base/strings/utf_string_conversions.h"
#include "crescent/phone_sync_model.h"
#include "crescent/phone_sync_qa.h"
#include "crescent/recovery_kit_name.h"

namespace {

int g_checks = 0;
int g_failures = 0;

void Check(bool ok, const std::string& what) {
  ++g_checks;
  if (!ok) {
    ++g_failures;
    fprintf(stderr, "FAIL %s\n", what.c_str());
  }
}

using namespace crescent::phone_sync;

void Requests() {
  const auto ok = ParseRequest(R"({"pairingId":"abc123","name":"Ana's iPhone","platform":"ios","checkNumber":"482 913","device":"d-1"})");
  Check(ok && ok->id == "abc123" && ok->name == "Ana's iPhone" && ok->platform == "ios" && ok->check_number == "482 913" && ok->device == "d-1", "a request is read");
  Check(!ParseRequest(R"({"name":"x","checkNumber":"482 913"})"), "a request without an id is refused");
  Check(!ParseRequest(R"({"pairingId":"abc","name":"x"})"), "a request without a check number is refused");
  Check(!ParseRequest("not json") && !ParseRequest("") && !ParseRequest("[1]"), "what is not an object is refused");
  const auto messy = ParseRequest(std::string(R"({"pairingId":"p","name":")") + "A\\u0000B\\u001bC\\nD" + std::string(100, 'x') + R"(","platform":"ios","checkNumber":"1 2"})");
  Check(messy && messy->name.find('\0') == std::string::npos && messy->name.find('\x1b') == std::string::npos && messy->name.find('\n') == std::string::npos && messy->name.size() == 64,
        "a phone's name has its control characters dropped and is cut at 64 bytes");
}

void Statuses() {
  const auto status = ParseStatus(R"({"ok":true,"device":"DESK","vault":"v","members":[{"device":"DESK","role":"founder"},{"device":"KIT","role":"recovery"},{"device":"PH1","role":"member"},{"device":"PH2","role":"member"}],"pendingMembership":{"ok":true,"kit":{"code":"X"},"record":null,"pairingId":null},"core":{}})");
  Check(status && status->device == "DESK" && status->phones.size() == 2 && status->phones[0].id == "PH1" && status->phones[1].id == "PH2", "the phones are the members that are not this desktop or the Kit's key");
  Check(status && status->kit_unconfirmed, "a pending Kit is reported");
  const auto confirmed = ParseStatus(R"({"ok":true,"device":"DESK","members":[{"device":"DESK","role":"founder"}],"pendingMembership":{"ok":true,"kit":null,"record":null,"pairingId":null}})");
  Check(confirmed && confirmed->phones.empty() && !confirmed->kit_unconfirmed, "no phones and no pending Kit");
  Check(!ParseStatus(R"({"ok":false,"error":"NOT_READY"})") && !ParseStatus("garbage"), "a refusal or garbage is not a status");
  const auto sloppy = ParseStatus(R"({"ok":true,"device":"D","members":[1,"x",{"role":"member"},{"device":"P","role":"member"}]})");
  Check(sloppy && sloppy->phones.size() == 2, "members that are not objects are skipped (an object without a device is an empty id)");
  // After a move of the Hub (issue #274) the founder is another computer: it is listed as a device like any member.
  const auto moved = ParseStatus(R"({"ok":true,"device":"NEWHUB","members":[{"device":"OLDHUB","role":"founder"},{"device":"KIT","role":"recovery"},{"device":"NEWHUB","role":"member"},{"device":"PH1","role":"member"}]})");
  Check(moved && moved->phones.size() == 2 && moved->phones[0].id == "OLDHUB" && moved->phones[0].role == "member" && moved->phones[1].id == "PH1",
        "the old Hub that founded the vault is listed on the new Hub, as a member; the new Hub itself and the Kit are not");
}

// 2026-12-12: device titles on the Hub computer's list. A former Hub is a computer, a phone is named by what it reports, two of the same name are numbered, never told apart by id pieces.
void DeviceNames() {
  // The founder of the vault (the previous Hub after a move) is marked, and a phone is not.
  const auto moved = ParseStatus(R"({"ok":true,"device":"NEWHUB","members":[{"device":"z1TIHEabcdef","role":"founder"},{"device":"KIT","role":"recovery"},{"device":"NEWHUB","role":"member"},{"device":"PH1","role":"member"}]})");
  Check(moved && moved->phones.size() == 2 && moved->phones[0].former_hub && !moved->phones[1].former_hub, "the previous Hub is marked as a former Hub, a phone is not");
  // With no name kept it is still a computer: never "Phone z1TIHE…".
  const std::u16string unnamed_former = DeviceTitle(moved->phones[0]);
  Check(unnamed_former == u"Former Hub computer" && unnamed_former.find(u"Phone") == std::u16string::npos && unnamed_former.find(u"z1TIHE") == std::u16string::npos, "a former Hub with no name is not called a phone and shows no id");
  // With a name (the Hub computer's own, carried through the move) it shows that name and its platform.
  Device named = moved->phones[0];
  DeviceLabels labels;
  labels["z1TIHEabcdef"] = {"Mac mini", "macos"};
  std::vector<Device> devices = {named};
  LabelDevices(&devices, labels);
  Check(DeviceTitle(devices[0]) == u"Mac mini · Mac", "a former Hub computer shows the name it had");
  Check(RemovedDeviceText(devices[0]) == u"“Mac mini” was removed and is signed out of your account. Nothing on it was deleted.", "a removed former Hub is signed out of the account");
  Check(RemovedDeviceText(moved->phones[0]).find(u"signed out of your account") != std::u16string::npos, "an unnamed former Hub is still a computer when it is removed");
  Check(SyncCardTitle({moved->phones[0]}) == u"Phones and Macs", "a former Hub among the devices: Phones and Macs");
  // The name the previous Hub gets on the new Hub's list through a move: what it called itself, else what the list held, else "Mac".
  Check(FormerHubName("Mac mini", "") == "Mac mini" && FormerHubName("", "Studio") == "Studio" && FormerHubName("", "") == "Mac" && FormerHubName("\x01\x02", "  ") == "Mac", "the previous Hub keeps its name through a move");
  Check(FormerHubName("Sam’s Mac mini", "Old") == "Sam’s Mac mini", "the name the Hub reports wins over an older one");
  Check(FormerHubName("", "", "windows") == "Computer" && FormerHubName("DESKTOP", "", "windows") == "DESKTOP", "a PC that was the Hub and has no name is not called a Mac");

  // A phone shows the name it reports; a phone named after itself needs no platform.
  Check(DeviceTitle({"p1", "member", "iPhone", "ios"}) == u"iPhone" && DeviceTitle({"p1", "member", "iPhone 12 Pro Max", "ios"}) == u"iPhone 12 Pro Max" && DeviceTitle({"p1", "member", "iPad Pro", "ios"}) == u"iPad Pro",
        "a phone shows the name it reports");
  Check(DeviceTitle({"p1", "member", "Ana", "ios"}) == u"Ana · iPhone or iPad", "a name that does not say what it is keeps its platform");
  // Two phones with the same name are numbered by id, so the numbers are stable whatever order the Hub lists them in.
  const std::vector<Device> two = {{"bbb", "member", "iPhone", "ios"}, {"aaa", "member", "iPhone", "ios"}};
  const std::vector<std::u16string> titles = DeviceTitles(two);
  Check(titles.size() == 2 && titles[1] == u"iPhone" && titles[0] == u"iPhone (2)", "two phones named alike: iPhone and iPhone (2)");
  const std::vector<Device> reversed = {two[1], two[0]};
  const std::vector<std::u16string> back = DeviceTitles(reversed);
  Check(back[0] == u"iPhone" && back[1] == u"iPhone (2)", "the number follows the device, not the order of the list");
  const std::vector<Device> three = {{"c", "member", "iPhone", "ios"}, {"a", "member", "IPHONE", "ios"}, {"b", "member", "iPhone", "ios"}, {"d", "member", "Pixel", "android"}, {"e", "member", "", ""}};
  const std::vector<std::u16string> many = DeviceTitles(three);
  Check(many[1] == u"IPHONE" && many[2] == u"iPhone (2)" && many[0] == u"iPhone (3)" && many[3] == u"Pixel · Android phone" && many[4] == u"Phone e", "three of one name: none, (2), (3); case is ignored, others untouched");
  Check(DeviceTitles({}).empty() && DeviceTitles({{"x", "member", "iPhone", "ios"}})[0] == u"iPhone", "an empty list, a single device");
  for (const std::u16string& title : many) Check(title.find(u"…") == std::u16string::npos || title.rfind(u"Phone ", 0) == 0, "no title is an id piece except a phone with no name");

  // Names that arrive are plain text and short: controls, direction marks and invalid UTF-8 dropped, spaces tidied, cut at 64 characters (not in the middle of a letter).
  Check(SanitizeDeviceName("  Ana’s   iPhone \n") == "Ana’s iPhone", "spaces are tidied and the ends trimmed");
  Check(SanitizeDeviceName(std::string("A\xE2\x80\xAE") + "B" + "\xE2\x80\x8B" + "C" + "\x07") == "ABC", "direction marks, zero-width characters and controls are dropped");
  Check(SanitizeDeviceName(std::string("ok\xFF\xC0\xAF") + "fine") == "okfine", "bytes that are not UTF-8 are dropped");
  Check(SanitizeDeviceName("").empty() && SanitizeDeviceName(" \t ").empty(), "nothing in, nothing out");
  std::string accents;
  for (int i = 0; i < 100; ++i) accents += "\xC3\xA9";  // 100 x "é" (2 bytes each)
  const std::string cut = SanitizeDeviceName(accents);
  Check(cut.size() == 128 && base::IsStringUTF8(cut), "cut at 64 characters, never in the middle of one");
  Check(SanitizeDeviceName(std::string(100, 'x')).size() == 64, "a long ASCII name is cut at 64");
  // Review of PR #366 (2026-12-12): numbering follows the order the devices joined, not their (random) ids.
  // An old phone whose id sorts AFTER a newer phone's keeps its name; the new one is "(2)".
  {
    Device old_phone{"zzz", "member", "iPhone", "ios"};
    old_phone.joined = 1;
    Device new_phone{"aaa", "member", "iPhone", "ios"};
    new_phone.joined = 2;
    const std::vector<std::u16string> by_join = DeviceTitles({new_phone, old_phone});
    Check(by_join[1] == u"iPhone" && by_join[0] == u"iPhone (2)", "the phone that joined first keeps the plain name, whatever its id");
    // Stable as devices come and go: a third phone joining later changes neither of them; the new phone is the third.
    Device third{"mmm", "member", "iPhone", "ios"};
    third.joined = 3;
    const std::vector<std::u16string> with_third = DeviceTitles({new_phone, old_phone, third});
    Check(with_third[1] == u"iPhone" && with_third[0] == u"iPhone (2)" && with_third[2] == u"iPhone (3)", "a later phone does not renumber the earlier ones");
    // The first one is removed: the remaining ones are renumbered in the same order (the second becomes the first).
    const std::vector<std::u16string> after_removal = DeviceTitles({new_phone, third});
    Check(after_removal[0] == u"iPhone" && after_removal[1] == u"iPhone (2)", "after a removal the order of joining still decides");
    // A device with a recorded join order comes after a legacy one (joined 0), which is ordered by id.
    Device legacy{"zzz2", "member", "iPhone", "ios"};
    const std::vector<std::u16string> mixed = DeviceTitles({new_phone, legacy});
    Check(mixed[1] == u"iPhone" && mixed[0] == u"iPhone (2)", "a device kept before the order was recorded is the older one");
    // The text the Hub shows after Remove uses the same number.
    Check(RemovedDeviceText(new_phone, {new_phone, old_phone}) == u"“iPhone (2)” was removed. It no longer syncs; nothing on it was deleted.", "a removed second phone is named as the list names it");
    Check(RemovedDeviceText(old_phone, {new_phone, old_phone}) == u"“iPhone” was removed. It no longer syncs; nothing on it was deleted.", "a removed first phone is named as the list names it");
    // A device that is literally called "iPhone (2)": no two titles come out the same.
    Device literal{"lit", "member", "iPhone (2)", "ios"};
    literal.joined = 2;
    Device plain_a{"p1", "member", "iPhone", "ios"};
    plain_a.joined = 1;
    Device plain_b{"p2", "member", "iPhone", "ios"};
    plain_b.joined = 3;
    const std::vector<std::u16string> clash = DeviceTitles({plain_a, literal, plain_b});
    Check(clash[0] == u"iPhone" && clash[1] == u"iPhone (2)" && clash[2] == u"iPhone (3)", "a phone called iPhone (2) keeps it; the next iPhone is (3)");
    // Literal name joined AFTER the numbered one: it is the one that gets another number.
    Device literal_late{"lit2", "member", "iPhone (2)", "ios"};
    literal_late.joined = 4;
    const std::vector<std::u16string> late = DeviceTitles({plain_a, plain_b, literal_late});
    Check(late[0] == u"iPhone" && late[1] == u"iPhone (2)" && late[2] == u"iPhone (2) (2)", "a phone called iPhone (2) that joined later still gets a title of its own");
    Check(std::set<std::u16string>(clash.begin(), clash.end()).size() == 3 && std::set<std::u16string>(late.begin(), late.end()).size() == 3, "titles in one list are all different");
  }
  // The order of joining is kept in devices.json, and the next number is one more than any kept.
  {
    DeviceLabels kept;
    Check(NextJoinedNumber(kept) == 1, "the first device to join is 1");
    kept["a"] = {"iPhone", "ios", 1};
    kept["b"] = {"iPhone", "ios", 2};
    Check(NextJoinedNumber(kept) == 3, "the next device is one after the last");
    const DeviceLabels round_trip = ParseDeviceLabels(SerializeDeviceLabels(kept));
    Check(round_trip == kept && round_trip.at("b").joined == 2, "the order of joining is written and read back");
    const DeviceLabels legacy = ParseDeviceLabels(R"({"x":{"name":"iPhone","platform":"ios"},"y":{"name":"Pixel","platform":"android","joined":-5}})");
    Check(legacy.at("x").joined == 0 && legacy.at("y").joined == 0 && NextJoinedNumber(legacy) == 1, "a file without the order, or with a number that is not one, gives 0");
    std::vector<Device> listed = {{"b", "member", "", ""}, {"a", "member", "", ""}};
    LabelDevices(&listed, kept);
    Check(listed[0].joined == 2 && listed[1].joined == 1, "the order is put on the listed devices");
  }

  // Review of PR #366: more of what a name must not carry, and where it may be cut.
  Check(SanitizeDeviceName(std::string("A\xD8\x9C") + "B") == "AB", "the Arabic letter mark is dropped");
  Check(SanitizeDeviceName(std::string("A\xF3\xA0\x80\x81") + "B\xF3\xA0\x81\xBF") == "AB", "tag characters are dropped");
  Check(SanitizeDeviceName(std::string("A\xE1\x85\x9F") + "B\xE3\x85\xA4" + "C\xEF\xBE\xA0" + "D") == "ABCD", "the Hangul fillers are dropped");
  Check(SanitizeDeviceName("A\tB\nC\r\nD") == "A B C D", "tabs and line breaks become spaces");
  Check(SanitizeDeviceName("A \t\n  B") == "A B", "runs of spaces and tabs become one space");
  Check(SanitizeDeviceName(std::string("\xE2\x80\x8D") + "A" + "\xE2\x80\x8D" + "\xE2\x80\x8D" + "B" + "\xE2\x80\x8D") == "A\xE2\x80\x8D" "B", "a joiner stays between two characters and goes at the ends and when doubled");
  Check(SanitizeDeviceName(std::string("A") + "\xE2\x80\x8C" + "B") == "A\xE2\x80\x8C" "B", "a non-joiner stays inside a name");
  Check(SanitizeDeviceName(std::string("A\xE2\x80\x8D") + " B") == "A B", "a joiner before a space has nothing to join");
  {
    // 63 letters then "e" + a combining acute (2 code points): the cut would split the letter from its accent, so it backs off in front of the "e".
    const std::string accent = "\xCC\x81";
    const std::string name = std::string(63, 'x') + "e" + accent + "tail";
    const std::string accent_cut = SanitizeDeviceName(name);
    Check(accent_cut == std::string(63, 'x') && base::IsStringUTF8(accent_cut), "a name is not cut between a letter and its accent");
    // 64 code points exactly: kept whole.
    Check(SanitizeDeviceName(std::string(63, 'x') + "e").size() == 64 && SanitizeDeviceName(std::string(62, 'x') + "e" + accent).size() == 65, "64 characters are kept");
    // A family emoji joined by ZWJ is not split at the cut (U+1F469 U+200D U+1F469): cut in front of the sequence.
    const std::string woman = "\xF0\x9F\x91\xA9", zwj = "\xE2\x80\x8D";
    const std::string family = woman + zwj + woman;
    const std::string joined = std::string(62, 'x') + family + "end";
    const std::string cut_family = SanitizeDeviceName(joined);
    Check(cut_family == std::string(62, 'x') && base::IsStringUTF8(cut_family), "an emoji sequence joined by ZWJ is not split");
    // A flag is two regional indicators: not split.
    const std::string flag = "\xF0\x9F\x87\xA9\xF0\x9F\x87\xAA";  // U+1F1E9 U+1F1EA
    const std::string cut_flag = SanitizeDeviceName(std::string(63, 'x') + flag + "end");
    Check(cut_flag == std::string(63, 'x'), "a flag is not split into half a flag");
    // The cut leaves no space or joiner at the end.
    Check(SanitizeDeviceName(std::string(63, 'x') + " yyyy") == std::string(63, 'x'), "a cut does not leave a space at the end");
    // One unbroken run of marks longer than the limit is still cut (no empty name).
    std::string many_marks = "x";
    for (int i = 0; i < 100; ++i) many_marks += accent;
    Check(SanitizeDeviceName(many_marks).size() == 1 + 63 * 2, "a run of marks with no safe place is cut at the limit");
  }
  const DeviceLabels reported = ParseDeviceLabels(R"({"p":{"name":"  iPhone\u202e 12  Pro Max  ","platform":"ios"}})");
  Check(reported.size() == 1 && reported.at("p").name == "iPhone 12 Pro Max", "the name a phone reports is read as plain text");
}

void OpenResults() {
  const Opened founded = ParseOpened(R"({"ok":true,"state":"founded","kit":"CRKIT2-AAAA"})");
  Check(founded.ok && founded.state == "founded" && founded.kit == "CRKIT2-AAAA" && founded.error.empty(), "a founded vault with its Kit");
  const Opened reopened = ParseOpened(R"({"ok":true,"state":"opened","resume":{"ok":true}})");
  Check(reopened.ok && reopened.state == "opened" && reopened.kit.empty(), "a reopened vault has no Kit to show");
  const Opened refused = ParseOpened(R"({"ok":false,"error":"HUB_MISMATCH","message":"..."})");
  Check(!refused.ok && refused.error == "HUB_MISMATCH", "a refusal carries its code");
  Check(!ParseOpened("nope").ok && ParseOpened("nope").error == "INTERNAL", "garbage is an internal error");
  Check(!ParseOpened(R"({"ok":false})").ok && ParseOpened(R"({"ok":false})").error == "INTERNAL", "a refusal with no code is an internal error");
  Check(ErrorOf(R"({"ok":false,"error":"CODE_EXPIRED"})") == "CODE_EXPIRED" && ErrorOf(R"({"ok":true})").empty() && ErrorOf("{").empty() && ErrorOf(R"({"ok":false})") == "INTERNAL", "the code of an answer");
}

void PairingUrls() {
  const std::string url = "crescent-pair://v2?d=" + std::string(500, 'A');
  const auto ok = ParsePairingUrl(R"({"ok":true,"url":")" + url + R"("})");
  Check(ok && *ok == url, "a pairing URL is read");
  Check(!ParsePairingUrl(R"({"ok":true,"url":"https://example.com/"})"), "a URL of another kind is refused");
  Check(!ParsePairingUrl(R"({"ok":true,"url":"crescent-pair://v1?d=AA"})"), "another version is refused");
  Check(!ParsePairingUrl(R"({"ok":false,"url":"crescent-pair://v2?d=AA"})"), "a refused answer has no URL");
  Check(ParsePairingExpiry(R"({"ok":true,"expires":1795500000123,"url":"x"})") == std::optional<int64_t>(1795500000123), "a code's expiry is read as milliseconds");
  Check(!ParsePairingExpiry(R"({"ok":true,"url":"x"})") && !ParsePairingExpiry(R"({"ok":false,"expires":5})") && !ParsePairingExpiry(R"({"ok":true,"expires":-1})") && !ParsePairingExpiry("junk"), "no expiry when there is none, or it is refused or nonsense");
  Check(!ParsePairingUrl(R"({"ok":true,"url":"crescent-pair://v2?d=)" + std::string(3000, 'A') + R"("})"), "an absurdly long one is refused");
}

// The QA trace writes an event's name, counts and codes, and no secret or anything of a person's.
void QaTrace() {
  for (const char* field : {"event", "port", "state", "advertising", "bonjourError", "error", "ops", "skipped", "actions", "made", "refused", "reached", "reason", "beforeDelete", "recordChanged", "tabs", "sharing", "unpinned", "forgot", "deleted", "unnamed"}) {
    Check(IsQaTraceField(field), std::string(field) + " is traced");
  }
  Check(IsQaTracedNode("pin") && IsQaTracedNode("space") && IsQaTracedNode("folder") && IsQaTracedNode("profile"), "a pin, a Space, a folder and a Profile are traced");
  Check(!IsQaTracedNode("tab"), "an open tab is never traced with its address, title or name");
  Check(QaSharing(true, true) == std::optional<bool>(true) && QaSharing(true, false) == std::optional<bool>(false), "once the setting has loaded the trace says what it is, on or off");
  Check(!QaSharing(false, true).has_value() && !QaSharing(false, false).has_value(), "before it has loaded the trace says nothing (not \"off\")");
  for (const char* field : {"code", "url", "kit", "id", "name", "check", "checkNumber", "pairingId", "pairing-url", "token", "secret", "device", "Event", "events", "", "URL"}) {
    Check(!IsQaTraceField(field), std::string("'") + field + "' is never traced");
  }
}

void RememberedPorts() {
  Check(ParseRememberedPort("52481") == std::optional<int>(52481), "a port kept from the last run is read");
  Check(ParseRememberedPort(" 52481\n") == std::optional<int>(52481), "white space around it is allowed");
  Check(ParseRememberedPort("1024") == std::optional<int>(1024) && ParseRememberedPort("65535") == std::optional<int>(65535), "both ends of the range are allowed");
  Check(!ParseRememberedPort("1023") && !ParseRememberedPort("80") && !ParseRememberedPort("0") && !ParseRememberedPort("65536") && !ParseRememberedPort("99999"), "a port outside 1024..65535 is not used");
  Check(!ParseRememberedPort("") && !ParseRememberedPort("  \n") && !ParseRememberedPort("abc") && !ParseRememberedPort("52481x") && !ParseRememberedPort("-5") && !ParseRememberedPort("5248 1") && !ParseRememberedPort("+5248"), "nothing that is not a plain number is used");
  Check(!ParseRememberedPort("000052481") && !ParseRememberedPort("123456789012345678901234567890"), "a very long one is not used (and cannot overflow)");
}

void Words() {
  for (const char* code : {"SECRETS_UNREADABLE", "SECRETS_UNAVAILABLE", "KEY_LOST", "STORE_UNAVAILABLE", "HUB_MISMATCH", "STORES_INCONSISTENT", "RESUME_FAILED", "KEY_MISMATCH", "LISTEN_FAILED",
                           "NO_ROUTE", "NOT_RUNNING", "NOT_READY", "RECOVERY_REQUIRED", "CODE_EXPIRED", "NO_SUCH_DEVICE", "BAD_CONFIG", "SETTINGS_NOT_SAVED", "SETTINGS_NOT_CLEARED"}) {
    const std::string text = base::UTF16ToUTF8(ErrorText(code));
    Check(text.size() > 20 && text.find("unexpected problem") == std::string::npos && text.find(code) == std::string::npos, std::string(code) + " has words of its own, not the code");
  }
  // The Keychain refusal says what to choose and what to answer when macOS asks: Try again asks the Keychain again, so the words are the way through, not "wait a moment".
#if defined(_WIN32)
  Check(ErrorText("SECRETS_UNAVAILABLE") == u"Windows didn’t let Crescent protect the sync keys just now. Choose Try again. If it keeps happening, restart this PC.",
        "a Windows refusal to protect the keys says what to choose, and names no Keychain");
#else
  Check(ErrorText("SECRETS_UNAVAILABLE") == u"macOS didn’t let Crescent use the Keychain. Choose Try again, and when macOS asks, enter your Mac login password and choose Always Allow.",
        "the Keychain refusal says what to choose, and what to answer when macOS asks");
#endif
  const std::string refused = base::UTF16ToUTF8(ErrorText("SECRETS_UNAVAILABLE"));
  Check(refused.find("in a moment") == std::string::npos && refused.find("wouldn") == std::string::npos, "the old words that told the person to wait are gone");
  const std::string unknown = base::UTF16ToUTF8(ErrorText("SOMETHING_NEW"));
  Check(unknown.find("unexpected problem") != std::string::npos && unknown.find("SOMETHING_NEW") != std::string::npos, "an unknown code is said plainly, with the code for support");
  Check(base::UTF16ToUTF8(ErrorText(std::string(200, 'Z'))).size() < 200, "a very long code is cut");
  for (const char* code : {"UNAUTHORIZED", "NOT_FOUND", "BAD_REQUEST", "STORAGE", "BUSY", "UNAVAILABLE", "RATE_LIMITED", "RECORD_UNREADABLE"}) {
    Check(base::UTF16ToUTF8(ErrorText(code)).find("unexpected problem") == std::string::npos, std::string(code) + " has words of its own");
  }
  for (const char* retry : {"BUSY", "UNAVAILABLE", "RATE_LIMITED", "NOT_READY"}) Check(IsRetryable(retry), std::string(retry) + " can be tried again");
  for (const char* over : {"UNAUTHORIZED", "NOT_FOUND", "BAD_REQUEST", "CODE_EXPIRED", "RECOVERY_REQUIRED", "STORAGE", "INTERNAL", "CRYPTO", "", "SOMETHING_NEW"}) Check(!IsRetryable(over), std::string("'") + over + "' is over, not retried");
  // F1 (two-Mac QA): a Mac that only joined another Mac's Hub was told "Phone sync is off. Your paired phones and Recovery Kit are kept." It has none to keep.
  Check(TurnedOffNote(false).empty(), "a Mac that never hosted phone sync is not told its phones and Recovery Kit are kept");
  Check(base::UTF16ToUTF8(TurnedOffNote(true)).find("paired phones and Recovery Kit are kept") != std::string::npos, "a Mac that hosted phone sync is told what is kept");
  Check(BonjourNote(0).empty(), "no note when Bonjour started");
  Check(base::UTF16ToUTF8(BonjourNote(-65555)).find("Local Network") != std::string::npos && base::UTF16ToUTF8(BonjourNote(-65555)).find("Pairing with the code works") != std::string::npos,
        "a refused local network is explained, with where to allow it, and that pairing still works");
  Check(base::UTF16ToUTF8(BonjourNote(-65548)).find("-65548") != std::string::npos && base::UTF16ToUTF8(BonjourNote(-65548)).find("Pairing with the code works") != std::string::npos, "another code is said with its number");
  {
    const crescent::phone_sync::AskToJoin ask = crescent::phone_sync::AskToJoinText({"id", "Ana's iPhone", "ios", "482 913"});
    Check(ask.title == u"“Ana's iPhone” wants to sync with this computer" && ask.number == u"482 913" && ask.caption == u"Its screen shows" && ask.text.starts_with(u"This iPhone or iPad is signed in to your Crescent account."),
          "what a Hub computer asks");
    Check(crescent::phone_sync::AskToJoinText({"id", "", "", "1"}).title.starts_with(u"A device wants"), "a device with no name");
    Check(crescent::phone_sync::TurnedAwayFor(1).is_zero() && crescent::phone_sync::TurnedAwayFor(2) == base::Minutes(10) && crescent::phone_sync::TurnedAwayFor(3).is_max(),
          "a device turned away may ask once more; after that it waits");
  }
  Check(PlatformName("ios") == u"iPhone or iPad" && PlatformName("android") == u"Android phone" && PlatformName("") == u"Phone" && PlatformName("<b>x</b>") == u"Phone", "platform names");
  Check(ShortDeviceId("5tBPeSabcdefgh") == u"5tBPeS…" && ShortDeviceId("abc") == u"abc" && ShortDeviceId("") == u"", "device ids are shortened for a list");
  // B4: the Hub Mac's device list names a Mac with its platform.
  Check(PlatformName("macos") == u"Mac", "a Mac is a Mac");
  Check(PlatformName("windows") == u"Windows computer" && crescent::phone_sync::AskToJoinText({"id", "DESKTOP", "windows", "1"}).text.starts_with(u"This Windows computer is signed in"), "a Windows computer is not called a Mac");
  DeviceLabels labels;
  labels["dev-a"] = {"MacBook Pro", "macos"};
  labels["dev-b"] = {"Pixel", "android"};
  const std::string text = SerializeDeviceLabels(labels);
  const DeviceLabels back = ParseDeviceLabels(text);
  Check(back == labels, "the labels survive their file");
  Check(ParseDeviceLabels("not json").empty() && ParseDeviceLabels("[1]").empty() && ParseDeviceLabels("").empty(), "text that is not a record gives no labels");
  const DeviceLabels odd = ParseDeviceLabels(R"({"x":{"name":"A\u0001B<i>","platform":"MacOS!!"},"y":5,"":{"name":"n"}})");
  Check(odd.size() == 1 && odd.at("x").name == "AB<i>" && odd.at("x").platform == "ac", "a name is printable text and a platform is a-z0-9 only");
  std::vector<Device> devices = {{"dev-a", "member", "", ""}, {"dev-c", "member", "", ""}};
  LabelDevices(&devices, labels);
  Check(DeviceTitle(devices[0]) == u"MacBook Pro · Mac" && DeviceTitle(devices[1]) == u"Phone dev-c" && devices[0].platform == "macos", "a labelled device is named with its platform, an unlabelled one by its id");
  Check(DeviceTitle({"dev-b", "member", "Pixel", "android"}) == u"Pixel · Android phone" && DeviceTitle({"dev-d", "member", "Mystery", "plan9"}) == u"Mystery · Phone", "other platforms");
  // A Hub made after the vault was somewhere else: the names the devices wrote into the vault meanwhile are newer than the list an earlier Hub kept.
  {
    DeviceLabels kept;
    kept["dev-a"] = {"Old name", "macos", 1};
    kept["dev-b"] = {"Pixel", "android", 2};
    const std::string tree = R"({"ok":true,"state":{"collections":{"devices":{
        "dev-a":{"value":{"name":"Desk Mac","platform":"macos"}},
        "dev-b":{"value":{"name":"","platform":"android"}},
        "dev-n":{"value":{"name":"Kitchen\u0001 Mac","platform":"macos"}},
        "dev-x":{"gone":true}}}}})";
    const DeviceLabels now = WithTreeLabels(kept, tree);
    Check(now.size() == 3 && now.at("dev-a") == DeviceLabel{"Desk Mac", "macos", 1}, "a device renamed meanwhile has its new name and keeps its number");
    Check(now.at("dev-b") == kept.at("dev-b"), "a label with no name leaves the kept one");
    Check(now.at("dev-n") == DeviceLabel{"Kitchen Mac", "macos", 3}, "a device added meanwhile is named, numbered after the others, and its name is cleaned as any is");
    Check(WithTreeLabels(kept, "") == kept && WithTreeLabels(kept, "not json") == kept && WithTreeLabels(kept, R"({"ok":false,"error":"NOT_READY"})") == kept, "what is no tree changes nothing");
    DeviceLabels listed = kept;
    Check(TakeNewNames(&listed, {{"dev-a", "Desk\u0001 Mac"}, {"dev-z", "Stranger"}}) && listed.at("dev-a") == DeviceLabel{"Desk Mac", "macos", 1} && listed.size() == 2 && listed.at("dev-b") == kept.at("dev-b"),
          "a computer renamed since it joined is listed by its new name, keeping its number, and nothing is added");
    Check(!TakeNewNames(&listed, {{"dev-a", "Desk Mac"}, {"dev-b", ""}}) && !TakeNewNames(&listed, {{"dev-a", "Computer"}}) && listed.at("dev-a").name == "Desk Mac", "the same name, none, or an older version's \"Computer\" change nothing");
    const DeviceLabels fresh = WithTreeLabels({}, tree);
    Check(fresh.size() == 2 && fresh.at("dev-a").name == "Desk Mac" && fresh.at("dev-n").name == "Kitchen Mac", "with no list kept, the vault's names are the list");
  }
  // 2026-12-06 (J16): Remove says which device, and the card is not only about phones once a Mac is listed.
  Check(RemovedDeviceText({"dev-a", "member", "Sam’s Mac Mini", "macos"}) == u"“Sam’s Mac Mini” was removed and is signed out of your account. Nothing on it was deleted.", "the removed Mac is named, and signed out");
  Check(RemovedDeviceText({"dev-b", "member", "Pixel", "android"}) == u"“Pixel” was removed. It no longer syncs; nothing on it was deleted.", "a removed phone no longer syncs");
  Check(RemovedDeviceText({"dev-c", "member", "", ""}) == u"Phone dev-c was removed. It no longer syncs; nothing on it was deleted.", "a device with no name is called as the list calls it");
  Check(SyncCardTitle({}) == u"Phone sync" && SyncCardTitle({{"dev-b", "member", "Pixel", "android"}}) == u"Phone sync", "only phones: Phone sync");
  Check(SyncCardTitle({{"dev-b", "member", "Pixel", "android"}, {"dev-a", "member", "MacBook Pro", "macos"}}) == u"Phones and Macs", "a Mac among the devices: Phones and Macs");
  // The notice that a Space was deleted on another device names the device when the Hub Mac knows it (2026-12-06: it said "another device" for a Mac it had named).
  Check(WhoRemoved({"dev-a"}, labels) == "MacBook Pro", "one named device");
  Check(WhoRemoved({"dev-a", "dev-a"}, labels) == "MacBook Pro", "the same device for two Spaces");
  Check(WhoRemoved({"dev-a", "dev-b"}, labels) == "another device", "two devices");
  Check(WhoRemoved({"dev-a", ""}, labels) == "another device" && WhoRemoved({"dev-z"}, labels) == "another device" && WhoRemoved({}, labels) == "another device", "one that is not known, or none");
  labels["dev-n"] = {"", "macos"};
  Check(WhoRemoved({"dev-n"}, labels) == "another device", "a device with no name");
  // The new device an approval made: exactly one that nothing knew.
  const std::set<std::string> before = {"dev-a"};
  Check(NewDeviceAfterApproval(before, {{"dev-a", "member", "", ""}}, {}).empty(), "no new device yet");
  Check(NewDeviceAfterApproval(before, {{"dev-a", "member", "", ""}, {"dev-new", "member", "", ""}}, {}) == "dev-new", "the one new device is the one approved");
  Check(NewDeviceAfterApproval(before, {{"dev-a", "member", "", ""}, {"dev-new", "member", "", ""}, {"dev-other", "member", "", ""}}, {}).empty(), "two new devices are never guessed at");
  DeviceLabels known = {{"dev-new", {"Already", "ios"}}};
  Check(NewDeviceAfterApproval(before, {{"dev-a", "member", "", ""}, {"dev-new", "member", "", ""}}, known).empty(), "a device that is labelled already is not the new one");
}

bool At(const QrMatrix& m, int x, int y) {
  return m.dark[static_cast<size_t>(y) * static_cast<size_t>(m.size) + static_cast<size_t>(x)];
}

// A finder pattern: a 7x7 dark ring, a light ring inside it, a 3x3 dark centre, at (x0, y0).
bool Finder(const QrMatrix& m, int x0, int y0) {
  for (int y = 0; y < 7; ++y) {
    for (int x = 0; x < 7; ++x) {
      const bool ring = x == 0 || x == 6 || y == 0 || y == 6;
      const bool centre = x >= 2 && x <= 4 && y >= 2 && y <= 4;
      if (At(m, x0 + x, y0 + y) != (ring || centre)) {
        return false;
      }
    }
  }
  return true;
}

void Qr() {
  const std::string url = "crescent-pair://v2?d=" + std::string(560, 'B');
  const QrMatrix m = MakeQr(url);
  Check(m.size > 0 && m.dark.size() == static_cast<size_t>(m.size) * static_cast<size_t>(m.size), "a QR matrix is made for a pairing code");
  Check((m.size - 8 - 17) % 4 == 0 && m.size - 8 >= 21, "its size is a QR version's: 17 + 4 * version modules, plus the quiet zone (" + std::to_string(m.size) + ")");
  bool quiet = true;
  for (int i = 0; i < m.size; ++i) {
    for (int q = 0; q < 4; ++q) {
      quiet = quiet && !At(m, i, q) && !At(m, i, m.size - 1 - q) && !At(m, q, i) && !At(m, m.size - 1 - q, i);
    }
  }
  Check(quiet, "four light modules all round");
  Check(Finder(m, 4, 4) && Finder(m, m.size - 4 - 7, 4) && Finder(m, 4, m.size - 4 - 7), "the three finder patterns are where a reader looks for them");
  int dark = 0;
  for (bool d : m.dark) dark += d ? 1 : 0;
  Check(dark > m.size * m.size / 5 && dark < m.size * m.size * 4 / 5, "dark and light modules are balanced like data, not blank or solid");
  const QrMatrix again = MakeQr(url);
  Check(again.dark == m.dark, "the same text gives the same matrix");
  Check(MakeQr(url + "x").dark != m.dark, "another text gives another");
  Check(MakeQr(std::string(10000, 'q')).size == 0, "text too long for a QR code gives an empty matrix");
  Check(MakeQr("").size >= 0, "empty text does not crash");
}

}  // namespace

// BEGIN recovery-kit-name-smoke
// The Recovery Kit file "Download Recovery Kit" writes to the download folder is named so that no earlier file is ever replaced: the first name, then numbered ones.
void KitDownloadNames() {
  using crescent::phone_sync::kKitDownloadAttempts;
  using crescent::phone_sync::KitDownloadName;
  Check(KitDownloadName(1) == "Crescent Recovery Kit.txt", "the first name is plain");
  Check(KitDownloadName(2) == "Crescent Recovery Kit (2).txt", "the next is numbered from 2, not 1");
  Check(KitDownloadName(3) == "Crescent Recovery Kit (3).txt" && KitDownloadName(12) == "Crescent Recovery Kit (12).txt", "and counts up");
  Check(KitDownloadName(0) == KitDownloadName(1) && KitDownloadName(-5) == KitDownloadName(1), "a number below one is the first name");
  std::set<std::string> seen;
  bool clean = true;
  for (int attempt = 1; attempt <= kKitDownloadAttempts; ++attempt) {
    const std::string name = KitDownloadName(attempt);
    seen.insert(name);
    // A file name on every system this browser runs on: no folder separators or colons, always the .txt the Save panel used to offer.
    clean = clean && name.find('/') == std::string::npos && name.find('\\') == std::string::npos && name.find(':') == std::string::npos &&
            name.size() > 4 && name.compare(name.size() - 4, 4, ".txt") == 0;
  }
  Check(static_cast<int>(seen.size()) == kKitDownloadAttempts, "every attempt has a name of its own, so a name already taken is always passed over");
  Check(clean, "every name is an ordinary .txt file name");
}
// END recovery-kit-name-smoke

int main(int argc, char** argv) {
  base::AtExitManager exit_manager;
  base::CommandLine::Init(argc, argv);
  Requests();
  Statuses();
  DeviceNames();
  OpenResults();
  PairingUrls();
  QaTrace();
  RememberedPorts();
  Words();
  Qr();
  KitDownloadNames();
  printf("%d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
