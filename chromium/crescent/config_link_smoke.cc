// Copyright 2026 Crescent Authors. MIT License.
// The account link's words in Settings (config_link_text.h; docs/plans/v0.2/sync-phase-1.md section 5) and the Move's check (config_link.h): every text variant held to its exact
// characters, written out here from the design and not derived from the header, and a Move for a party that changed under the dialog writes nothing. Pure: no files, no UI, no
// account service. (The Move with real hosts, and what it leaves in two vaults, is theme_sync_smoke.cc.)
#include <cstdio>
#include <string>

#include "crescent/config_link_text.h"
#include <native/core/sync/config_link.h>

namespace {

namespace sync = crescent::sync;
using crescent::ConfigLinkTexts;
using crescent::ConfigLinkTextInput;
using S = crescent::sync::ConfigLinkState;

int g_checks = 0;
int g_failures = 0;

// UTF-8 for a message (the texts hold nothing above the basic plane).
std::string Utf8(const std::u16string& text) {
  std::string out;
  for (const char16_t c : text) {
    if (c < 0x80) {
      out.push_back(static_cast<char>(c));
    } else if (c < 0x800) {
      out.push_back(static_cast<char>(0xC0 | (c >> 6)));
      out.push_back(static_cast<char>(0x80 | (c & 0x3F)));
    } else {
      out.push_back(static_cast<char>(0xE0 | (c >> 12)));
      out.push_back(static_cast<char>(0x80 | ((c >> 6) & 0x3F)));
      out.push_back(static_cast<char>(0x80 | (c & 0x3F)));
    }
  }
  return out;
}

void Check(bool ok, const std::string& what) {
  ++g_checks;
  if (!ok) {
    ++g_failures;
    std::fprintf(stderr, "FAIL %s\n", what.c_str());
  }
}
void Same(const std::u16string& got, const std::u16string& want, const std::string& what) {
  ++g_checks;
  if (got != want) {
    ++g_failures;
    std::fprintf(stderr, "FAIL %s\n  got:  %s\n  want: %s\n", what.c_str(), Utf8(got).c_str(), Utf8(want).c_str());
  }
}

ConfigLinkTextInput Input(S state, const std::u16string& first, const std::u16string& now, bool party_has_account) {
  ConfigLinkTextInput input;
  input.state = state;
  input.first = first;
  input.now = now;
  input.party_has_account = party_has_account;
  return input;
}

// The strings of section 5, as written there (U+2019 in every apostrophe).
const char16_t kNoteBoth[] = u"This computer’s themes sync with first@example.test. It is now on now@example.test’s Hub, so theme sync is paused: nothing is sent and nothing here is changed.";
const char16_t kNoteDifferent[] = u"This computer’s themes sync with a different Hub than the one it is on now, so theme sync is paused: nothing is sent and nothing here is changed.";
const char16_t kRowAccount[] = u"Add this computer’s themes to now@example.test’s computers, and theirs to this one.";
const char16_t kRowHub[] = u"Add this computer’s themes to the computers on this Hub, and theirs to this one.";
const char16_t kButtonAccount[] = u"Sync with this account…";
const char16_t kButtonHub[] = u"Sync with this Hub…";
const char16_t kTitleAccount[] = u"Sync this computer’s themes with now@example.test?";
const char16_t kTitleHub[] = u"Sync this computer’s themes with this Hub?";
const char16_t kParagraphAccount[] =
    u"This computer’s themes are added to now@example.test’s other computers, and that account’s themes are added here. Where both have a theme with the same name, each "
    u"computer keeps its own. Nothing is deleted. The computers this one synced with before keep their themes, and this computer stops syncing with them.";
const char16_t kParagraphHub[] =
    u"This computer’s themes are added to the other computers on this Hub, and their themes are added here. Where both have a theme with the same name, each computer keeps "
    u"its own. Nothing is deleted. The computers this one synced with before keep their themes, and this computer stops syncing with them.";

const std::u16string kFirst = u"first@example.test";
const std::u16string kNow = u"now@example.test";

// A whole question: the note, the row and button, the dialog.
void Question(const ConfigLinkTexts& got, const std::u16string& note, bool account, const std::string& what) {
  Same(got.note, note, what + ": note");
  Same(got.row, account ? kRowAccount : kRowHub, what + ": row");
  Same(got.button, account ? kButtonAccount : kButtonHub, what + ": button");
  Same(got.dialog_title, account ? kTitleAccount : kTitleHub, what + ": dialog title");
  Same(got.dialog_paragraph, account ? kParagraphAccount : kParagraphHub, what + ": dialog paragraph");
  Same(got.dialog_ok, u"Sync", what + ": the button that moves");
  Same(got.dialog_cancel, u"Cancel", what + ": the button that does not");
}

void Nothing(const ConfigLinkTexts& got, const std::string& what) {
  Check(got.note.empty() && got.row.empty() && got.button.empty() && got.dialog_title.empty() && got.dialog_paragraph.empty() && got.dialog_ok.empty() &&
            got.dialog_cancel.empty(),
        what + ": says nothing");
}

void PausedOtherAccount() {
  // 5.1: both emails known, the party has an account.
  Question(crescent::ConfigLinkTextsFor(Input(S::kOther, kFirst, kNow, true)), kNoteBoth, true, "both emails, an account");
  // The first account's email is not known: the note says "a different Hub"; the row and dialog still name the party.
  Question(crescent::ConfigLinkTextsFor(Input(S::kOther, u"", kNow, true)), kNoteDifferent, true, "first not known, an account");
  // The party's email is not known either way: it can only be called "this Hub".
  Question(crescent::ConfigLinkTextsFor(Input(S::kOther, kFirst, u"", true)), kNoteDifferent, false, "first known, party's email not known");
  Question(crescent::ConfigLinkTextsFor(Input(S::kOther, u"", u"", true)), kNoteDifferent, false, "neither email known, an account behind the Hub");
  // The party has no account (a Hub made on this computer with none behind it, or the QA enrollment).
  Question(crescent::ConfigLinkTextsFor(Input(S::kOther, kFirst, u"", false)), kNoteDifferent, false, "first known, no account");
  Question(crescent::ConfigLinkTextsFor(Input(S::kOther, u"", u"", false)), kNoteDifferent, false, "nothing known, no account");
  // An email the party has no account for is not used (the input is inconsistent; the text must not name it).
  Question(crescent::ConfigLinkTextsFor(Input(S::kOther, kFirst, kNow, false)), kNoteDifferent, false, "an email with no account behind it is not named");
}

void PausedUnknown() {
  // 5.3, a link written by a newer build: a note and nothing to press.
  ConfigLinkTextInput newer = Input(S::kUnknown, u"", kNow, true);
  newer.newer = true;
  const ConfigLinkTexts got = crescent::ConfigLinkTextsFor(newer);
  Same(got.note, u"Theme sync is paused: this computer’s sync link was written by a newer Crescent.", "a newer link: the note");
  Check(got.row.empty() && got.button.empty() && got.dialog_title.empty() && got.dialog_paragraph.empty() && got.dialog_ok.empty() && got.dialog_cancel.empty(),
        "a newer link: no button and no dialog");
  // The same, whatever else is known.
  newer.first = kFirst;
  newer.party_has_account = false;
  Same(crescent::ConfigLinkTextsFor(newer).note, u"Theme sync is paused: this computer’s sync link was written by a newer Crescent.", "a newer link: the note, whatever else is known");
  Check(crescent::ConfigLinkTextsFor(newer).button.empty(), "a newer link: still no button");

  // 5.3, a malformed link: the "different Hub" note, with the button of 5.1.
  Question(crescent::ConfigLinkTextsFor(Input(S::kUnknown, u"", kNow, true)), kNoteDifferent, true, "a malformed link, an account");
  Question(crescent::ConfigLinkTextsFor(Input(S::kUnknown, u"", u"", false)), kNoteDifferent, false, "a malformed link, no account");
  // Even with a first email (which a malformed link cannot supply) the note never names a pair for kUnknown.
  Same(crescent::ConfigLinkTextsFor(Input(S::kUnknown, kFirst, kNow, true)).note, kNoteDifferent, "a malformed link never names an account");
}

void RunningInAnotherProfile() {
  // 5.2: shown only in a Profile signed in to another account, and without a button.
  for (const S state : {S::kSame, S::kSameNewVault}) {
    ConfigLinkTextInput input = Input(state, kFirst, kNow, true);
    input.profile_on_another_account = true;
    ConfigLinkTexts got = crescent::ConfigLinkTextsFor(input);
    Same(got.note, u"This computer’s themes sync with first@example.test.", "5.2 with the first email");
    Check(got.row.empty() && got.button.empty() && got.dialog_title.empty() && got.dialog_paragraph.empty() && got.dialog_ok.empty() && got.dialog_cancel.empty(),
          "5.2 has no button and no dialog");
    input.first.clear();
    got = crescent::ConfigLinkTextsFor(input);
    Same(got.note, u"This computer’s themes sync with another Crescent account.", "5.2 without the first email");
    Check(got.button.empty(), "5.2 without the email: still no button");
    // A Profile that is on the owner's account, or that is not signed in, hears nothing.
    input.profile_on_another_account = false;
    Nothing(crescent::ConfigLinkTextsFor(input), "running, in the owner's own Profile");
    input.first = kFirst;
    Nothing(crescent::ConfigLinkTextsFor(input), "running, in the owner's own Profile, first known");
  }
}

void NothingToSay() {
  for (const S state : {S::kNoParty, S::kUnlinked}) {
    Nothing(crescent::ConfigLinkTextsFor(Input(state, kFirst, kNow, true)), "no judgement or no link yet");
    ConfigLinkTextInput another = Input(state, kFirst, kNow, true);
    another.profile_on_another_account = true;
    Nothing(crescent::ConfigLinkTextsFor(another), "no judgement or no link yet, in another account's Profile");
  }
}

void OneSource() {
  Same(std::u16string(crescent::kConfigLinkDifferentHubNote), kNoteDifferent, "the note config-status.json holds is the note Settings shows");
  Same(std::u16string(crescent::kConfigLinkNewerNote), u"Theme sync is paused: this computer’s sync link was written by a newer Crescent.", "and the newer one");
  // No text of any variant has a plain apostrophe or a straight ellipsis.
  std::u16string all;
  for (const S state : {S::kSame, S::kSameNewVault, S::kUnknown, S::kOther, S::kNoParty, S::kUnlinked}) {
    for (const bool newer : {false, true}) {
      for (const bool known : {false, true}) {
        for (const bool account : {false, true}) {
          for (const bool profile : {false, true}) {
            ConfigLinkTextInput input = Input(state, known ? kFirst : u"", known ? kNow : u"", account);
            input.newer = newer;
            input.profile_on_another_account = profile;
            const ConfigLinkTexts got = crescent::ConfigLinkTextsFor(input);
            for (const std::u16string* text : {&got.note, &got.row, &got.button, &got.dialog_title, &got.dialog_paragraph, &got.dialog_ok, &got.dialog_cancel}) all += *text + u"\n";
          }
        }
      }
    }
  }
  Check(!all.empty() && all.find(u'\'') == std::u16string::npos, "no straight apostrophe anywhere");
  Check(all.find(u"...") == std::u16string::npos, "no three dots where the ellipsis belongs");
  Check(all.find(u"  ") == std::u16string::npos, "no double space");
  // The words the owner's review of section 5 named: "themes", "this computer", never "this Mac".
  Check(all.find(u"this Mac") == std::u16string::npos && all.find(u"This Mac") == std::u16string::npos, "this computer, not this Mac");
}

// "Sync my customizations" has the same link: the texts name what the switches that are on sync, and nothing else.
void WithCustomizations() {
  ConfigLinkTextInput input = Input(S::kOther, kFirst, kNow, true);
  input.customizations = true;
  ConfigLinkTexts got = crescent::ConfigLinkTextsFor(input);
  Same(got.note, u"This computer’s themes and customizations sync with first@example.test. It is now on now@example.test’s Hub, so sync is paused: nothing is sent and nothing here is changed.", "both switches: note");
  Same(got.row, u"Add this computer’s themes and customizations to now@example.test’s computers, and theirs to this one.", "both switches: row");
  Same(got.dialog_title, u"Sync this computer’s themes and customizations with now@example.test?", "both switches: dialog title");
  Same(got.dialog_paragraph,
       u"This computer’s themes and customizations are added to now@example.test’s other computers, and that account’s themes and customizations are added here. Where both have a theme "
       u"with the same name, each computer keeps its own. Where a setting differs, Crescent asks which one to use. Nothing is deleted. The computers this one synced with before keep "
       u"their themes and customizations, and this computer stops syncing with them.",
       "both switches: dialog paragraph");
  input = Input(S::kOther, u"", u"", false);
  input.themes = false;
  input.customizations = true;
  got = crescent::ConfigLinkTextsFor(input);
  Same(got.note, u"This computer’s customizations sync with a different Hub than the one it is on now, so sync is paused: nothing is sent and nothing here is changed.", "customizations alone: note");
  Same(got.row, u"Add this computer’s customizations to the computers on this Hub, and theirs to this one.", "customizations alone: row");
  Same(got.button, kButtonHub, "customizations alone: button");
  Same(got.dialog_title, u"Sync this computer’s customizations with this Hub?", "customizations alone: dialog title");
  Same(got.dialog_paragraph,
       u"This computer’s customizations are added to the other computers on this Hub, and their customizations are added here. Where a setting differs, Crescent asks which one to use. "
       u"Nothing is deleted. The computers this one synced with before keep their customizations, and this computer stops syncing with them.",
       "customizations alone: dialog paragraph");
  for (const bool themes : {false, true}) {
    input = Input(S::kUnknown, u"", u"", false);
    input.themes = themes;
    input.customizations = true;
    input.newer = true;
    got = crescent::ConfigLinkTextsFor(input);
    Same(got.note, u"Sync is paused: this computer’s sync link was written by a newer Crescent.", "a newer link");
    Check(got.button.empty(), "a newer link: no button");
    input.move_unconfirmed = true;
    got = crescent::ConfigLinkTextsFor(input);
    Same(got.note, u"Couldn’t confirm that the change was saved, so sync stays paused until Crescent is opened again.", "a Move that was not confirmed");
    Check(got.button.empty(), "a Move that was not confirmed: no button");
  }
  input = Input(S::kSame, kFirst, kNow, true);
  input.themes = false;
  input.customizations = true;
  input.profile_on_another_account = true;
  Same(crescent::ConfigLinkTextsFor(input).note, u"This computer’s customizations sync with first@example.test.", "5.2 for customizations");
}

// The Move of 5.1: `Sync` writes the owner only for the party the dialog named.
struct Settings {
  // As SettingsView::MoveThemes does: the check, then the write.
  bool Move(const sync::ConfigParty& named, const sync::ConfigOwnerRead& stored, const sync::ConfigParty& bound, const sync::ConfigParty& now) {
    const sync::MoveCheck check = sync::CheckMove(named, stored, bound, now);
    if (check.kind != sync::MoveCheck::Kind::kWrite) return false;
    ++writes;
    written = check.owner;
    return true;
  }
  int writes = 0;
  sync::ConfigOwner written;
};

// What the stored link reads as, for a card in `state` as drawn for `named`.
sync::ConfigOwnerRead Stored(S state, const sync::ConfigParty& named, bool newer = false) {
  sync::ConfigOwnerRead read;
  switch (state) {
    case S::kOther:
      read.kind = sync::ConfigOwnerRead::Kind::kPresent;
      read.owner = {"acct-a", "vault-a"};
      break;
    case S::kUnknown:
      read.kind = sync::ConfigOwnerRead::Kind::kUnreadable;
      read.newer = newer;
      break;
    case S::kSame:
      read.kind = sync::ConfigOwnerRead::Kind::kPresent;
      read.owner = {named.account, named.vault};
      break;
    case S::kSameNewVault:
      read.kind = sync::ConfigOwnerRead::Kind::kPresent;
      read.owner = {named.account, "vault-old"};
      break;
    case S::kUnlinked:
    case S::kNoParty:
      break;  // nothing stored
  }
  return read;
}

void TheMove() {
  const sync::ConfigParty named{"acct-b", "vault-b"};
  {
    Settings settings;
    Check(settings.Move(named, Stored(S::kOther, named), named, named) && settings.writes == 1, "still the party named: the owner is written, once");
    Check(settings.written.account == "acct-b" && settings.written.vault == "vault-b", "and it is the party named, by ids (an account id and a vault id, never an email)");
  }
  // The party changed under the dialog: another account's pairing opened, the Hub's owner changed, the Hub was made anew.
  const struct {
    const char* what;
    sync::ConfigParty bound, now;
  } changed[] = {
      {"another account's pairing opened", named, {"acct-c", "vault-c"}},
      {"the same account's Hub was made anew", named, {"acct-b", "vault-b2"}},
      {"the account signed out", named, {"", "vault-b"}},
      {"the owner's own Hub is back", named, {"acct-a", "vault-a"}},
      {"the host judged another party since", {"acct-c", "vault-c"}, named},
      {"the host has not judged anything", {"", ""}, named},
  };
  for (const auto& test : changed) {
    Settings settings;
    Check(!settings.Move(named, Stored(S::kOther, named), test.bound, test.now) && settings.writes == 0, std::string("a party that changed under the dialog writes nothing: ") + test.what);
  }
  // Not paused any more: nothing to answer.
  for (const S state : {S::kSame, S::kSameNewVault, S::kUnlinked}) {
    Settings settings;
    Check(!settings.Move(named, Stored(state, named), named, named) && settings.writes == 0, "a card that is not paused any more writes nothing");
  }
  // The stored link became one that a later Crescent wrote while the dialog was open (the card was drawn from a malformed one, which has the button): nothing is written.
  {
    Settings settings;
    Check(settings.Move(named, Stored(S::kUnknown, named, /*newer=*/false), named, named) && settings.writes == 1, "a malformed link is moved");
    Settings newer;
    Check(!newer.Move(named, Stored(S::kUnknown, named, /*newer=*/true), named, named) && newer.writes == 0, "a link of a newer Crescent is not written over");
  }
  // A party with no vault cannot own a link.
  {
    Settings settings;
    Check(!settings.Move({"acct-b", ""}, Stored(S::kOther, named), {"acct-b", ""}, {"acct-b", "vault-b"}) && settings.writes == 0, "no vault named: nothing is written");
  }
  // The Hub's own computer cannot tell its vault at once, and an empty vault no longer stands for the one named (finding 4 of the third review): the host reads the Hub's vault
  // first, and the Move is made only for a vault that is known and is the one named. B/V1 named, B's Hub retired and B/V2 started: the account matches, the vault does not.
  {
    Settings settings;
    const sync::ConfigParty hub{"acct-h", "vault-h"};
    Check(!settings.Move(hub, Stored(S::kOther, hub), hub, {"acct-h", ""}) && settings.writes == 0, "a party whose vault is not known is not the one named: nothing is written");
    Settings read;
    Check(read.Move(hub, Stored(S::kOther, hub), hub, {"acct-h", "vault-h"}) && read.written.vault == "vault-h", "with the Hub's vault read and equal to the named one, it is written");
    Settings retired;
    Check(!retired.Move(hub, Stored(S::kOther, hub), hub, {"acct-h", "vault-h2"}) && retired.writes == 0, "the vault that was read is another one (the Hub was retired and replaced): nothing is written");
    Settings other;
    Check(!other.Move(hub, Stored(S::kOther, hub), hub, {"acct-x", ""}) && other.writes == 0, "and its account must still be the one named");
  }
}

// 5.1: the one sentence when the disk did not confirm the owner of a Move, as the design writes it; and the switch row.
void NotConfirmedAndTheSwitch() {
  Same(crescent::kConfigLinkMoveUnconfirmedNote, u"Couldn’t confirm that the change was saved, so theme sync stays paused until Crescent is opened again.", "the line when the disk did not confirm the owner");
  Check(std::u16string(crescent::kConfigLinkMoveUnconfirmedNote).find(u'\'') == std::u16string::npos, "typographic apostrophe in it");
  // Whatever the state says, and whoever the accounts are, that is the whole card: one sentence and nothing to press.
  for (const S state : {S::kSame, S::kSameNewVault, S::kUnknown, S::kOther, S::kNoParty, S::kUnlinked}) {
    for (const bool newer : {false, true}) {
      for (const bool known : {false, true}) {
        ConfigLinkTextInput input = Input(state, known ? kFirst : u"", known ? kNow : u"", /*account=*/true);
        input.newer = newer;
        input.profile_on_another_account = known;
        input.move_unconfirmed = true;
        const ConfigLinkTexts got = crescent::ConfigLinkTextsFor(input);
        Check(got.note == crescent::kConfigLinkMoveUnconfirmedNote && got.row.empty() && got.button.empty() && got.dialog_title.empty() && got.dialog_paragraph.empty() &&
                  got.dialog_ok.empty() && got.dialog_cancel.empty(),
              "unconfirmed: the sentence, no row, no button, no dialog");
      }
    }
  }
  Check(!crescent::ConfigLinkTextsFor(Input(S::kOther, kFirst, kNow, true)).button.empty(), "and without it the question still has its button");
  // The switch is never disabled by the link: its only input is whether theme sync can be used here and whether it is on (a switch that is on can always be turned off). A
  // pause is not an input, so none of the link's states can disable or hide it.
  Check(crescent::ThemeSyncSwitchEnabled(false, false), "usable here, off: enabled");
  Check(crescent::ThemeSyncSwitchEnabled(false, true), "usable here, on: enabled");
  Check(crescent::ThemeSyncSwitchEnabled(true, true), "not usable here, on: it can still be turned off");
  Check(!crescent::ThemeSyncSwitchEnabled(true, false), "not usable here, off: nothing to turn on");
}

}  // namespace

int main() {
  PausedOtherAccount();
  PausedUnknown();
  RunningInAnotherProfile();
  NothingToSay();
  OneSource();
  WithCustomizations();
  TheMove();
  NotConfirmedAndTheSwitch();
  if (g_failures) {
    std::fprintf(stderr, "%d of %d checks failed\n", g_failures, g_checks);
    return 1;
  }
  std::printf("%d checks, %d failures\n", g_checks, g_failures);
  return 0;
}
