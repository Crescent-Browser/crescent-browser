// Copyright 2026 Crescent Authors. MIT License.
// What Windows Firewall says about other devices reaching the Hub that runs in this program, read through its COM interfaces (no elevation, nothing changed), and the
// page where a person lets the program through. Listening without a rule makes Windows ask by itself; "Cancel" there, or an account without admin rights, leaves a rule
// that blocks, which nothing but that page undoes. How the facts are judged is windows_firewall_policy.h.
#ifndef CRESCENT_WINDOWS_FIREWALL_H_
#define CRESCENT_WINDOWS_FIREWALL_H_

#include <optional>
#include <string>
#include <vector>

#include "base/files/file_path.h"
#include "crescent/windows_firewall_policy.h"

namespace crescent::firewall {

// Whether `rule_program`, a rule's program as the firewall keeps it (compared without case, and it may hold %VARIABLES%), is `program`.
bool SameProgram(const std::wstring& rule_program, const base::FilePath& program);

// The rules about inbound traffic, and the profiles of the networks of `adapters` (their GUIDs, as net::NetworkInterface::name has them; the profiles in force when the
// system names none of them). nullopt when the firewall cannot be read. Blocking; on a thread with COM initialised.
std::optional<Facts> Read(const base::FilePath& program, const std::vector<std::string>& adapters);

// The Hub of this program on `port`, on the networks whose addresses its pairing codes offer (sync_network.h: ChooseLanHosts). Blocking; on a thread with COM
// initialised.
Verdict CheckHub(int port);

// Opens Windows's "Allowed apps" page. Blocking.
void OpenAllowedApps();

}  // namespace crescent::firewall

#endif  // CRESCENT_WINDOWS_FIREWALL_H_
