// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/phone_sync_model.h"

#include <algorithm>
#include <limits>
#include <utility>

#include "base/containers/span.h"
#include "base/json/json_reader.h"
#include "base/json/json_writer.h"
#include "base/strings/string_util.h"
#include "base/strings/utf_string_conversions.h"
#include "base/values.h"
#include "components/qr_code_generator/qr_code_generator.h"

namespace crescent::phone_sync {
namespace {

std::optional<base::DictValue> Parse(std::string_view json) {
  return base::JSONReader::ReadDict(json, base::JSON_PARSE_RFC);
}

std::string Str(const base::DictValue& dict, std::string_view key) {
  const std::string* value = dict.FindString(key);
  return value ? *value : std::string();
}

// A phone chooses its own name: what is shown of it is text a person can read, not a way to inject anything into the page (device_names_policy.h: controls, direction marks and invalid UTF-8 dropped,
// spaces tidied, cut to 64 characters).
std::string Plain(std::string text) {
  return SanitizeDeviceName(text);
}

}  // namespace

std::optional<Request> ParseRequest(std::string_view json) {
  std::optional<base::DictValue> dict = Parse(json);
  if (!dict) {
    return std::nullopt;
  }
  Request request;
  request.id = Str(*dict, "pairingId");
  request.name = Plain(Str(*dict, "name"));
  request.platform = Plain(Str(*dict, "platform"));
  request.check_number = Plain(Str(*dict, "checkNumber"));
  request.device = Str(*dict, "device");
  if (request.id.empty() || request.check_number.empty()) {
    return std::nullopt;
  }
  return request;
}

std::optional<Status> ParseStatus(std::string_view json) {
  std::optional<base::DictValue> dict = Parse(json);
  if (!dict || !dict->FindBool("ok").value_or(false)) {
    return std::nullopt;
  }
  Status status;
  status.device = Str(*dict, "device");
  if (const base::ListValue* members = dict->FindList("members")) {
    for (const base::Value& item : *members) {
      const base::DictValue* member = item.GetIfDict();
      if (!member) {
        continue;
      }
      const std::string id = Str(*member, "device"), role = Str(*member, "role");
      // The founder (the device that made the vault) is an ordinary member too ("founder" is only how DesktopHub::Members names it): once the Hub has moved to another
      // computer the old Hub is that device, and it must be listed (with its name, and a Remove) like any other (issue #274; found on two real Macs, 2026-12-08).
      if (id != status.device && (role == "member" || role == "founder")) {
        Device device{id, "member", std::string(), std::string()};
        device.former_hub = role == "founder";
        status.phones.push_back(std::move(device));
      }
    }
  }
  if (const base::DictValue* pending = dict->FindDict("pendingMembership")) {
    status.kit_unconfirmed = pending->FindDict("kit") != nullptr;
  }
  return status;
}

Opened ParseOpened(std::string_view json) {
  Opened opened;
  std::optional<base::DictValue> dict = Parse(json);
  if (!dict) {
    opened.error = "INTERNAL";
    return opened;
  }
  opened.ok = dict->FindBool("ok").value_or(false);
  opened.error = opened.ok ? std::string() : Str(*dict, "error");
  if (!opened.ok && opened.error.empty()) {
    opened.error = "INTERNAL";
  }
  opened.state = Str(*dict, "state");
  opened.kit = Str(*dict, "kit");
  opened.recovery_kit_saved = dict->FindBool("recoveryKitSaved").value_or(false);
  return opened;
}

std::optional<std::string> ParsePairingUrl(std::string_view json) {
  std::optional<base::DictValue> dict = Parse(json);
  if (!dict || !dict->FindBool("ok").value_or(false)) {
    return std::nullopt;
  }
  const std::string url = Str(*dict, "url");
  if (!base::StartsWith(url, "crescent-pair://v2?d=") || url.size() > 2000) {
    return std::nullopt;
  }
  return url;
}

std::optional<int64_t> ParsePairingExpiry(std::string_view json) {
  std::optional<base::DictValue> dict = Parse(json);
  if (!dict || !dict->FindBool("ok").value_or(false)) {
    return std::nullopt;
  }
  if (std::optional<double> number = dict->FindDouble("expires"); number && *number > 0) {
    return static_cast<int64_t>(*number);
  }
  return std::nullopt;
}

std::optional<int> ParseRememberedPort(std::string_view text) {
  const std::string_view digits = base::TrimWhitespaceASCII(text, base::TRIM_ALL);
  if (digits.empty() || digits.size() > 5) {
    return std::nullopt;
  }
  int port = 0;
  for (const char c : digits) {
    if (c < '0' || c > '9') {
      return std::nullopt;
    }
    port = port * 10 + (c - '0');
  }
  if (port < 1024 || port > 65535) {
    return std::nullopt;
  }
  return port;
}

std::string ErrorOf(std::string_view json) {
  std::optional<base::DictValue> dict = Parse(json);
  if (!dict || dict->FindBool("ok").value_or(false)) {
    return std::string();
  }
  const std::string error = Str(*dict, "error");
  return error.empty() ? "INTERNAL" : error;
}

std::u16string ErrorText(std::string_view code) {
  struct Entry {
    const char* code;
    const char16_t* text;
  };
  static const Entry kEntries[] = {
#if defined(_WIN32)
      // Windows protects the keys for the signed-in Windows user (crescent/sync_secrets_win.cc): there is no prompt to answer and no store to unlock.
      {"SECRETS_UNREADABLE", u"The sync keys on this PC can’t be opened: Windows protects them for one Windows user, and that key changed. Nothing was deleted. Sign in to Windows as that user, then try again."},
      {"SECRETS_UNAVAILABLE", u"Windows didn’t let Crescent protect the sync keys just now. Choose Try again. If it keeps happening, restart this PC."},
#else
      {"SECRETS_UNREADABLE", u"This computer’s Keychain key for Crescent changed or is locked, so the sync keys can’t be opened. Nothing was deleted. Unlock the Keychain or restore the key, then try again."},
      {"SECRETS_UNAVAILABLE", u"macOS didn’t let Crescent use the Keychain. Choose Try again, and when macOS asks, enter your Mac login password and choose Always Allow."},
#endif
      {"KEY_LOST", u"This computer’s sync key is missing while its sync data is still here. Crescent won’t make a new one over it. Your phone’s data and your Recovery Kit are the way back."},
      {"STORE_UNAVAILABLE", u"The sync data can’t be opened: another copy of Crescent is using it, or it is damaged or the disk is full."},
      {"HUB_MISMATCH", u"The sync journal on this computer doesn’t match the rest of the sync data (it was deleted, replaced or restored from an older backup). Nothing was changed. Restore it, or ask for help before starting over."},
      {"STORES_INCONSISTENT", u"Part of the sync data is missing. Nothing was changed. Restore it, or ask for help before starting over."},
      {"RESUME_FAILED", u"Crescent couldn’t finish catching up with the sync journal. Nothing was lost; try again."},
      {"KEY_MISMATCH", u"The sync data on this computer was made with a different key. Nothing was changed."},
      {"LISTEN_FAILED", u"Crescent couldn’t start listening for your phone on this network. Check that nothing else is using the connection, then try again."},
      {"NO_ROUTE", u"This computer has no local-network address to put in a pairing code. Connect it to the same Wi-Fi or Ethernet network as your phone."},
      {"NOT_RUNNING", u"Phone sync isn’t running."},
      {"NOT_READY", u"Phone sync isn’t ready yet."},
      {"RECOVERY_REQUIRED", u"Crescent needs your Recovery Kit saved before a phone can join. Save it first."},
      {"CODE_EXPIRED", u"That pairing code ran out. Make a new one."},
      {"NO_SUCH_DEVICE", u"That device isn’t paired any more."},
      {"BAD_CONFIG", u"Phone sync couldn’t be set up."},
      {"SETTINGS_NOT_SAVED", u"Crescent couldn’t save the setting (is the disk full or locked?), so phone sync was not turned on."},
      {"SETTINGS_NOT_CLEARED", u"Crescent couldn’t save the setting (is the disk full or locked?), so phone sync is still on. It would start again the next time Crescent opens."},
      {"UNAUTHORIZED", u"That pairing code ran out or was cancelled. Make a new one."},
      {"NOT_FOUND", u"That pairing request is gone. Make a new code."},
      {"BAD_REQUEST", u"That pairing request was already dealt with."},
      {"STORAGE", u"Crescent couldn’t save that just now. Nothing was lost; try again."},
      {"BUSY", u"Another change to your devices is still being saved. Try again in a moment."},
      {"UNAVAILABLE", u"The sync journal didn’t answer just now. Try again in a moment."},
      {"RATE_LIMITED", u"Too many requests at once. Try again in a moment."},
      {"RECORD_UNREADABLE", u"Phone sync is paused: Crescent can’t read its record of what it last sent, and sending without it could undo changes made on your phones. Nothing was changed. Crescent keeps trying."},
  };
  for (const Entry& entry : kEntries) {
    if (code == entry.code) {
      return entry.text;
    }
  }
  return u"Phone sync stopped with an unexpected problem (" + base::UTF8ToUTF16(std::string(code.substr(0, 40))) + u").";
}

std::u16string TurnedOffNote(bool had_hub) {
  return had_hub ? u"Phone sync is off. Your paired phones and Recovery Kit are kept." : u"";
}

std::u16string BonjourNote(int error) {
  if (error == 0) {
    return std::u16string();
  }
  if (error == -65555) {  // kDNSServiceErr_NoAuth: the local network is not allowed for this app
    return u"macOS hasn’t allowed Crescent to use the local network, so your phone can’t find this computer by itself. Allow it in System Settings › Privacy & Security › Local Network. Pairing with the code works either way.";
  }
  return u"Your phone can’t find this computer automatically right now (code " + base::UTF8ToUTF16(std::to_string(error)) + u"). Pairing with the code works either way.";
}

bool IsRetryable(std::string_view code) {
  return code == "BUSY" || code == "UNAVAILABLE" || code == "RATE_LIMITED" || code == "NOT_READY";
}

AskToJoin AskToJoinText(const Request& request) {
  const std::u16string name = request.name.empty() ? u"A device" : u"“" + base::UTF8ToUTF16(request.name) + u"”";
  const std::u16string kind = request.platform == "macos" ? u"This Mac" : request.platform == "windows" ? u"This Windows computer" : request.platform == "ios" ? u"This iPhone or iPad" : request.platform == "android" ? u"This Android phone" : u"This device";
  return {name + u" wants to sync with this computer",
          kind + u" is signed in to your Crescent account. If you allow it, it gets your Spaces, folders, pins and open tabs.",
          u"Its screen shows", base::UTF8ToUTF16(request.check_number)};
}

base::TimeDelta TurnedAwayFor(int times) { return times <= 1 ? base::TimeDelta() : times == 2 ? base::Minutes(10) : base::TimeDelta::Max(); }

std::u16string PlatformName(std::string_view platform) {
  if (platform == "ios") {
    return u"iPhone or iPad";
  }
  if (platform == "android") {
    return u"Android phone";
  }
  if (platform == "macos") {
    return u"Mac";
  }
  if (platform == "windows") {
    return u"Windows computer";
  }
  return u"Phone";
}

std::string SerializeDeviceLabels(const DeviceLabels& labels) {
  base::DictValue root;
  for (const auto& [id, label] : labels) {
    root.Set(id, base::DictValue().Set("name", label.name).Set("platform", label.platform).Set("joined", label.joined));
  }
  std::string out;
  base::JSONWriter::Write(root, &out);
  return out;
}

DeviceLabels ParseDeviceLabels(std::string_view text) {
  DeviceLabels labels;
  const std::optional<base::DictValue> dict = Parse(text);
  if (!dict) {
    return labels;
  }
  for (const auto [id, value] : *dict) {
    const base::DictValue* one = value.GetIfDict();
    if (!one || id.empty() || id.size() > 128) {
      continue;
    }
    DeviceLabel label;
    label.name = Plain(Str(*one, "name"));
    for (char c : Str(*one, "platform")) {
      if (((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')) && label.platform.size() < 16) {
        label.platform.push_back(c);
      }
    }
    // The order of joining: a whole number from 0 up (a file written before it was kept, or a number that is not one, is 0).
    label.joined = std::max(0, one->FindInt("joined").value_or(0));
    labels[id] = std::move(label);
  }
  return labels;
}

DeviceLabels WithTreeLabels(DeviceLabels kept, std::string_view tree) {
  const std::optional<base::DictValue> answer = Parse(tree);
  const base::DictValue* rows = answer ? answer->FindDictByDottedPath("state.collections.devices") : nullptr;
  if (!rows) return kept;
  base::DictValue held;
  for (const auto [id, row] : *rows) {
    const base::DictValue* value = row.is_dict() ? row.GetDict().FindDict("value") : nullptr;
    if (value) held.Set(id, value->Clone());
  }
  // Read as a list of this Hub is, so that a name from the vault is cleaned the same way.
  for (auto& [id, said] : ParseDeviceLabels(base::WriteJson(held).value_or("{}"))) {
    if (said.name.empty()) continue;
    const auto had = kept.find(id);
    said.joined = had == kept.end() ? NextJoinedNumber(kept) : had->second.joined;
    kept[id] = std::move(said);
  }
  return kept;
}

bool TakeNewNames(DeviceLabels* kept, const std::map<std::string, std::string>& said) {
  bool changed = false;
  for (const auto& [id, reported] : said) {
    const auto had = kept->find(id);
    const std::string name = Plain(reported);
    if (had == kept->end() || name.empty() || name == "Computer" || name == had->second.name) continue;
    had->second.name = name;
    changed = true;
  }
  return changed;
}

int NextJoinedNumber(const DeviceLabels& labels) {
  int highest = 0;
  for (const auto& entry : labels) highest = std::max(highest, entry.second.joined);
  return highest < std::numeric_limits<int>::max() ? highest + 1 : highest;
}

std::string NewDeviceAfterApproval(const std::set<std::string>& before, const std::vector<Device>& now, const DeviceLabels& labels) {
  std::string found;
  for (const Device& device : now) {
    if (before.contains(device.id) || labels.contains(device.id)) {
      continue;
    }
    if (!found.empty()) {
      return std::string();
    }
    found = device.id;
  }
  return found;
}

void LabelDevices(std::vector<Device>* devices, const DeviceLabels& labels) {
  for (Device& device : *devices) {
    const auto label = labels.find(device.id);
    if (label != labels.end()) {
      device.name = label->second.name;
      device.platform = label->second.platform;
      device.joined = label->second.joined;
    }
  }
}

std::string WhoRemoved(const std::vector<std::string>& device_ids, const DeviceLabels& labels) {
  std::string name;
  for (const std::string& id : device_ids) {
    const auto label = labels.find(id);
    if (label == labels.end() || label->second.name.empty() || (!name.empty() && name != label->second.name)) return "another device";
    name = label->second.name;
  }
  return name.empty() ? std::string("another device") : name;
}

namespace {

std::u16string TitleOf(const Device& device, int number) {
  const std::string name = SanitizeDeviceName(device.name);
  if (name.empty()) {
    // The previous Hub is a computer: with no name kept it is still not "Phone" and a piece of an id.
    if (device.former_hub) return u"Former Hub computer";
    return u"Phone " + ShortDeviceId(device.id);
  }
  const std::u16string shown = base::UTF8ToUTF16(NumberedName(name, number));
  if (NameSaysPlatform(device.platform, name)) return shown;
  return shown + u" · " + PlatformName(device.platform);
}

}  // namespace

std::u16string DeviceTitle(const Device& device) {
  return TitleOf(device, 1);
}

namespace {

std::vector<int> NumbersOf(const std::vector<Device>& devices) {
  std::vector<NamedDevice> named;
  for (const Device& device : devices) named.push_back({device.id, SanitizeDeviceName(device.name), device.joined});
  return DeviceNumbers(named);
}

}  // namespace

std::vector<std::u16string> DeviceTitles(const std::vector<Device>& devices) {
  const std::vector<int> numbers = NumbersOf(devices);
  std::vector<std::u16string> titles;
  for (size_t i = 0; i < devices.size(); ++i) titles.push_back(TitleOf(devices[i], numbers[i]));
  return titles;
}

std::u16string RemovedDeviceText(const Device& device, const std::vector<Device>& listed) {
  // The device is called as the list called it: "iPhone (2)" when another iPhone joined before it (the list it was on gives the number).
  std::vector<Device> all = listed;
  size_t index = all.size();
  for (size_t i = 0; i < all.size(); ++i) {
    if (all[i].id == device.id) index = i;
  }
  if (index == all.size()) all.push_back(device);
  const int number = NumbersOf(all)[index];
  const std::string name = SanitizeDeviceName(device.name);
  const std::u16string who = name.empty() ? TitleOf(device, 1) : u"“" + base::UTF8ToUTF16(NumberedName(name, number)) + u"”";
  // A Mac is signed out of the account when it learns it was removed (owner decision 2026-12-06: a Mac signed in to the account is always on its Hub).
  if (device.platform == "macos" || device.former_hub) return who + u" was removed and is signed out of your account. Nothing on it was deleted.";
  return who + u" was removed. It no longer syncs; nothing on it was deleted.";
}

std::u16string SyncCardTitle(const std::vector<Device>& devices) {
  for (const Device& device : devices) {
    if (device.platform == "macos" || device.former_hub) return u"Phones and Macs";
  }
  return u"Phone sync";
}

std::u16string ShortDeviceId(std::string_view id) {
  return base::UTF8ToUTF16(std::string(id.substr(0, 6))) + (id.size() > 6 ? u"…" : u"");
}

QrMatrix MakeQr(std::string_view text) {
  QrMatrix matrix;
  base::expected<qr_code_generator::GeneratedCode, qr_code_generator::Error> code = qr_code_generator::GenerateCode(base::as_byte_span(text));
  if (!code.has_value() || code->qr_size <= 0) {
    return matrix;
  }
  constexpr int kQuiet = 4;
  const int inner = code->qr_size;
  matrix.size = inner + 2 * kQuiet;
  matrix.dark.assign(static_cast<size_t>(matrix.size) * static_cast<size_t>(matrix.size), false);
  for (int y = 0; y < inner; ++y) {
    for (int x = 0; x < inner; ++x) {
      matrix.dark[static_cast<size_t>(y + kQuiet) * static_cast<size_t>(matrix.size) + static_cast<size_t>(x + kQuiet)] = (code->data[static_cast<size_t>(y) * static_cast<size_t>(inner) + static_cast<size_t>(x)] & 1) != 0;
    }
  }
  return matrix;
}

}  // namespace crescent::phone_sync
