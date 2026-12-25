// Copyright 2026 Crescent Authors. MIT License.
// What Settings says about the account link of theme sync and of "Sync my customizations", which share it (docs/plans/v0.2/sync-phase-1.md section 5): the note under the switch, the row and button of the question, the
// dialog, and the line shown in a Profile that is signed in to another account. Pure: no UI, no prefs, no account service. One function chooses every text from the link's
// state, whether the first account's email is known, and whether the party now in use has an account; config_link_smoke.cc holds each variant to its exact characters.
// Settings strings use the typographic apostrophe (U+2019), as the rest of Settings does. The emails are named only while a loaded Profile is signed in to the account;
// none is stored. An email is shown on the card and never written anywhere (not Local State, not config-status.json, not a log).
#ifndef CRESCENT_CONFIG_LINK_TEXT_H_
#define CRESCENT_CONFIG_LINK_TEXT_H_

#include <string>

#include <native/core/sync/config_link.h>

namespace crescent {

// The note when the stored link cannot say whose Hub it is (5.1: the first email is not known; 5.3: the link is malformed). Also what config-status.json's
// themeSync.problem holds while paused, with no account named there (5.4).
inline constexpr char16_t kConfigLinkDifferentHubNote[] =
    u"This computer’s themes sync with a different Hub than the one it is on now, so theme sync is paused: nothing is sent and nothing here is changed.";
// 5.3: the stored link was written by a later build.
inline constexpr char16_t kConfigLinkNewerNote[] = u"Theme sync is paused: this computer’s sync link was written by a newer Crescent.";

// 5.1: said in place of the question once `Sync` was pressed and the disk did not confirm the new owner. Theme sync stays paused until Crescent is opened again, whatever the link
// reads in memory then (4.2); no button, because nothing may be tried again in this run. No account is named here, so config-status.json can hold it as it is.
inline constexpr char16_t kConfigLinkMoveUnconfirmedNote[] = u"Couldn’t confirm that the change was saved, so theme sync stays paused until Crescent is opened again.";

// Whether the switch of the theme sync card can be used. `unavailable`: ThemeSyncUnavailableReason() has a reason. A switch that is on can always be turned off. The account link is
// deliberately not an input: a pause (the link's kOther or kUnknown) never disables or hides the switch (5.1). A switch controlled by a settings.toml the browser cannot write is
// disabled by the file-settings rule, not by this, and is turned off in that file.
inline bool ThemeSyncSwitchEnabled(bool unavailable, bool is_on) { return is_on || !unavailable; }

// The two notes above while "Sync my customizations" is on, alone or with the themes: then more than theme sync is paused.
inline constexpr char16_t kConfigLinkNewerNoteAll[] = u"Sync is paused: this computer’s sync link was written by a newer Crescent.";
inline constexpr char16_t kConfigLinkMoveUnconfirmedNoteAll[] = u"Couldn’t confirm that the change was saved, so sync stays paused until Crescent is opened again.";

struct ConfigLinkTextInput {
  // The switches that are on. The texts name what they sync.
  bool themes = true;
  bool customizations = false;
  sync::ConfigLinkState state = sync::ConfigLinkState::kNoParty;
  bool newer = false;              // kUnknown: the stored link was written by a later build (a `v` above 1) rather than malformed
  std::u16string first;            // the email of the account the themes here sync with; empty: not known (no Profile is signed in to it, or the link names no account)
  std::u16string now;              // the email of the account behind the Hub in use now; empty: not known
  bool party_has_account = false;  // the Hub in use now has an account behind it (false: a Hub made on this computer with no account, or the QA enrollment)
  // kSame only (5.2): this window's Profile is signed in to an account that is not the one the themes sync with. Settings works that out from the account ids.
  bool profile_on_another_account = false;
  // A Move was tried and the disk did not confirm it (ThemeSyncHost::View::move_unconfirmed): the one sentence above, and nothing to press, whatever the state is.
  bool move_unconfirmed = false;
};

struct ConfigLinkTexts {
  std::u16string note;  // under the switch; empty: nothing to say
  std::u16string row;   // the line beside the button; empty: no button
  std::u16string button;
  std::u16string dialog_title;
  std::u16string dialog_paragraph;
  std::u16string dialog_ok;
  std::u16string dialog_cancel;
};

inline ConfigLinkTexts ConfigLinkTextsFor(const ConfigLinkTextInput& input) {
  using sync::ConfigLinkState;
  ConfigLinkTexts texts;
  const std::u16string what = !input.customizations ? u"themes" : input.themes ? u"themes and customizations" : u"customizations";
  const std::u16string its_sync = input.customizations ? u"sync" : u"theme sync";
  if (input.move_unconfirmed) {
    texts.note = input.customizations ? kConfigLinkMoveUnconfirmedNoteAll : kConfigLinkMoveUnconfirmedNote;
    return texts;
  }
  switch (input.state) {
    case ConfigLinkState::kSame:
    case ConfigLinkState::kSameNewVault:
      // 5.2: no button. The Profile's own account has no vault in use on this computer.
      if (input.profile_on_another_account) {
        texts.note = u"This computer’s " + what + u" sync with " + (input.first.empty() ? std::u16string(u"another Crescent account") : input.first) + u".";
      }
      return texts;
    case ConfigLinkState::kUnknown:
      if (input.newer) {
        texts.note = input.customizations ? kConfigLinkNewerNoteAll : kConfigLinkNewerNote;  // 5.3: nothing to press; only a newer Crescent can read the link
        return texts;
      }
      break;  // a malformed link: the note of 5.1 for a first email that is not known, with its button
    case ConfigLinkState::kOther:
      break;
    case ConfigLinkState::kNoParty:
    case ConfigLinkState::kUnlinked:
      return texts;
  }
  // 5.1. The first email decides the note; the party decides the row and the dialog. A party whose account is known but whose email is not (no Profile is signed in to it)
  // can only be called "this Hub".
  const bool named = input.state == ConfigLinkState::kOther && !input.first.empty() && !input.now.empty() && input.party_has_account;
  texts.note = u"This computer’s " + what + u" sync with " + (named ? input.first + u". It is now on " + input.now + u"’s Hub, so " : std::u16string(u"a different Hub than the one it is on now, so ")) +
               its_sync + u" is paused: nothing is sent and nothing here is changed.";
  const bool account = input.party_has_account && !input.now.empty();
  texts.row = u"Add this computer’s " + what + u" to " + (account ? input.now + u"’s computers" : std::u16string(u"the computers on this Hub")) + u", and theirs to this one.";
  texts.button = account ? u"Sync with this account…" : u"Sync with this Hub…";
  texts.dialog_title = u"Sync this computer’s " + what + u" with " + (account ? input.now : std::u16string(u"this Hub")) + u"?";
  texts.dialog_paragraph = u"This computer’s " + what + u" are added to " +
                           (account ? input.now + u"’s other computers, and that account’s " : std::u16string(u"the other computers on this Hub, and their ")) + what + u" are added here.";
  if (input.themes || !input.customizations) texts.dialog_paragraph += u" Where both have a theme with the same name, each computer keeps its own.";
  if (input.customizations) texts.dialog_paragraph += u" Where a setting differs, Crescent asks which one to use.";
  texts.dialog_paragraph += u" Nothing is deleted. The computers this one synced with before keep their " + what + u", and this computer stops syncing with them.";
  texts.dialog_ok = u"Sync";
  texts.dialog_cancel = u"Cancel";
  return texts;
}

}  // namespace crescent

#endif  // CRESCENT_CONFIG_LINK_TEXT_H_
