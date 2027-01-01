// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/windows_firewall.h"

#include <windows.h>
#include <netfw.h>
#include <netlistmgr.h>
#include <objbase.h>
#include <wrl/client.h>

#include <algorithm>
#include <utility>

#include "base/base_paths.h"
#include "base/command_line.h"
#include "base/path_service.h"
#include "base/process/launch.h"
#include "base/strings/string_util.h"
#include "base/strings/utf_string_conversions.h"
#include "base/win/scoped_bstr.h"
#include "base/win/scoped_variant.h"
#include "crescent/sync_network.h"
#include "net/base/network_interfaces.h"

namespace crescent::firewall {
namespace {

using Microsoft::WRL::ComPtr;

template <typename T>
std::wstring Text(T* object, HRESULT (STDMETHODCALLTYPE T::*get)(BSTR*)) {
  base::win::ScopedBstr value;
  if (FAILED((object->*get)(value.Receive())) || !value.Get()) return std::wstring();
  return std::wstring(value.Get(), value.Length());
}

// A rule's addresses or interface kinds that leave out nobody on the local network.
bool OpenTo(const std::wstring& value) { return value.empty() || value == L"*" || value == L"All" || value == L"LocalSubnet"; }

// The rule as the policy judges it; nullopt for one that is off or about outbound traffic.
std::optional<Rule> ReadRule(INetFwRule* rule, const base::FilePath& program) {
  VARIANT_BOOL enabled = VARIANT_FALSE;
  NET_FW_RULE_DIRECTION direction = NET_FW_RULE_DIR_OUT;
  NET_FW_ACTION action = NET_FW_ACTION_ALLOW;
  if (FAILED(rule->get_Enabled(&enabled)) || !enabled || FAILED(rule->get_Direction(&direction)) || direction != NET_FW_RULE_DIR_IN || FAILED(rule->get_Action(&action))) {
    return std::nullopt;
  }
  Rule read;
  read.block = action == NET_FW_ACTION_BLOCK;
  long protocol = kAnyProtocol, profiles = kAllProfiles;
  if (FAILED(rule->get_Protocol(&protocol)) || FAILED(rule->get_Profiles(&profiles))) return std::nullopt;
  read.protocol = static_cast<int>(protocol);
  read.profiles = static_cast<int>(profiles);
  const std::wstring application = Text(rule, &INetFwRule::get_ApplicationName);
  read.names_program = !application.empty();
  read.this_program = SameProgram(application, program);
  read.ports = base::WideToUTF8(Text(rule, &INetFwRule::get_LocalPorts));  // (fails, and stays empty, for a protocol with no ports)
  base::win::ScopedVariant interfaces;
  const bool some_interfaces = SUCCEEDED(rule->get_Interfaces(interfaces.Receive())) && interfaces.type() != VT_EMPTY && interfaces.type() != VT_NULL;
  const std::wstring remote_ports = Text(rule, &INetFwRule::get_RemotePorts);
  read.some_addresses = !OpenTo(Text(rule, &INetFwRule::get_RemoteAddresses));
  read.narrowed = some_interfaces || (!remote_ports.empty() && remote_ports != L"*") || read.some_addresses ||
                  !OpenTo(Text(rule, &INetFwRule::get_LocalAddresses)) || !OpenTo(Text(rule, &INetFwRule::get_InterfaceTypes));
  read.elsewhere = !Text(rule, &INetFwRule::get_ServiceName).empty();
  ComPtr<INetFwRule3> extended;
  if (SUCCEEDED(rule->QueryInterface(IID_PPV_ARGS(&extended)))) {
    long secure = 0;
    const bool for_someone = !Text(extended.Get(), &INetFwRule3::get_LocalUserOwner).empty() || !Text(extended.Get(), &INetFwRule3::get_LocalUserAuthorizedList).empty() ||
                             !Text(extended.Get(), &INetFwRule3::get_RemoteUserAuthorizedList).empty() || !Text(extended.Get(), &INetFwRule3::get_RemoteMachineAuthorizedList).empty() ||
                             (SUCCEEDED(extended->get_SecureFlags(&secure)) && secure != 0);
    read.narrowed = read.narrowed || for_someone;
    read.some_addresses = read.some_addresses && !for_someone;
    read.elsewhere = read.elsewhere || (!read.this_program && !Text(extended.Get(), &INetFwRule3::get_LocalAppPackageId).empty());
  }
  return read;
}

bool ReadRules(INetFwPolicy2* policy, const base::FilePath& program, std::vector<Rule>* out) {
  ComPtr<INetFwRules> rules;
  ComPtr<IUnknown> unknown;
  ComPtr<IEnumVARIANT> each;
  if (FAILED(policy->get_Rules(&rules)) || FAILED(rules->get__NewEnum(&unknown)) || FAILED(unknown.As(&each))) return false;
  while (true) {
    base::win::ScopedVariant value;
    ULONG fetched = 0;
    const HRESULT next = each->Next(1, value.Receive(), &fetched);
    if (FAILED(next)) return false;
    if (next != S_OK || fetched != 1) return true;
    ComPtr<INetFwRule> rule;
    if (value.type() != VT_DISPATCH || !V_DISPATCH(value.ptr()) || FAILED(V_DISPATCH(value.ptr())->QueryInterface(IID_PPV_ARGS(&rule)))) continue;
    if (std::optional<Rule> read = ReadRule(rule.Get(), program)) out->push_back(std::move(*read));
  }
}

// The profile bits of the networks `adapters` are connected to; 0 when the system names none of them.
int ProfilesOf(const std::vector<std::string>& adapters) {
  ComPtr<INetworkListManager> manager;
  ComPtr<IEnumNetworkConnections> connections;
  if (FAILED(::CoCreateInstance(__uuidof(NetworkListManager), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&manager))) || FAILED(manager->GetNetworkConnections(&connections))) return 0;
  int bits = 0;
  while (true) {
    ComPtr<INetworkConnection> connection;
    ULONG fetched = 0;
    if (connections->Next(1, &connection, &fetched) != S_OK || fetched != 1) return bits;
    GUID id = {};
    wchar_t text[64] = {};
    ComPtr<INetwork> network;
    NLM_NETWORK_CATEGORY category = NLM_NETWORK_CATEGORY_PUBLIC;
    if (FAILED(connection->GetAdapterId(&id)) || !::StringFromGUID2(id, text, 64) || FAILED(connection->GetNetwork(&network)) || FAILED(network->GetCategory(&category))) continue;
    const std::string adapter = base::WideToUTF8(text);
    if (std::ranges::none_of(adapters, [&](const std::string& have) { return base::EqualsCaseInsensitiveASCII(have, adapter); })) continue;
    bits |= category == NLM_NETWORK_CATEGORY_DOMAIN_AUTHENTICATED ? kDomain : category == NLM_NETWORK_CATEGORY_PRIVATE ? kPrivate : kPublic;
  }
}

}  // namespace

bool SameProgram(const std::wstring& rule_program, const base::FilePath& program) {
  if (rule_program.empty()) return false;
  std::wstring expanded = rule_program;
  if (const DWORD size = ::ExpandEnvironmentStringsW(rule_program.c_str(), nullptr, 0)) {
    std::wstring into(size, L'\0');
    if (::ExpandEnvironmentStringsW(rule_program.c_str(), into.data(), size) == size) {
      into.resize(size - 1);
      expanded = std::move(into);
    }
  }
  return base::FilePath::CompareEqualIgnoreCase(expanded, program.value());
}

std::optional<Facts> Read(const base::FilePath& program, const std::vector<std::string>& adapters) {
  ComPtr<INetFwPolicy2> policy;
  if (FAILED(::CoCreateInstance(__uuidof(NetFwPolicy2), nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&policy)))) return std::nullopt;
  int bits = ProfilesOf(adapters);
  if (!bits) {
    long current = 0;
    if (FAILED(policy->get_CurrentProfileTypes(&current))) return std::nullopt;
    bits = static_cast<int>(current);
  }
  Facts facts;
  for (const int bit : {kDomain, kPrivate, kPublic}) {
    if (!(bits & bit)) continue;
    const auto type = static_cast<NET_FW_PROFILE_TYPE2>(bit);
    VARIANT_BOOL enabled = VARIANT_FALSE, block_all = VARIANT_FALSE;
    NET_FW_ACTION action = NET_FW_ACTION_BLOCK;
    if (FAILED(policy->get_FirewallEnabled(type, &enabled)) || FAILED(policy->get_BlockAllInboundTraffic(type, &block_all)) || FAILED(policy->get_DefaultInboundAction(type, &action))) {
      return std::nullopt;
    }
    facts.networks.push_back({.bit = bit, .enabled = !!enabled, .block_all_inbound = !!block_all, .allows_by_default = action == NET_FW_ACTION_ALLOW});
  }
  if (!ReadRules(policy.Get(), program, &facts.rules)) return std::nullopt;
  return facts;
}

Verdict CheckHub(int port) {
  net::NetworkInterfaceList list;
  base::FilePath program;
  if (!net::GetNetworkList(&list, net::EXCLUDE_HOST_SCOPE_VIRTUAL_INTERFACES) || !base::PathService::Get(base::FILE_EXE, &program)) return Verdict::kUnknown;
  std::vector<SyncInterface> interfaces;
  for (const net::NetworkInterface& one : list) interfaces.push_back(ToSyncInterface(one));
  const std::vector<std::string> hosts = ChooseLanHosts(interfaces);
  std::vector<std::string> adapters;
  for (const SyncInterface& one : interfaces) {
    if (std::ranges::find(hosts, one.address.ToString()) != hosts.end()) adapters.push_back(one.name);
  }
  if (adapters.empty()) return Verdict::kUnknown;  // no network to be reached on: the pairing code says that
  const std::optional<Facts> facts = Read(program, adapters);
  return facts ? Judge(*facts, port) : Verdict::kUnknown;
}

void OpenAllowedApps() {
  base::FilePath system;
  if (!base::PathService::Get(base::DIR_SYSTEM, &system)) return;
  base::CommandLine command(system.Append(L"control.exe"));
  for (const wchar_t* argument : {L"/name", L"Microsoft.WindowsFirewall", L"/page", L"pageConfigureApps"}) command.AppendArgNative(argument);
  base::LaunchOptions options;
  options.grant_foreground_privilege = true;  // (the page comes up in front of the browser)
  base::LaunchProcess(command, options);
}

}  // namespace crescent::firewall
