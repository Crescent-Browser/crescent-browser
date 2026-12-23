// Copyright 2026 Crescent Authors. MIT License.
// What Settings says of Windows Firewall: the judgement on answers made up here (windows_firewall_policy.h), and one read of this PC's firewall (windows_firewall.h),
// which changes nothing. Nothing listens.
#include <stdio.h>

#include <string>
#include <vector>

#include "base/at_exit.h"
#include "base/command_line.h"
#include "base/files/file_path.h"
#include "base/path_service.h"
#include "base/win/scoped_com_initializer.h"
#include "crescent/windows_firewall.h"

namespace {

using namespace crescent::firewall;

int g_checks = 0;
int g_failures = 0;

void Check(bool ok, const std::string& what) {
  ++g_checks;
  if (!ok) {
    ++g_failures;
    fprintf(stderr, "FAIL %s\n", what.c_str());
  }
}

constexpr int kPort = 59730;

Profile Network(int bit) { return {.bit = bit}; }

// The rule Windows's own question makes: one program, TCP, any port, on the profiles that were ticked.
Rule Program(bool block, int profiles, bool this_program = true) {
  return {.block = block, .protocol = kTcp, .profiles = profiles, .names_program = true, .this_program = this_program, .ports = "*"};
}

Verdict On(int bit, std::vector<Rule> rules) { return Judge({{Network(bit)}, std::move(rules)}, kPort); }

void Judgement() {
  Check(On(kPrivate, {}) == Verdict::kNoRule, "no rule at all");
  Check(On(kPrivate, {Program(false, kPrivate)}) == Verdict::kAllowed, "the rule of Windows's question, on the network it was made for");
  Check(On(kPublic, {Program(false, kPrivate)}) == Verdict::kPublicNetwork, "the same rule on a Public network");
  Check(On(kDomain, {Program(false, kAllProfiles)}) == Verdict::kAllowed, "a rule for every profile");
  Check(On(kPrivate, {Program(true, kAllProfiles)}) == Verdict::kBlocked, "\"Cancel\" in Windows's question: a rule that blocks");
  Check(On(kPrivate, {Program(false, kPrivate), Program(true, kPrivate)}) == Verdict::kBlocked, "a block wins over an allow");
  Check(On(kPublic, {Program(true, kPublic)}) == Verdict::kPublicNetwork, "blocked on Public networks only says Public");
  Check(On(kPrivate, {Program(true, kPublic), Program(false, kPrivate)}) == Verdict::kAllowed, "a block for another profile does not count");
  Check(On(kPrivate, {Program(false, kPrivate, /*this_program=*/false)}) == Verdict::kNoRule, "another program's rule");
  Check(On(kPrivate, {Program(true, kPrivate, /*this_program=*/false)}) == Verdict::kNoRule, "another program's block");

  Rule udp = Program(false, kPrivate);
  udp.protocol = 17;
  Check(On(kPrivate, {udp}) == Verdict::kNoRule, "a UDP rule says nothing of the Hub");
  Rule narrowed = Program(true, kPrivate);
  narrowed.narrowed = true;  // (some addresses, an interface, a port of the other end)
  Check(On(kPrivate, {narrowed, Program(false, kPrivate)}) == Verdict::kUnknown, "a block with limits beside a broad allow: cannot be told");
  Check(On(kPrivate, {narrowed}) == Verdict::kNoRule, "with nothing that lets it in, the block changes nothing");
  Check(On(kPrivate, {narrowed, Program(true, kPrivate)}) == Verdict::kBlocked, "a block with no limits is one all the same");
  Rule narrow_allow = Program(false, kPrivate);
  narrow_allow.narrowed = true;
  Check(On(kPrivate, {narrow_allow}) == Verdict::kUnknown, "an allow with limits and no other: cannot be told");
  Check(On(kPrivate, {narrow_allow, Program(false, kPrivate)}) == Verdict::kAllowed, "beside a broad allow it changes nothing");
  Check(On(kPrivate, {narrow_allow, Program(true, kPrivate)}) == Verdict::kBlocked, "and a block stands over it");
  const Rule some_addresses = {.narrowed = true, .some_addresses = true};  // every program and port, for some remote addresses
  Check(On(kPrivate, {some_addresses}) == Verdict::kUnknown, "an allow for some addresses that names no program and no port may let a device in");
  Check(On(kPublic, {Rule{.profiles = kPrivate, .narrowed = true, .some_addresses = true}}) == Verdict::kPublicNetwork, "but not on a network it is not for");
  Check(On(kPrivate, {Rule{.protocol = 17, .narrowed = true, .some_addresses = true}}) == Verdict::kNoRule, "nor one for another protocol");
  // Windows makes such a rule for every Store app, narrowed to its user: it says nothing of this browser, and "no rule" stays said.
  Check(On(kPrivate, {Rule{.narrowed = true}}) == Verdict::kNoRule, "an open rule narrowed to a user or an interface is not taken for one");
  Rule service = narrowed;
  service.names_program = service.this_program = false;
  service.elsewhere = true;
  Check(On(kPrivate, {service, Program(false, kPrivate)}) == Verdict::kAllowed, "a service's or a Store app's rule is not about this browser");
  Rule narrowed_public = narrowed;
  narrowed_public.profiles = kPublic;
  Check(Judge({{Network(kPrivate), Network(kPublic)}, {narrowed_public, Program(false, kPublic)}}, kPort) == Verdict::kNoRule, "a network surely shut is said beside one that cannot be told");
  Check(Judge({{Network(kPrivate), Network(kPublic)}, {narrowed_public, Program(false, kAllProfiles)}}, kPort) == Verdict::kUnknown, "one that cannot be told beside one that is open: nothing definite");
  Rule port = {.protocol = kTcp, .ports = "59000-60000"};
  Check(On(kPrivate, {port}) == Verdict::kAllowed, "a rule for no program that names the port");
  port.ports = "*";
  Check(On(kPrivate, {port}) == Verdict::kNoRule, "an open rule for no program is not taken as an answer");
  Rule other_port = Program(false, kPrivate);
  other_port.ports = "80,443";
  Check(On(kPrivate, {other_port}) == Verdict::kNoRule, "a program rule for other ports");

  Check(PortsCover("", 1) && PortsCover("*", 1) && PortsCover("80,59730", kPort) && PortsCover("59730-59740", kPort) && PortsCover("1-65535", kPort), "ports that cover it");
  Check(!PortsCover("80", kPort) && !PortsCover("59731-59740", kPort) && !PortsCover("RPC", kPort) && !PortsCover("-5", 5) && !PortsCover("999999999999", kPort), "ports that do not");

  Profile off = Network(kPrivate);
  off.enabled = false;
  Check(Judge({{off}, {Program(true, kPrivate)}}, kPort) == Verdict::kAllowed, "the firewall off (or another one in its place): nothing to say");
  Profile closed = Network(kPublic);
  closed.block_all_inbound = true;
  Check(Judge({{closed}, {Program(false, kAllProfiles)}}, kPort) == Verdict::kBlocked, "\"Block all incoming connections\" blocks whatever the rules say");
  Profile open = Network(kPrivate);
  open.allows_by_default = true;
  Check(Judge({{open}, {}}, kPort) == Verdict::kAllowed, "a profile that lets in what no rule speaks of");
  Check(Judge({{Network(kPrivate), Network(kPublic)}, {Program(false, kPrivate)}}, kPort) == Verdict::kPublicNetwork, "two networks, the Public one shut");
  Check(Judge({{Network(kPrivate), Network(kPublic)}, {}}, kPort) == Verdict::kNoRule, "neither lets it in");
  Check(Judge({}, kPort) == Verdict::kUnknown, "no network known");
}

// An answer counts only for the Hub and the network it was asked about.
void Replies() {
  CheckGate gate;
  const uint64_t first = gate.Begin();
  Check(gate.Current(first), "the answer to the latest reading is taken");
  const uint64_t second = gate.Begin();
  Check(!gate.Current(first) && gate.Current(second), "an earlier one is not");
  gate.Changed();
  Check(!gate.Current(second), "nor one asked before the Hub or the network changed");
}

void Texts() {
  Check(Line(Verdict::kAllowed).empty() && Line(Verdict::kUnknown).empty(), "nothing is said when it is let in, or cannot be told");
  Check(Line(Verdict::kBlocked) == u"Windows Firewall is blocking other devices from reaching this Hub.", "blocked");
  Check(Line(Verdict::kNoRule) == u"Windows Firewall has no rule that lets other devices reach this Hub.", "no rule");
  Check(Line(Verdict::kPublicNetwork).find(u"Public") != std::u16string::npos, "a Public network is named");
}

void Paths() {
  const base::FilePath program(L"C:\\Users\\Someone\\AppData\\Local\\Crescent Browser\\Application\\chrome.exe");
  Check(SameProgram(L"c:\\users\\someone\\appdata\\local\\crescent browser\\application\\chrome.exe", program), "a rule's path is compared without case");
  Check(!SameProgram(L"C:\\Other\\chrome.exe", program) && !SameProgram(L"", program) && !SameProgram(L"System", program), "another program, no program, the system");
  base::FilePath windows;
  CHECK(base::PathService::Get(base::DIR_WINDOWS, &windows));
  Check(SameProgram(L"%SystemRoot%\\notepad.exe", windows.Append(L"notepad.exe")), "a path written with a variable");
}

// The real reader on this PC: read only. What it answers depends on the PC, so only that it answers is checked.
void ThisPc() {
  base::win::ScopedCOMInitializer com;
  base::FilePath program;
  CHECK(base::PathService::Get(base::FILE_EXE, &program));
  const std::optional<Facts> facts = Read(program, {});
  Check(facts.has_value() && !facts->networks.empty() && !facts->rules.empty(), "this PC's firewall can be read without elevation: its profiles and its rules");
  if (!facts) return;
  Check(Judge(*facts, kPort) != Verdict::kUnknown, "and judged");
  size_t about_programs = 0;
  for (const Rule& rule : facts->rules) about_programs += rule.names_program;
  printf("  %zu inbound rules (%zu about a program), %zu profile(s) in force; CheckHub says %d\n", facts->rules.size(), about_programs, facts->networks.size(),
         static_cast<int>(CheckHub(kPort)));
}

}  // namespace

int main(int argc, char** argv) {
  base::AtExitManager exit_manager;
  base::CommandLine::Init(argc, argv);
  Judgement();
  Replies();
  Texts();
  Paths();
  ThisPc();
  printf("%d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
