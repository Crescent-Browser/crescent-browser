// Copyright 2026 Crescent Authors. MIT License.
// The pure parts of phone sync in Settings (issues #66-#68): reading what the Hub service answers (a phone's request, the status, the result of opening the vault), the words the
// person is shown for each way the service can refuse, and the pairing code as a QR matrix. No browser, no threads: phone_sync_smoke checks them, phone_sync.cc uses them.
#ifndef CRESCENT_PHONE_SYNC_MODEL_H_
#define CRESCENT_PHONE_SYNC_MODEL_H_

#include <stdint.h>

#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "base/time/time.h"
#include "crescent/device_names_policy.h"

namespace crescent::phone_sync {

// A phone that asked to join: the person approves it only if the check number on the phone's screen is the same.
struct Request {
  std::string id;            // the pairing id to approve or deny
  std::string name;          // what the phone calls itself (it is the phone's word, shown as text)
  std::string platform;      // "ios", "android"
  std::string check_number;  // "482 913"
  std::string device;        // its id, from the key its request proved to hold
};

// A device that can sync with this desktop.
struct Device {
  std::string id;
  std::string role;  // "member" for a phone
  // What the device called itself when it was approved, and its platform ("ios", "android", "macos"): kept by this desktop in devices.json (the Hub's own member list holds neither), so the
  // list can say "MacBook Pro · Mac" and not "Phone 3fa9c1…". Empty for a device approved before this was kept.
  std::string name, platform;
  // The vault was made by this device: after a move of the Hub it is the previous Hub computer (a computer, never a phone), so the list names it as one even when no name was kept for it.
  bool former_hub = false;
  // The place of this device in the order the devices joined this Hub (1 for the first; devices.json keeps it), 0 for a device kept before it was recorded. Two devices that call themselves
  // the same are numbered in this order (device_names_policy.h: DeviceNumbers).
  int joined = 0;
};

struct Status {
  std::string device;             // this desktop's id
  std::vector<Device> phones;     // active members other than this desktop and the Recovery Kit's key
  bool kit_unconfirmed = false;   // the Kit has been made and the person has not said they saved it
};

struct Opened {
  bool recovery_kit_saved = false;
  bool ok = false;
  std::string error;  // the service's code when !ok
  std::string state;  // "founded" (a new vault) or "opened"
  std::string kit;    // the Recovery Kit to show, when there is one the person has not confirmed
};

std::optional<Request> ParseRequest(std::string_view json);
std::optional<Status> ParseStatus(std::string_view json);
Opened ParseOpened(std::string_view json);
// `url` from a pairingCode answer; nullopt when it is not one or the code is not a pairing URL.
std::optional<std::string> ParsePairingUrl(std::string_view json);
// When a pairing code ends, in milliseconds since the epoch, from a pairingCode answer ("expires"); nullopt when there is none.
std::optional<int64_t> ParsePairingExpiry(std::string_view json);
// The port kept from the last run, read from the text of its file (surrounding white space allowed); nullopt when it is not a plain number in 1024..65535.
std::optional<int> ParseRememberedPort(std::string_view text);
// The error code of any answer that is not ok ("" when it is ok or not JSON).
std::string ErrorOf(std::string_view json);

// What a person is told for a service code or an action's error: what happened and what to do, in plain words.
std::u16string ErrorText(std::string_view code);
// What Settings says after phone sync was turned off (or a Hub that was not finished was given back): that the paired phones and the Recovery Kit are kept, but only when this
// computer hosted a Hub, so it has them to keep. A computer that never hosted one (it joined a Hub on another Mac, or never set up sync) is told nothing.
std::u16string TurnedOffNote(bool had_hub);
// A line for the person when the Bonjour advertisement could not start (the responder's code), "" for 0. The usual one is that macOS has not allowed Crescent to use the local
// network; pairing with the code works either way, so the note says that.
std::u16string BonjourNote(int error);
// Whether an approval that failed with this code left the pairing as it was, so it can be tried again as it is (the journal was busy, the Hub could not be reached for a moment)
// rather than being over (the code ran out or was cancelled, the request is gone, it was already decided, or a failure to save reset the pairing: STORAGE and INTERNAL do not say).
bool IsRetryable(std::string_view code);
// What a Hub computer asks when a device signed in to the person's account wants to sync with it.
struct AskToJoin {
  std::u16string title, text, caption, number;  // (join_prompt.h: JoinPromptText)
};
AskToJoin AskToJoinText(const Request& request);
// How long a device the person turned away is refused without the question. After the first time not at all: a device asks again only when its person says so ("Ask again"), and the window
// they were told to look for must open. Turned away again, ten minutes; after that until Crescent starts again. Settings lets it ask again at any time.
base::TimeDelta TurnedAwayFor(int times);
// "iPhone or iPad", "Android phone", "Mac", "Windows computer"; the platform string is the device's own and unknown ones are shown as "Phone".
std::u16string PlatformName(std::string_view platform);
// A device id shortened for a list: "5tBPeS…".
std::u16string ShortDeviceId(std::string_view id);

// The Hub's own member list holds no names (and the platform the pairing request carried is gone a day after pairing), so this desktop keeps what each approved device said about itself in
// devices.json: {"<device id>": {"name": "...", "platform": "macos"}}. Names are cut to 64 characters of printable text, platforms to 16 of a-z0-9.
struct DeviceLabel {
  std::string name, platform;
  // The order the device joined this Hub in, a sequence number given when the device is added to this list (NextJoinedNumber); 0 for a label kept before it was recorded.
  int joined = 0;
  bool operator==(const DeviceLabel&) const = default;
};
using DeviceLabels = std::map<std::string, DeviceLabel>;
// The number the next device to join gets: one more than any kept (numbers never repeat while a device with one is on the list).
int NextJoinedNumber(const DeviceLabels& labels);
// `kept` (a Hub's devices.json) with the labels the vault holds under `devices` over it (`tree`: the answer of the "tree" action): what a device that shares its open tabs last called itself,
// which is newer than a list kept while the vault was somewhere else. A device the list had keeps its number; one it had not is numbered after them. Text that is no tree changes nothing.
DeviceLabels WithTreeLabels(DeviceLabels kept, std::string_view tree);
// Devices on the list that call themselves something else now (`said`: device id -> its label in the vault): a computer renamed since it joined. Only the name changes, only of a device that is
// listed; no name, and the "Computer" of a version that did not know the computer's name, change nothing. True when a name did.
bool TakeNewNames(DeviceLabels* kept, const std::map<std::string, std::string>& said);
std::string SerializeDeviceLabels(const DeviceLabels& labels);
DeviceLabels ParseDeviceLabels(std::string_view text);  // text that is not a record gives none
// Which device an approval made: the one id of `now` that is not in `before` and not labelled yet. "" when there is none yet, or more than one (nothing is labelled by guessing).
std::string NewDeviceAfterApproval(const std::set<std::string>& before, const std::vector<Device>& now, const DeviceLabels& labels);
// `labels` put on `devices` (an id with no label keeps none).
void LabelDevices(std::vector<Device>* devices, const DeviceLabels& labels);
// Who a notice says removed something: the one device the Hub names for all of `device_ids` when this Hub Mac has its name ("MacBook Pro"), else "another device" (several devices, one with no
// name, none known).
std::string WhoRemoved(const std::vector<std::string>& device_ids, const DeviceLabels& labels);
// What the list says of a device: "MacBook Pro · Mac", "Pixel · Android phone", "iPhone 12 Pro Max" (a phone that names itself after itself needs no platform), "Former Hub computer" for the
// previous Hub with no name kept, or "Phone 3fa9c1…" for a phone with no name. A device with the same name as another gets a number: DeviceTitles.
std::u16string DeviceTitle(const Device& device);
// The titles of a whole list, in its order: two devices that call themselves the same are "iPhone" and "iPhone (2)", the first to join first (Device::joined; device_names_policy.h: DeviceNumbers),
// never told apart by id pieces.
std::vector<std::u16string> DeviceTitles(const std::vector<Device>& devices);
// What the Hub Mac says after Remove: which device, and that nothing on it was deleted ("“Sam’s Mac Mini” was removed and is signed out of your account. Nothing on it was deleted."; a phone: "… was removed. It no longer syncs; nothing on it was deleted."). A device with no name
// is called as the list calls it.
// `listed` is the list the device was on (its numbering decides "iPhone (2)"); with none, the device is alone on it.
std::u16string RemovedDeviceText(const Device& device, const std::vector<Device>& listed = {});
// The title of the Hub Mac's sync card: "Phone sync" while only phones are listed, "Phones and Macs" once a Mac (a Mac that joined this Hub, or the previous Hub) is among the devices.
std::u16string SyncCardTitle(const std::vector<Device>& devices);

// The QR matrix of a string: `size` modules a side with the quiet zone of four modules included (so it can be drawn as it is), `dark[y * size + x]` set for a black module. Empty
// when the text does not fit in a QR code.
struct QrMatrix {
  int size = 0;
  std::vector<bool> dark;
};
QrMatrix MakeQr(std::string_view text);

}  // namespace crescent::phone_sync

#endif  // CRESCENT_PHONE_SYNC_MODEL_H_
