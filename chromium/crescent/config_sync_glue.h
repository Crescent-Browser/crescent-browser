// Copyright 2026 Crescent Authors. MIT License.
// What config sync's parts, theme sync (theme_sync_host.h), entry sync (entry_sync_host.h) and the computer record (config_sync_link.h), need of the browser: where this computer stands, the party that is open,
// how the vault is asked, the stored link in Local State (config_link_prefs.h) and this computer's name. They were part of theme_sync_browser.cc; the record keeper needs the same
// answers, so they live here once. UI thread only.
#ifndef CRESCENT_CONFIG_SYNC_GLUE_H_
#define CRESCENT_CONFIG_SYNC_GLUE_H_

#include <functional>
#include <set>
#include <string>

#include "base/files/file_path.h"
#include "base/functional/callback.h"
#include "build/build_config.h"
#include "crescent/theme_sync_host.h"
#include <native/core/sync/config_link.h>
#include <native/core/sync/dev_record.h>

namespace crescent {

// Whether this run may change the config folder at all (a copy that does not, cannot sync themes).
bool MayWriteThemes();

#if BUILDFLAG(IS_MAC)
// This computer has joined a Hub (its pairing is linked).
bool JoinedHere();
#endif

// "Sync my customizations" is on, and this run may do it: never with the config folder of another run, and not on Windows.
bool CustomizationsOn();

// Where this computer stands: the [sync] themes switch, CustomizationsOn (Place::link_on), whether a Hub runs here or this computer has joined one, and whether it is held (the Hub is being moved, or a joined computer
// has not pulled lately).
ThemeSyncHost::Place WhereThisComputerStands();

// The party open now (native/core/sync/config_link.h): the account behind the vault a command would go to and, where it can be told at once, that vault.
sync::ConfigParty PartyNow();

// The vault's answer to `action` ("status", "themeRecords", "configRecords", "entryRecords", "flush", "command" or "entryCommand"), through the joined computer's replica or the Hub. Never answered inside this call.
void AskTheVault(const std::string& action, const std::string& args, base::OnceCallback<void(std::string)> done);
#if !BUILDFLAG(IS_WIN)
// The same for a pass of entry sync, which can be given up at any moment. `still_wanted` is asked on the vault's own sequences, before the question and,
// for a command, after each of the replica's pulls, right before it is made and before it is sent (DesktopReplica::CallTextWhile). Once it is false the answer is NOT_WANTED.
void AskTheVaultWhile(std::function<bool()> still_wanted, const std::string& action, const std::string& args, base::OnceCallback<void(std::string)> done);
#endif

// The Move's write of the owner, with the disk's word (docs/plans/v0.2/sync-phase-1.md 3.1 and 5.1).
void WriteOwnerDurably(const base::FilePath& local_state_file, const sync::ConfigOwner& owner, base::OnceCallback<void(bool)> done);

// The stored link and the party, as the host and the record keeper take them: Local State's crescent.config_sync read and written, and PartyNow. `local_state_file` is where Local State is
// stored (the Move reads it back).
ThemeSyncHost::Link BrowserConfigLink(const base::FilePath& local_state_file);

// This computer's operating system and its name as the list shows it (ConfigSyncLink::RecordName of what the person calls this computer). The name is empty until ShareStore has
// loaded, so a pass before that writes nothing.
sync::DevIdentity ThisComputer();

// The sync switches that are on here, by name: "themes" while [sync] themes is on, "customizations" while CustomizationsOn().
std::set<std::string> SyncSwitchesOn();

}  // namespace crescent

#endif  // CRESCENT_CONFIG_SYNC_GLUE_H_
