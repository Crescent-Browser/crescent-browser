// Copyright 2026 Crescent Authors. MIT License.
#include <array>
#include <cmath>
#include <tuple>
#include <iostream>
#include "crescent/smoke_files.h"
#include "crescent/theme_test_support.h"
#include "base/at_exit.h"
#include "base/i18n/icu_util.h"
#include "base/path_service.h"
#include "ui/base/resource/resource_bundle.h"
#include "base/command_line.h"
#include "base/files/file.h"
#include "base/files/file_util.h"
#include "base/files/scoped_temp_dir.h"
#include "base/timer/elapsed_timer.h"
#include "base/json/json_reader.h"
#include "base/json/json_writer.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/string_util.h"
#include "base/uuid.h"
#include <limits>
#include <map>
#include "crescent/archive_export.h"
#include "crescent/browser_import.h"
#include "crescent/imported_state.h"
#include "crescent/import_persistence.h"
#include "crescent/import_default_policy.h"
#include "crescent/other_device_file_policy.h"
#include "crescent/import_review.h"
#include "crescent/themes.h"
#include "crescent/workspace_registry.h"
#include "base/strings/stringprintf.h"
#include "base/strings/string_number_conversions.h"
#include "crescent/chromium_session_import.h"
#include "components/sessions/core/session_service_commands.h"
#include "components/sessions/core/session_command.h"
#include "components/tab_groups/tab_group_color.h"
#include "components/tab_groups/tab_group_id.h"
#include "components/tab_groups/tab_group_visual_data.h"
#include "crescent/moz_lz4.h"
#include "crescent/browser_import_files.h"
#include "crescent/import_icon_policy.h"
#include "crescent/import_sources.h"
#include "crescent/source_safe_storage.h"
#include "crescent/login_import.h"
#include "sql/initialization.h"
#include "third_party/sqlite/sqlite3.h"
#include "base/numerics/byte_conversions.h"
#include "base/strings/string_view_util.h"
#include "base/time/time.h"
#include "crypto/aes_cbc.h"
#include "third_party/boringssl/src/include/openssl/evp.h"
#include <algorithm>
#include <set>
namespace {
// The source table's invariants (import_sources.h).
bool CheckImportSources() {
  bool pass=true;
  auto check=[&](bool b,std::string_view what,std::string_view source){
    if(!b) std::cerr<<what<<": "<<source<<'\n';
    pass&=b;
  };
  std::set<std::string_view> ids,names;
  size_t primary=0;
  for(const auto& s:crescent::kImportSources) {
    check(ids.insert(s.id).second,"Duplicate id",s.id);
    check(names.insert(s.name).second,"Duplicate name",s.name);
    check(!s.id.empty() && std::ranges::all_of(s.id,[](char c){return (c>='a'&&c<='z')||c=='-';}),"Id not lowercase",s.id);
    if(s.file) {
      check(s.family==crescent::ImportFamily::kCrescent && s.folder.empty() && s.marker.empty() && !s.primary &&
            s.safe_storage.empty() && !s.favicons,"File source with a folder, key or welcome tile",s.name);
    } else {
      check(!s.folder.empty() && !s.folder.starts_with("/") && s.folder.find("..")==std::string_view::npos,"Bad folder",s.name);
    }
    // Windows: a folder under one of the AppData folders, or none for a source not found there.
    const auto& windows=s.windows;
    const bool unknown=s.file || s.id=="comet" || s.id=="dia";
    check((windows.base==crescent::ImportWinBase::kNone)==unknown && windows.folder.empty()==unknown &&
          !windows.folder.starts_with("/") && windows.folder.find("..")==std::string_view::npos &&
          windows.folder.find('\\')==std::string_view::npos,"Bad Windows folder",s.name);
    check(windows.package.empty() || (s.id=="arc" && windows.base==crescent::ImportWinBase::kLocal),"Packaged source",s.name);
    check(!s.tags.empty() && !s.brings.empty() && s.color.size()==7 && s.color.starts_with("#"),"Missing description",s.name);
    check(crescent::FindImportSource(s.name)==&s && crescent::FindImportSourceById(s.id)==&s,"Lookup",s.name);
    const std::string_view marker=s.family==crescent::ImportFamily::kArc ? "StorableSidebar.json" :
        s.family==crescent::ImportFamily::kGecko ? "profiles.ini" :
        s.family==crescent::ImportFamily::kCrescent ? "" : "Local State";
    check(s.marker==marker,"Marker does not match the family",s.name);
    check(!s.profile_in_root || s.family==crescent::ImportFamily::kChromium,"Root Profile outside Chromium",s.name);
    check(!s.favicons || s.family!=crescent::ImportFamily::kGecko,"Gecko has no Favicons database",s.name);
    size_t tags=0; crescent::ForEachImportTag(s,[&](std::string_view t){ check(!t.empty(),"Empty tag",s.name); ++tags; });
    check(tags>0,"No tags",s.name);
    primary+=s.primary;
  }
  // The names imports were stored under before the table must keep working.
  for(const char* name:{"Arc","Chrome","Dia","Zen","Firefox"}) check(crescent::FindImportSource(name),"Lost source",name);
  for(const char* name:{"Brave","Microsoft Edge","Vivaldi","Opera","Chrome Beta","Chrome Canary","Chromium"})
    check(crescent::FindImportSource(name),"Missing Chromium-family source",name);
  check(primary==5,"Welcome page main sources","5");
  check(!crescent::FindImportSource("Safari") && !crescent::FindImportSource("chrome"),"Unexpected lookup","Safari/chrome");
  if(pass) std::cout<<"IMPORT_SOURCES_TABLE_PASS\n";
  return pass;
}
}  // namespace
namespace {
// What a browser run with --use-mock-keychain writes: "v10" (default data
// folder) or "v11" (custom folder) and AES-128-CBC with the mock password.
std::string MockEncrypt(std::string_view plain,std::string_view tag) {
  const std::string_view salt=tag=="v10"?"saltysalt":"pepper";
  std::array<uint8_t,16> key{};
  CHECK(PKCS5_PBKDF2_HMAC_SHA1("mock_password",13,reinterpret_cast<const uint8_t*>(salt.data()),
                               salt.size(),1003,key.size(),key.data()));
  std::array<uint8_t,16> iv; iv.fill(' ');
  const auto cipher=crypto::aes_cbc::Encrypt(key,iv,base::as_byte_span(plain));
  return std::string(tag)+std::string(base::as_string_view(base::span(cipher)));
}

// Crescent's own export read back as an import (crescent/crescent_export.h):
// the file is captured, decoded in the parser's place and normalized.
bool CheckCrescentExport() {
  bool pass=true;
  auto check=[&](bool b,const std::string& what){ if(!b) std::cerr<<"Crescent export: "<<what<<'\n'; pass&=b; };
  base::ScopedTempDir temp;
  CHECK(temp.CreateUniqueTempDir());
  const std::string kWindows=R"("windows":[
      {"activeSpace":"s1","tabs":[
        {"id":"a","url":"https://a.example/","title":"A","pinned":true,"favorite":true,"space":"s1","folder":""},
        {"id":"p1","url":"https://p1.example/","title":"P1","pinned":true,"space":"s1","folder":""},
        {"id":"p2","url":"https://p2.example/","title":"P2","pinned":true,"space":"s1","folder":""},
        {"id":"b","url":"https://b.example/","title":"B","pinned":true,"space":"s1","folder":"f2","pinName":"Bee","pinEmoji":"🐝"},
        {"id":"r1","url":"https://r1.example/","title":"R1","pinned":true,"space":"s1","folder":"f1"},
        {"id":"c","url":"https://c.example/","title":"C","pinned":true,"space":"s2","folder":"","split":"x1","splitLayout":1,"splitRatio":0.3},
        {"id":"d","url":"https://d.example/","title":"D","pinned":true,"space":"s2","folder":"","split":"x1","splitLayout":1,"splitRatio":0.3},
        {"id":"g","url":"https://g.example/","title":"G","pinned":true,"space":"s2","folder":""},
        {"id":"e","url":"https://e.example/","title":"E","pinned":false,"space":"s1","folder":""},
        {"url":"file:///tmp/x.html","title":"X","pinned":false,"space":"gone","folder":""}]},
      {"activeSpace":"s2","tabs":[
        {"id":"a","url":"https://a.example/","title":"A","pinned":true,"favorite":true,"space":"s1","folder":""},
        {"id":"p1","url":"https://p1.example/","title":"P1","pinned":true,"space":"s1","folder":""},
        {"id":"b","url":"https://b.example/","title":"B","pinned":true,"space":"s1","folder":"f2","pinName":"Bee","pinEmoji":"🐝"},
        {"id":"f","url":"https://f.example/","title":"F","pinned":false,"space":"s2","folder":""}]}]})";
  const std::string kHead=R"({
    "schema":"crescent-local-export/v2","exportId":"0b6f2b8e-6c1a-4d55-9a3e-1f2d3c4b5a69","profileName":"Work Mac",
    "organization":{
      "crescent.workspace_registry":{"version":1,"spaces":[
        {"id":"s1","name":"Personal","icon":"🏠","color":"#3366ff",
         "look":{"theme":"afterglow","custom1":"#112233","grain":30,"glow":50,"scheme":"dark","texture":"dots"}},
        {"id":"s2","name":"Work","icon":"💼","look":{"theme":"plaid"}},
        {"id":"s3","name":"Draft","draft":true}]},
      "crescent.sidebar_folders":{"version":1,"folders":[
        {"id":"f1","name":"Reading","space_id":"s1","parent_id":"","collapsed":false,"before_pin":"p2","slot":1},
        {"id":"f2","name":"Inner","space_id":"s1","parent_id":"f1"},
        {"id":"shut","name":"Shut","space_id":"s1","parent_id":"","collapsed":true,"before_pin":""},
        {"id":"slotted","name":"Slotted","space_id":"s2","parent_id":"","before_pin":"gone","slot":1},
        {"id":"loop","name":"Loop","space_id":"s2","parent_id":"loop"}]},
      "crescent.auto_archive_hours":24,"crescent.sound_effects":false,"crescent.link_routes":[],"other.secret":"x"},
    "appearance":{"theme":"lumen","options":{"lumen":{"scheme":"dark","junk":{"deep":[1,2,3]}}},"mode":"mono"},
    )";
  const std::string kExport=kHead+kWindows;
  // Capture, decode and normalize a file as the import sheet does.
  const auto folder=base::MakeAbsoluteFilePath(temp.GetPath());  // /var is a link on macOS
  auto import=[&](const std::string& name,const std::string& text)->crescent::BrowserImportResult {
    const auto path=folder.AppendASCII(name);
    CHECK(base::WriteFile(path,text));
    auto bytes=crescent::ReadBrowserImportSnapshot(path,"Crescent",nullptr);
    if(!bytes.error.empty()) return {base::DictValue(),bytes.error};
    auto decoded=crescent::DecodeBrowserImportSnapshotBytes(bytes.json);
    if(!decoded.has_value()) return {base::DictValue(),decoded.error()};
    return crescent::NormalizeBrowserImport(decoded->GetDict(),bytes.instance);
  };
  auto library_of=[](const crescent::BrowserImportResult& r)->const base::DictValue* {
    const auto* list=r.document.FindList("profiles");
    return r.error.empty() && list && list->size()==1 ? &(*list)[0].GetDict() : nullptr;
  };
  auto by_title=[](const base::DictValue& library) {
    std::map<std::string,const base::DictValue*> out;
    for(const auto& value:*library.FindList("nodes")) out[*value.GetDict().FindString("title")]=&value.GetDict();
    return out;
  };
  auto text=[](const base::DictValue* n,const char* key){ const auto* v=n?n->FindString(key):nullptr; return v?*v:std::string(); };
  const auto result=import("Crescent Data.json",kExport);
  const auto* library=library_of(result);
  if(!library) { check(false,"one library: "+result.error); return false; }
  check(*library->FindString("name")=="Work Mac" && *library->FindString("source_browser")=="Crescent","named");
  const auto& spaces=*library->FindList("spaces");
  check(spaces.size()==2,"two Spaces (a draft isn't one)");
  const auto& personal=spaces[0].GetDict();
  check(*personal.FindString("icon")=="🏠" && *personal.FindString("color")=="#3366ff" &&
        personal.FindDict("look") && !spaces[1].GetDict().FindDict("look"),"icon, colour, valid look only");
  auto nodes=by_title(*library);
  auto node=[&](const char* title)->const base::DictValue* { const auto it=nodes.find(title); return it==nodes.end()?nullptr:it->second; };
  std::string titles;
  for(const auto& [title,n]:nodes) titles+=title+",";
  check(library->FindList("nodes")->size()==17,"pins once, tabs, folders, split: "+titles);
  // Node order is the sidebar's order (BuildImportedOrganization places folders by it).
  std::map<std::string,size_t> order;
  for(const auto& value:*library->FindList("nodes")) order.emplace(*value.GetDict().FindString("title"),order.size());
  check(order["P1"]<order["Reading"] && order["Reading"]<order["P2"] && order["P2"]<order["Shut"],"folders among a Space's pins");
  check(order["R1"]<order["Inner"],"an unplaced folder in a folder sits after its pins");
  check(order["D"]<order["Slotted"] && order["Slotted"]<order["G"],"slot counts a split view as one row");
  check(text(node("Inner"),"parent_id")==text(node("Reading"),"id") && text(node("Reading"),"parent_id").empty(),"nested folders");
  check(node("Loop") && text(node("Loop"),"parent_id").empty() && node("Loop")->FindBool("keep")==true,"a folder that is its own parent sits at the Space");
  check(node("Reading") && node("Reading")->FindBool("collapsed")==false,"collapsed kept");
  check(text(node("A"),"category")=="favorite" && text(node("A"),"parent_id").empty(),"Favorite");
  check(text(node("B"),"category")=="saved" && text(node("B"),"parent_id")==text(node("Inner"),"id") &&
        text(node("B"),"custom_name")=="Bee" && text(node("B"),"emoji")=="🐝","pin name, emoji, folder");
  check(text(node("C"),"parent_id")==text(node("Split view"),"id") && text(node("D"),"parent_id")==text(node("Split view"),"id") &&
        text(node("Split view"),"category")=="saved","pinned split");
  const auto* layout=node("Split view")?node("Split view")->FindDict("layout"):nullptr;
  check(layout && text(layout,"layoutOrientation")=="vertical" && layout->FindDouble("ratio")==0.3,"split layout");
  check(text(node("E"),"category")=="today" && text(node("F"),"category")=="today","open tabs");
  check(node("X") && text(node("X"),"space_id")==text(&personal,"id") && node("X")->FindBool("openable")==false,"file page inert, unknown Space");
  const auto* profile=library->FindDict("crescent_profile");
  const auto* settings=profile?profile->FindDict("settings"):nullptr;
  check(settings && settings->FindInt("crescent.auto_archive_hours")==24 && !settings->Find("crescent.link_routes") &&
        !settings->Find("other.secret") && !settings->Find("crescent.workspace_registry"),"settings: Crescent's scalars only");
  const auto* appearance=profile?profile->FindDict("appearance"):nullptr;
  check(appearance && !appearance->FindDictByDottedPath("options.lumen.junk") &&
        text(appearance->FindDictByDottedPath("options.lumen"),"scheme")=="dark","appearance read as theme settings");
  check(crescent::IsValidImportedLibrary(*library),"valid library");
  // The Spaces and folders made from it.
  const auto organization=crescent::BuildImportedOrganization(*library);
  const auto* registry=organization.registry.FindList("spaces");
  check(registry && registry->size()==2 && (*registry)[0].GetDict().FindDict("look") && text((*registry)[0].GetDict().FindDict("look"),"theme")=="afterglow" &&
        !(*registry)[1].GetDict().FindDict("look"),"Space looks");
  // A theme of the exporter's own, which this computer does not have: it says what it was, so the Profile's look and a Space's are carried.
  {
    std::string own=kExport;
    base::ReplaceFirstSubstringAfterOffset(&own,0,R"("look":{"theme":"plaid"})",R"("look":{"theme":"harbor","rules":"afterglow","name":"Harbor","preset":"storm"})");
    base::ReplaceFirstSubstringAfterOffset(&own,0,R"("appearance":{"theme":"lumen","options":{)",
        R"("appearance":{"theme":"harbor","options":{"harbor":{"rules":"afterglow","name":"Harbor","preset":"storm"},"plaid":{"preset":"x"},)");
    const auto with_own=import("Own Theme.json",own);
    const auto* own_library=library_of(with_own);
    const auto* own_profile=own_library?own_library->FindDict("crescent_profile"):nullptr;
    const auto* look=own_profile?own_profile->FindDict("appearance"):nullptr;
    check(look && text(look,"theme")=="harbor" && text(look->FindDictByDottedPath("options.harbor"),"rules")=="afterglow" &&
          text(look->FindDictByDottedPath("options.harbor"),"preset")=="storm" && !look->FindDictByDottedPath("options.plaid") &&
          text(look->FindDictByDottedPath("options.lumen"),"scheme")=="dark","a theme of one's own as the Profile's look");
    const auto* work=own_library?&(*own_library->FindList("spaces"))[1].GetDict():nullptr;
    check(work && text(work->FindDict("look"),"theme")=="harbor" && text(work->FindDict("look"),"name")=="Harbor" &&
          text(work->FindDict("look"),"preset")=="storm","and as a Space's");
  }
  // The themes' defaults. An export from before them takes the steps it missed in its Spaces' looks, once the Spaces are made here, where the person's own themes
  // are known (the parser's process knows none): before version 1 a stored 55 and 60 become the calmer numbers, and before version 2 what is the theme's own
  // goes. A version 2 export keeps what it stored.
  {
    std::string loud=kExport;
    base::ReplaceFirstSubstringAfterOffset(&loud,0,R"("grain":30,"glow":50,"scheme":"dark")",R"("grain":55,"glow":60,"scheme":"auto")");
    base::ReplaceFirstSubstringAfterOffset(&loud,0,R"("look":{"theme":"plaid"})",R"("look":{"theme":"harbor","rules":"afterglow","name":"Harbor","grain":55,"glow":60})");
    auto of_version=[&](int version) {
      std::string text_of=loud;
      base::ReplaceFirstSubstringAfterOffset(&text_of,0,R"("appearance":{)",R"("appearance":{"defaults_version":)"+base::NumberToString(version)+",");
      return text_of;
    };
    const auto old_result=import("Old Defaults.json",loud);
    const auto one_result=import("Calmer Defaults.json",of_version(1));
    const auto new_result=import("New Defaults.json",of_version(2));
    const auto* old_library=library_of(old_result);
    const auto* one_library=library_of(one_result);
    const auto* new_library=library_of(new_result);
    if(old_library && one_library && new_library) {
      // What Space `i`'s look holds of the four, as the Profile gets it.
      auto four=[](const base::DictValue& from,size_t i) {
        const auto made_here=crescent::BuildImportedOrganization(from);
        const auto* list=made_here.registry.FindList("spaces");
        const auto* look=list && list->size()>i ? (*list)[i].GetDict().FindDict("look") : nullptr;
        if(!look) return std::string("no look");
        std::string held;
        for(const char* key:{"grain","glow"}) if(const auto value=look->FindInt(key)) held+=std::string(key)+"="+base::NumberToString(*value)+" ";
        for(const char* key:{"scheme","texture"}) if(const auto* value=look->FindString(key)) held+=std::string(key)+"="+*value+" ";
        return held;
      };
      check(four(*old_library,0)=="texture=dots ","an old export's Space look is brought up to date: "+four(*old_library,0));
      check(four(*one_library,0)=="grain=55 glow=60 texture=dots ","a version 1 export keeps its numbers: "+four(*one_library,0));
      check(four(*new_library,0)=="grain=55 glow=60 scheme=auto texture=dots ","a version 2 export keeps its Space look: "+four(*new_library,0));
      check(four(*old_library,1)=="grain=55 glow=60 ","a theme missing here keeps its Space's numbers: "+four(*old_library,1));
      crescent::UserTheme harbor;
      harbor.id="harbor";
      harbor.rules=crescent::Theme::kAfterglow;
      harbor.data.loaded=true;
      std::vector<crescent::UserTheme> own_themes;
      own_themes.push_back(std::move(harbor));
      crescent::SetUserThemes(std::move(own_themes));
      check(four(*old_library,1).empty(),"a theme of one's own on this computer is followed: "+four(*old_library,1));
      check(four(*new_library,1)=="grain=55 glow=60 ","and a version 2 export still keeps it");
      crescent::SetUserThemes({});
      const auto* old_look=old_library->FindDict("crescent_profile")->FindDict("appearance");
      const auto* new_look=new_library->FindDict("crescent_profile")->FindDict("appearance");
      check(old_look && !old_look->Find("defaults_version") && new_look && new_look->FindInt("defaults_version")==2,"the Profile's look says which defaults it is of");
    } else {
      check(false,"exports with loud Spaces read");
    }
  }
  const auto* made=organization.folders.FindList("folders");
  check(made && made->size()==5,"empty folders kept");
  if(made) for(const auto& value:*made) {
    const auto& f=value.GetDict();
    if(*f.FindString("name")=="Reading")
      check(text(&f,"before_pin")==text(node("P2"),"id") && f.FindBool("collapsed")==false,"Reading sits before P2, open");
    if(*f.FindString("name")=="Inner") check(f.FindBool("collapsed")==false,"a folder without the key is open");
    if(*f.FindString("name")=="Shut") check(f.FindBool("collapsed")==true,"a closed folder stays closed");
  }
  bool bee=false;
  for(const auto& pin:crescent::PendingImportedPins(*library,{},{})) bee|=pin.custom_name=="Bee" && pin.emoji=="🐝";
  check(bee,"pin emoji");
  // A newer export with a new pin first: every page keeps its node.
  std::string newer=kExport;
  newer.replace(newer.find(R"({"id":"a")"),0,R"({"id":"n","url":"https://n.example/","title":"N","pinned":true,"space":"s1","folder":""},)");
  const auto newer_result=import("Newer.json",newer);
  const auto* again=library_of(newer_result);
  if(again) {
    auto later=by_title(*again);
    bool same=true;
    for(const char* title:{"A","P1","P2","B","C","D","E","F","G","R1","Reading","Inner"})
      same&=later.contains(title) && text(later[title],"id")==text(node(title),"id");
    check(same && later.contains("N") && again->FindList("nodes")->size()==18,"a newer export pairs by page");
    check(*again->FindString("source_token")==*library->FindString("source_token"),"same source");
  } else check(false,"newer export read");
  // The Archive: closed pages, each in its Space as this import made it; one
  // the format refuses, a repeated id and an unknown Space are handled.
  {
    std::string archived=kExport;
    const auto at=archived.find(R"("windows":)");
    archived.insert(at,R"json("archive":[
      {"id":"11111111-1111-4111-8111-111111111111","url":"https://old.example/","title":"Old","space":"s1","reason":"auto","closedMs":1700000000000},
      {"id":"22222222-2222-4222-8222-222222222222","url":"https://work.example/","title":"Work page","space":"s2","reason":"manual","closedMs":1700000100000},
      {"id":"33333333-3333-4333-8333-333333333333","url":"https://lost.example/","title":"Lost","space":"gone"},
      {"id":"11111111-1111-4111-8111-111111111111","url":"https://dup.example/","title":"Dup","space":"s1"},
      {"id":"not-a-uuid","url":"https://x.example/","title":"X","space":"s1"},
      {"id":"44444444-4444-4444-8444-444444444444","url":"javascript:alert(1)","title":"Script","space":"s1"},
      {"id":"55555555-5555-4555-8555-555555555555","url":"https://odd.example/","title":"Odd","space":"s1","reason":"sometimes"},
      "string", 7],)json");
    const auto archived_result=import("Archived.json",archived);
    const auto* with=library_of(archived_result);
    const auto* kept=with && with->FindDict("crescent_profile") ? with->FindDict("crescent_profile")->FindList("archive") : nullptr;
    check(kept && kept->size()==3,"archive: valid records kept, once each");
    if(kept && kept->size()==3) {
      const auto& first_space=*with->FindList("spaces");
      const std::string personal_id=*first_space[0].GetDict().FindString("id"),work_id=*first_space[1].GetDict().FindString("id");
      check(*(*kept)[0].GetDict().FindString("space")==personal_id && *(*kept)[0].GetDict().FindString("reason")=="auto" &&
            *(*kept)[0].GetDict().FindString("title")=="Old","archive: Space mapped");
      check(*(*kept)[1].GetDict().FindString("space")==work_id && *(*kept)[1].GetDict().FindString("url")=="https://work.example/","archive: a Work page");
      check(*(*kept)[2].GetDict().FindString("space")==personal_id,"archive: an unknown Space goes to the first");
    }
    check(!library->FindDict("crescent_profile")->FindList("archive"),"no archive in an export without one");
    // An archive that isn't a list is ignored; with no Spaces listed the records go to the Home Space.
    std::string odd=kExport;
    odd.insert(odd.find(R"("windows":)"),R"json("archive":"not a list",)json");
    const auto odd_result=import("Odd.json",odd);
    const auto* odd_library=library_of(odd_result);
    check(odd_library && !odd_library->FindDict("crescent_profile")->FindList("archive"),"archive: not a list is ignored");
    const auto homeless=import("Homeless.json",R"json({"schema":"crescent-local-export/v2","archive":[
      {"id":"11111111-1111-4111-8111-111111111111","url":"https://old.example/","title":"Old","space":"x"}]})json");
    const auto* home=library_of(homeless);
    const auto* home_archive=home && home->FindDict("crescent_profile") ? home->FindDict("crescent_profile")->FindList("archive") : nullptr;
    check(home && home->FindList("spaces")->size()==1 && home_archive && home_archive->size()==1 &&
          *(*home_archive)[0].GetDict().FindString("space")==*(*home->FindList("spaces"))[0].GetDict().FindString("id"),
          "archive: with no Spaces the page goes to Home");
    // A sign-in in an address is dropped.
    std::string login=kExport;
    login.insert(login.find(R"("windows":)"),R"json("archive":[{"id":"11111111-1111-4111-8111-111111111111","url":"https://u:p@old.example/x","title":"Old","space":"s1"}],)json");
    const auto login_result=import("Login.json",login);
    const auto* login_library=library_of(login_result);
    const auto* login_archive=login_library && login_library->FindDict("crescent_profile") ? login_library->FindDict("crescent_profile")->FindList("archive") : nullptr;
    check(login_archive && login_archive->size()==1 && *(*login_archive)[0].GetDict().FindString("url")=="https://old.example/x","archive: sign-in dropped");
  }
  // v1: no ids. The same page pinned twice in a window is two pins; the same
  // pin in another window is one; a v1 file is its own source.
  std::string v1=R"({"schema":"crescent-local-export/v1","profileName":"Old",
    "organization":{"crescent.workspace_registry":{"version":1,"spaces":[{"id":"s1","name":"Personal"}]}},
    "windows":[{"tabs":[
      {"url":"https://same.example/","title":"Same","pinned":true,"space":"s1","folder":""},
      {"url":"https://same.example/","title":"Same","pinned":true,"space":"s1","folder":""}]},
     {"tabs":[{"url":"https://same.example/","title":"Same","pinned":true,"space":"s1","folder":""},
      {"url":"https://long.example/?q=)"+std::string(3000,'x')+R"(","title":"Long","pinned":true,"space":"s1","folder":""}]}]})";
  const auto old_result=import("Old.json",v1);
  const auto* old=library_of(old_result);
  check(old && old->FindList("nodes")->size()==3 && *old->FindString("source_token")!=*library->FindString("source_token"),
        "v1 pins by copy (a long address too), by file");
  // An address over what the Archive holds is not imported (it is reported, and the page stays behind); one at the
  // limit is. Nothing imported can then be lost from the Archive when its folder is deleted (kMaxPageURLBytes).
  {
    const std::string stem="https://long.example/?q=";
    const auto pin=[&](size_t length) {
      return R"({"url":")"+stem+std::string(length-stem.size(),'x')+R"(","title":"Long","pinned":true,"space":"s1","folder":""})";
    };
    const std::string limits=R"({"schema":"crescent-local-export/v1","profileName":"Old",
      "organization":{"crescent.workspace_registry":{"version":1,"spaces":[{"id":"s1","name":"Personal"}]}},
      "windows":[{"tabs":[)"+pin(crescent::kMaxPageURLBytes)+","+pin(crescent::kMaxPageURLBytes+1)+"]}]}";
    const auto limit_result=import("Limits.json",limits);
    const auto* limit_library=library_of(limit_result);
    check(limit_library && limit_library->FindList("nodes")->size()==1 &&
          crescent::ArchiveRecordFromDict(base::DictValue().Set("id","11111111-1111-4111-8111-111111111111")
              .Set("url",*(*limit_library->FindList("nodes"))[0].GetDict().FindString("url")).Set("space","s1")),
          "an address at the Archive's limit is imported, and the Archive takes it");
    bool oversized=false;
    if(limit_library)
      for(const auto& issue:*limit_library->FindList("issues")) oversized|=*issue.GetDict().FindString("reason")=="oversized-field-not-imported";
    check(oversized,"an address over the limit is reported, not imported");
  }
  // Not an export: another schema is reported, not-JSON is refused.
  const auto other=import("Other.json",R"({"schema":"something-else"})");
  bool reported=false;
  if(const auto* lib=library_of(other))
    for(const auto& issue:*lib->FindList("issues")) reported|=*issue.GetDict().FindString("reason")=="unsupported-crescent-export-schema";
  check(reported,"unknown schema reported");
  check(!import("Text.json","not json").error.empty(),"not JSON refused");
  check(!import("Empty.json","").error.empty(),"empty refused");
  check(!crescent::ReadBrowserImportSnapshot(folder,"Crescent",nullptr).error.empty(),"folder refused");
  if(pass) std::cout<<"CRESCENT_EXPORT_IMPORT_PASS\n";
  return pass;
}
// What running other browsers showed (tools/import-edge-cases): encrypted
// copies of a Profile's files, browsers' own session commands, trash and
// custom bookmark roots, and extension records that aren't the person's.
bool CheckSourceVariants() {
  bool pass=true;
  auto check=[&](bool b,const char* what){ if(!b) std::cerr<<what<<'\n'; pass&=b; };
  // Test Profiles are made with --use-mock-keychain; read them the same way.
  // The real Keychain is never touched here.
  base::CommandLine::ForCurrentProcess()->AppendSwitch("use-mock-keychain");
  crescent::SourceSafeStorage::AllowMockKeychainForTesting();  // a PC takes the switch only so
  const auto encrypt=&MockEncrypt;
  // One tab, plus commands Edge (131) and Vivaldi (22) write, and one with an
  // id Chromium knows (34, window extra data) but a payload it can't read.
  std::string plain("SNSS\3\0\0\0",8);
  auto add=[&](std::unique_ptr<sessions::SessionCommand> command) {
    const auto bytes=command->Serialize(nullptr);
    plain.append(reinterpret_cast<const char*>(bytes.data()),bytes.size());
  };
  const auto window=SessionID::NewUnique(),tab=SessionID::NewUnique();
  add(sessions::CreateSetWindowTypeCommand(window,sessions::SessionWindow::TYPE_NORMAL));
  add(sessions::CreateSetTabWindowCommand(window,tab));
  add(sessions::CreateSetTabIndexInWindowCommand(tab,0));
  sessions::SerializedNavigationEntry entry;entry.set_index(0);
  entry.set_virtual_url(GURL("https://example.org/encrypted"));entry.set_title(u"Encrypted tab");
  add(sessions::CreateUpdateTabNavigationCommand(tab,entry));
  add(sessions::CreateSetSelectedNavigationIndexCommand(tab,0));
  add(std::make_unique<sessions::SessionCommand>(131,4));
  add(std::make_unique<sessions::SessionCommand>(22,8));
  add(std::make_unique<sessions::SessionCommand>(34,3));
  add(std::make_unique<sessions::SessionCommand>(255,0));
  const auto decoded=crescent::DecodeChromiumSession(plain);
  check(decoded.FindList("windows") && decoded.FindList("windows")->size()==1 &&
        decoded.FindInt("skipped_commands")==3,"Another browser's own session commands hid its tabs");
  // The same session encrypted (SNSS version 5), with both key versions.
  std::string encrypted_v10;
  for(const char* tag:{"v10","v11"}) {
    std::string encrypted("SNSS\5\0\0\0",8);
    auto rest=base::as_byte_span(plain).subspan(8u);
    while(rest.size()>=2) {
      const size_t size=base::U16FromLittleEndian(rest.first<2u>());
      const auto blob=encrypt(base::as_string_view(rest.subspan(2u,size)),tag);
      encrypted.append(base::as_string_view(base::span(base::U32ToLittleEndian(static_cast<uint32_t>(blob.size())))));
      encrypted.append(blob);
      rest=rest.subspan(2u+size);
    }
    auto storage=base::MakeRefCounted<crescent::SourceSafeStorage>("Chrome");
    const auto decrypted=crescent::DecryptChromiumSession(encrypted,*storage);
    check(decrypted && decrypted->plain==plain && !decrypted->truncated,"Encrypted session did not decrypt to its plain form");
    // A running browser's partial last write: everything before it, said.
    const auto cut=crescent::DecryptChromiumSession(std::string_view(encrypted).substr(0,encrypted.size()-5),*storage);
    check(cut && cut->truncated && cut->plain.size()<plain.size(),"Cut-off encrypted session not reported");
    auto none=base::MakeRefCounted<crescent::SourceSafeStorage>("");
    check(!crescent::DecryptChromiumSession(encrypted,*none),"Decrypted a session without a key");
    if(std::string_view(tag)=="v10") encrypted_v10=encrypted;
  }
  // A Profile with only encrypted copies, as Chromium writes at the last
  // stage of its rollout, read from disk.
  auto titles=[](const crescent::BrowserImportResult& result) {
    std::multiset<std::string> out;
    if(const auto* profiles=result.document.FindList("profiles"))
      for(const auto& p:*profiles) for(const auto& n:*p.GetDict().FindList("nodes")) out.insert(*n.GetDict().FindString("title"));
    return out;
  };
  auto reasons=[](const crescent::BrowserImportResult& result) {
    std::multiset<std::string> out;
    if(const auto* profiles=result.document.FindList("profiles"))
      for(const auto& p:*profiles) for(const auto& i:*p.GetDict().FindList("issues")) out.insert(*i.GetDict().FindString("reason"));
    return out;
  };
  auto read=[&](const base::FilePath& root) {
    auto bytes=crescent::ReadBrowserImportSnapshot(root,"Chrome",nullptr);
    auto source=crescent::DecodeBrowserImportSnapshotBytes(bytes.json);
    if(!bytes.error.empty() || !source.has_value() || !source->is_dict()) return crescent::BrowserImportResult();
    return crescent::NormalizeBrowserImport(source->GetDict(),"fixture-instance");
  };
  {
    base::ScopedTempDir dir; CHECK(dir.CreateUniqueTempDir());
    // The reader refuses linked folders, and macOS's temporary folder is under /var -> /private/var.
    const auto root=base::MakeAbsoluteFilePath(dir.GetPath()),profile=root.AppendASCII("Default");
    CHECK(base::CreateDirectory(profile.AppendASCII("Sessions_Encrypted")));
    CHECK(base::CreateDirectory(profile.AppendASCII("Sessions")));
    CHECK(base::WriteFile(root.AppendASCII("Local State"),"{}"));
    CHECK(base::WriteFile(profile.AppendASCII("Preferences"),"{}"));
    auto bookmarks=[](const char* title) {
      return std::string(R"({"version":1,"roots":{"bookmark_bar":{"type":"folder","name":"Bar","children":[)")+
             R"({"type":"url","name":")"+title+R"(","url":"https://example.org/page"}]}}})";
    };
    CHECK(base::WriteFile(profile.AppendASCII("EncryptedBookmarks2"),encrypt(bookmarks("From the encrypted copy"),"v10")));
    CHECK(base::WriteFile(profile.AppendASCII("Sessions_Encrypted/Session_13400000000000000"),encrypted_v10));
    check(crescent::SourceNeedsKey(root,"Chrome"),"Encrypted-only Profile not flagged before reading");
    auto imported=titles(read(root));
    check(imported.contains("From the encrypted copy") && imported.contains("Encrypted tab"),
          "Encrypted-only Profile imported without its bookmarks or tabs");
    // While a browser writes both, the plain copy is read and no key is asked for...
    CHECK(base::WriteFile(profile.AppendASCII("Bookmarks"),bookmarks("From the plain copy")));
    const auto now=base::Time::Now();
    CHECK(base::TouchFile(profile.AppendASCII("Bookmarks"),now,now));
    CHECK(base::TouchFile(profile.AppendASCII("EncryptedBookmarks2"),now,now));
    imported=titles(read(root));
    check(imported.contains("From the plain copy") && !imported.contains("From the encrypted copy"),
          "Used the encrypted copy while the plain one was current");
    // ...unless the plain copy is stale.
    CHECK(base::TouchFile(profile.AppendASCII("Bookmarks"),now-base::Minutes(10),now-base::Minutes(10)));
    imported=titles(read(root));
    check(imported.contains("From the encrypted copy"),"Imported a stale plain copy over the encrypted one");
    // A copy that can't be decrypted is reported, not imported as garbage.
    CHECK(base::DeleteFile(profile.AppendASCII("Bookmarks")));
    CHECK(base::WriteFile(profile.AppendASCII("EncryptedBookmarks2"),"v99 not a key Crescent knows"));
    const auto locked=read(root);
    check(reasons(locked).contains("encrypted-bookmarks-locked") && titles(locked).contains("Encrypted tab"),
          "Undecryptable bookmarks not reported, or took the tabs with them");
    check(reasons(locked).contains("session-commands-skipped"),"Left-out session commands not reported");
    // An older plain copy is still better than none when the newer encrypted
    // one can't be decrypted.
    CHECK(base::WriteFile(profile.AppendASCII("Bookmarks"),bookmarks("From the older plain copy")));
    CHECK(base::TouchFile(profile.AppendASCII("Bookmarks"),now-base::Minutes(10),now-base::Minutes(10)));
    const auto older=read(root);
    check(titles(older).contains("From the older plain copy") && reasons(older).contains("encrypted-bookmarks-older-copy-used") &&
          !reasons(older).contains("encrypted-bookmarks-locked"),"Dropped the plain copy when the encrypted one failed");
    // Bookmarks saved to the person's account (kept apart by Chrome) join the bar.
    CHECK(base::WriteFile(profile.AppendASCII("AccountBookmarks"),bookmarks("Saved to the account")));
    const auto account=read(root);
    bool account_bar=false;
    if(const auto* profiles=account.document.FindList("profiles"))
      for(const auto& n:*profiles->front().GetDict().FindList("nodes"))
        account_bar|=*n.GetDict().FindString("source_key")=="bookmark/account.bookmark_bar";
    check(titles(account).contains("Saved to the account") && account_bar,"Account bookmarks not imported");
    // The Guest Profile is never read, so it never makes macOS ask.
    CHECK(base::DeletePathRecursively(profile.AppendASCII("EncryptedBookmarks2")));
    CHECK(base::DeletePathRecursively(profile.AppendASCII("Sessions_Encrypted")));
    check(!crescent::SourceNeedsKey(root,"Chrome"),"Asked for a key with only plain copies");
    const auto guest=root.AppendASCII("Guest Profile");
    CHECK(base::CreateDirectory(guest));
    CHECK(base::WriteFile(guest.AppendASCII("Preferences"),"{}"));
    CHECK(base::WriteFile(guest.AppendASCII("EncryptedBookmarks2"),encrypt(bookmarks("Guest"),"v10")));
    check(!crescent::SourceNeedsKey(root,"Chrome"),"Asked for a key for the Guest Profile");
  }
  // Arc's tabs come from its sidebar, so its encrypted session never makes
  // macOS ask.
  {
    base::ScopedTempDir dir; CHECK(dir.CreateUniqueTempDir());
    const auto root=base::MakeAbsoluteFilePath(dir.GetPath()),profile=root.AppendASCII("User Data/Default");
    CHECK(base::CreateDirectory(profile.AppendASCII("Sessions_Encrypted")));
    CHECK(base::WriteFile(profile.AppendASCII("Preferences"),"{}"));
    CHECK(base::WriteFile(profile.AppendASCII("Sessions_Encrypted/Session_13400000000000000"),encrypted_v10));
    check(!crescent::SourceNeedsKey(root,"Arc"),"Asked for Arc's key for a session Crescent doesn't use");
  }
  // Opera's older layout, with a leftover empty "Default" folder.
  {
    base::ScopedTempDir dir; CHECK(dir.CreateUniqueTempDir());
    const auto root=base::MakeAbsoluteFilePath(dir.GetPath());
    CHECK(base::CreateDirectory(root.AppendASCII("Default")));
    CHECK(base::WriteFile(root.AppendASCII("Local State"),"{}"));
    CHECK(base::WriteFile(root.AppendASCII("Preferences"),"{}"));
    CHECK(base::WriteFile(root.AppendASCII("Bookmarks"),
        R"({"version":1,"roots":{"bookmark_bar":{"type":"folder","name":"Bar","children":[{"type":"url","name":"Opera page","url":"https://example.org/opera"}]}}})"));
    auto bytes=crescent::ReadBrowserImportSnapshot(root,"Opera",nullptr);
    auto source=crescent::DecodeBrowserImportSnapshotBytes(bytes.json);
    CHECK(bytes.error.empty() && source.has_value() && source->is_dict());
    check(titles(crescent::NormalizeBrowserImport(source->GetDict(),"fixture-instance")).contains("Opera page"),
          "Opera's data-folder Profile lost to an empty Default folder");
  }
  // A command Chromium can't read loses only itself: its tab, not the others.
  {
    std::string session("SNSS\3\0\0\0",8);
    auto add_to=[](std::string& out,std::unique_ptr<sessions::SessionCommand> command) {
      const auto bytes=command->Serialize(nullptr);
      out.append(reinterpret_cast<const char*>(bytes.data()),bytes.size());
    };
    const auto w=SessionID::NewUnique();
    add_to(session,sessions::CreateSetWindowTypeCommand(w,sessions::SessionWindow::TYPE_NORMAL));
    for(int i=0;i<2;++i) {
      const auto t=SessionID::NewUnique();
      add_to(session,sessions::CreateSetTabWindowCommand(w,t));
      add_to(session,sessions::CreateSetTabIndexInWindowCommand(t,i));
      sessions::SerializedNavigationEntry nav;nav.set_index(0);
      nav.set_virtual_url(GURL(i?"https://example.org/second":"https://example.org/first"));
      add_to(session,sessions::CreateUpdateTabNavigationCommand(t,nav));
      add_to(session,sessions::CreateSetSelectedNavigationIndexCommand(t,0));
    }
    std::string damaged=session;
    // A navigation (6) with a payload of its own, between the good ones.
    add_to(damaged,std::make_unique<sessions::SessionCommand>(6,3));
    add_to(damaged,std::make_unique<sessions::SessionCommand>(255,0));
    const auto kept=crescent::DecodeChromiumSession(damaged);
    const auto* windows=kept.FindList("windows");
    check(windows && windows->size()==1 && windows->front().GetDict().FindList("tabs")->size()==2 &&
          kept.FindInt("skipped_commands")==1,"One unreadable command cost other commands");
    // Only unreadable navigations: nothing to show is damage, not an empty session.
    std::string broken("SNSS\3\0\0\0",8);
    add_to(broken,sessions::CreateSetWindowTypeCommand(w,sessions::SessionWindow::TYPE_NORMAL));
    add_to(broken,std::make_unique<sessions::SessionCommand>(6,3));
    add_to(broken,std::make_unique<sessions::SessionCommand>(255,0));
    const auto unreadable=crescent::DecodeChromiumSession(broken);
    const auto* error=unreadable.FindString("error");
    check(error && *error=="unsupported-or-corrupt-session-replay","Unreadable session reported as empty");
  }
  // Vivaldi's and Opera's trash, and Opera's custom roots; extension records
  // that aren't the person's.
  {
    auto snapshot=base::JSONReader::Read(R"json({"browser":"Opera","profiles":[{"key":"Default",
      "bookmarks":{"roots":{
        "bookmark_bar":{"type":"folder","name":"Bar","children":[{"type":"url","name":"Bar page","url":"https://example.org/bar"}]},
        "trash":{"type":"folder","name":"Trash","children":[{"type":"url","name":"Deleted","url":"https://example.org/deleted"}]},
        "custom_root":{
          "speedDial":{"type":"folder","name":"Speed Dials","children":[{"type":"url","name":"Dial","url":"https://example.org/dial"}]},
          "pinboard":{"type":"folder","name":"Pinboard","children":[]},
          "trash":{"type":"folder","name":"Trash","children":[{"type":"url","name":"Deleted too","url":"https://example.org/gone"}]}}}},
      "secure_preferences":{"extensions":{
        "opsettings":{
          "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa":{"location":1,"from_webstore":true,"disable_reasons":[],"manifest":{"name":"Chosen","manifest_version":3}},
          "bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb":{"location":1,"from_webstore":true,"was_installed_by_default":true,"manifest":{"name":"Vendor's own","manifest_version":3}}},
        "settings":{"cccccccccccccccccccccccccccccccc":{"disable_reasons":[8192]}}}}}]})json",
        base::JSON_PARSE_RFC);
    CHECK(snapshot && snapshot->is_dict());
    const auto result=crescent::NormalizeBrowserImport(snapshot->GetDict(),"fixture-instance");
    const auto names=titles(result);
    check(result.error.empty() && names.contains("Bar page") && names.contains("Speed Dials") && names.contains("Dial"),
          "Lost Opera's Speed Dials");
    check(!names.contains("Deleted") && !names.contains("Deleted too") && !names.contains("Pinboard"),
          "Imported deleted bookmarks or an empty Opera root");
    check(reasons(result).count("trash-not-imported")==2,"Skipped trash not reported");
    const auto* extensions=result.document.FindList("profiles")->front().GetDict().FindList("extensions");
    check(extensions && extensions->size()==1 && *extensions->front().GetDict().FindString("name")=="Chosen",
          "Listed extensions the person didn't install, or missed Opera's");
  }
  // The source browser's blocklist verdict leaves an extension off, from any of Chromium's three records and either
  // preferences file, with or without a disable reason; a later verdict reaches one still waiting on a re-import.
  {
    auto source=[](const char* verdict_on_a) {
      auto record=[](const std::string& name,const std::string& verdict) {
        return "{\"location\":1,\"from_webstore\":true,\"disable_reasons\":[],\"manifest\":{\"name\":\""+name+
               "\",\"manifest_version\":3}"+verdict+"}";
      };
      const std::string text="{\"browser\":\"Chrome\",\"profiles\":[{\"key\":\"Default\",\"secure_preferences\":{\"extensions\":{\"settings\":{"
          "\"aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa\":"+record("Clean",verdict_on_a)+","
          "\"bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb\":"+record("Listed",",\"blacklist_state\":1")+","
          "\"cccccccccccccccccccccccccccccccc\":"+record("Omaha",",\"omaha_blocklist_state\":4")+","
          "\"dddddddddddddddddddddddddddddddd\":"+record("Telemetry",",\"extension_telemetry_service_blocklist_state\":1")+","
          "\"eeeeeeeeeeeeeeeeeeeeeeeeeeeeeeee\":"+record("Unreadable",",\"blacklist_state\":\"malware\"")+","
          "\"ffffffffffffffffffffffffffffffff\":"+record("Split","")+"}}},"
          "\"preferences\":{\"extensions\":{\"settings\":{\"ffffffffffffffffffffffffffffffff\":{\"blacklist_state\":3}}}}}]}";
      auto snapshot=base::JSONReader::Read(text,base::JSON_PARSE_RFC);
      CHECK(snapshot && snapshot->is_dict());
      return crescent::NormalizeBrowserImport(snapshot->GetDict(),"fixture-instance");
    };
    auto off=[](const base::DictValue& library) {
      std::set<std::string> names;
      for(const auto& e:*library.FindList("extensions")) if(e.GetDict().FindBool("disabled").value_or(false)) names.insert(*e.GetDict().FindString("name"));
      return names;
    };
    const auto first=source(",\"blacklist_state\":0,\"omaha_blocklist_state\":0");
    const auto later=source(",\"omaha_blocklist_state\":1");
    check(first.error.empty() && later.error.empty(),"blocklist fixture");
    if(first.error.empty() && later.error.empty()) {
      const auto& library=first.document.FindList("profiles")->front().GetDict();
      check(off(library)==std::set<std::string>{"Listed","Omaha","Telemetry","Unreadable","Split"},
            "A blocklisted extension could be enabled after install");
      size_t added=0;
      const auto merged=crescent::MergeImportedLibrary(library,later.document.FindList("profiles")->front().GetDict(),&added);
      check(!merged.empty() && off(merged).contains("Clean"),"A later blocklist verdict was dropped on re-import");
    }
  }
  // An open tab the session saved without a title (Chromium records a title
  // only when it rewrites the file) takes a same-address bookmark's name.
  {
    auto snapshot=base::JSONReader::Read(R"json({"browser":"Chrome","profiles":[{"key":"Default",
      "bookmarks":{"roots":{"bookmark_bar":{"type":"folder","name":"Bar","children":[
        {"type":"url","name":"Mail — Inbox","url":"https://example.org/mail"}]}}},
      "chromium_session":{"windows":[{"id":"1","tabs":[
        {"id":"7","url":"https://example.org/mail","title":"","pinned":false},
        {"id":"8","url":"https://example.org/other","title":"","pinned":false},
        {"id":"9","url":"https://example.org/titled","title":"Its own title","pinned":false}]}]}}]})json",
        base::JSON_PARSE_RFC);
    CHECK(snapshot && snapshot->is_dict());
    std::map<std::string,std::string> by_url;
    const auto result=crescent::NormalizeBrowserImport(snapshot->GetDict(),"fixture-instance");
    for(const auto& n:*result.document.FindList("profiles")->front().GetDict().FindList("nodes"))
      if(n.GetDict().FindString("source_key")->starts_with("session/") && n.GetDict().FindString("url"))
        by_url[*n.GetDict().FindString("url")]=*n.GetDict().FindString("title");
    check(by_url["https://example.org/mail"]=="Mail — Inbox" && by_url["https://example.org/other"]=="example.org" &&
          by_url["https://example.org/titled"]=="Its own title","Untitled open tab not named from its bookmark");
  }
  // An unnamed page is labelled by where it goes, and never by a sign-in in its address: a view-source: or blob: page with no host takes the address without its
  // user name and password, and text that is no address takes no label at all.
  {
    auto snapshot=base::JSONReader::Read(R"json({"browser":"Chrome","profiles":[{"key":"Default",
      "bookmarks":{"roots":{"bookmark_bar":{"type":"folder","name":"Bar","children":[
        {"type":"url","name":"","url":"view-source:https://user:secret@host.example/page"},
        {"type":"url","name":"","url":"blob:https://user:secret@host.example/0b5d3a4e-0000-4000-8000-000000000001"},
        {"type":"url","name":"","url":"https://user:secret@plain.example/x"},
        {"type":"url","name":"","url":"https://user:secret@[bad"}]}}}}]})json",
        base::JSON_PARSE_RFC);
    CHECK(snapshot && snapshot->is_dict());
    std::vector<std::string> labels;
    const auto result=crescent::NormalizeBrowserImport(snapshot->GetDict(),"fixture-instance");
    for(const auto& n:*result.document.FindList("profiles")->front().GetDict().FindList("nodes"))
      if(n.GetDict().FindString("source_key")->starts_with("bookmark/") && n.GetDict().FindString("url")) labels.push_back(*n.GetDict().FindString("title"));
    bool any_secret=false;
    for(const std::string& label:labels) any_secret|=label.find("secret")!=std::string::npos;
    check(labels.size()==4 && !any_secret,"No imported page's label holds a sign-in");
    check(std::ranges::find(labels,"view-source:https://host.example/page")!=labels.end() && std::ranges::find(labels,"plain.example")!=labels.end() &&
          std::ranges::find(labels,"Untitled")!=labels.end(),"Unnamed pages are labelled by host, or by the address without its sign-in, or Untitled");
  }
  return pass;
}

// Saved passwords (login_import.h): two "Login Data" files as Chrome keeps
// them, read like the importer does, parsed, deduplicated and decrypted.
bool CheckLoginImport() {
  crescent::SourceSafeStorage::AllowMockKeychainForTesting();
  bool pass=true;
  auto check=[&](bool b,const char* what){ if(!b) std::cerr<<what<<'\n'; pass&=b; };
  // As in CheckSourceVariants: the mock key, never the real Keychain.
  base::CommandLine::ForCurrentProcess()->AppendSwitch("use-mock-keychain");
  base::ScopedTempDir dir; CHECK(dir.CreateUniqueTempDir());
  const auto root=base::MakeAbsoluteFilePath(dir.GetPath()),profile=root.AppendASCII("Default");
  CHECK(base::CreateDirectory(profile));
  struct Row { const char* realm; const char* url; const char* user; std::string password; int scheme; int blocked;
               const char* federation; int64_t modified; };
  auto write=[&](const char* name,const std::vector<Row>& rows) {
    sql::EnsureSqliteInitialized(/*create_wrapper=*/false);
    sqlite3* db=nullptr;
    CHECK_EQ(sqlite3_open_v2(profile.AppendASCII(name).AsUTF8Unsafe().c_str(),&db,SQLITE_OPEN_READWRITE|SQLITE_OPEN_CREATE,nullptr),SQLITE_OK);
    CHECK_EQ(sqlite3_exec(db,"CREATE TABLE logins (origin_url VARCHAR NOT NULL, action_url VARCHAR, "
        "username_element VARCHAR, username_value VARCHAR, password_element VARCHAR, password_value BLOB, "
        "submit_element VARCHAR, signon_realm VARCHAR NOT NULL, date_created INTEGER NOT NULL, "
        "blacklisted_by_user INTEGER NOT NULL, scheme INTEGER NOT NULL, password_type INTEGER, times_used INTEGER, "
        "federation_url VARCHAR, date_last_used INTEGER NOT NULL DEFAULT 0, "
        "date_password_modified INTEGER NOT NULL DEFAULT 0)",nullptr,nullptr,nullptr),SQLITE_OK);
    for(const auto& row:rows) {
      sqlite3_stmt* insert=nullptr;
      CHECK_EQ(sqlite3_prepare_v2(db,"INSERT INTO logins (origin_url, action_url, username_element, username_value, "
          "password_element, password_value, signon_realm, date_created, blacklisted_by_user, scheme, times_used, "
          "federation_url, date_last_used, date_password_modified) VALUES (?,?,?,?,?,?,?,?,?,?,?,?,?,?)",
          -1,&insert,nullptr),SQLITE_OK);
      sqlite3_bind_text(insert,1,row.url,-1,SQLITE_TRANSIENT);
      sqlite3_bind_text(insert,2,row.url,-1,SQLITE_TRANSIENT);
      sqlite3_bind_text(insert,3,"email",-1,SQLITE_TRANSIENT);
      sqlite3_bind_text(insert,4,row.user,-1,SQLITE_TRANSIENT);
      sqlite3_bind_text(insert,5,"pass",-1,SQLITE_TRANSIENT);
      sqlite3_bind_blob(insert,6,row.password.data(),static_cast<int>(row.password.size()),SQLITE_TRANSIENT);
      sqlite3_bind_text(insert,7,row.realm,-1,SQLITE_TRANSIENT);
      sqlite3_bind_int64(insert,8,13400000000000000);
      sqlite3_bind_int(insert,9,row.blocked);
      sqlite3_bind_int(insert,10,row.scheme);
      sqlite3_bind_int(insert,11,3);
      sqlite3_bind_text(insert,12,row.federation,-1,SQLITE_TRANSIENT);
      sqlite3_bind_int64(insert,13,0);
      sqlite3_bind_int64(insert,14,row.modified);
      CHECK_EQ(sqlite3_step(insert),SQLITE_DONE);
      sqlite3_finalize(insert);
    }
    sqlite3_close(db);
  };
  write("Login Data",{
      {"https://example.org/","https://example.org/login","alice",MockEncrypt("old password","v10"),0,0,"",100},
      // Older Chromium kept a username on never-save sites; its store refuses one.
      {"https://blocked.example/","https://blocked.example/","someone","",0,1,"",0},
      {"https://example.net/","https://example.net/","bob",MockEncrypt("pässwörd ✓","v11"),0,0,"",0},
      {"https://garbled.example/","https://garbled.example/","eve","v10 not encrypted with the key",0,0,"",0},
      {"https://federated.example/","https://federated.example/","fed","",0,0,"https://accounts.example",0},
      // Android sign-ins are stored as HTML forms (scheme 0).
      {"android://hash@com.example/","android://hash@com.example/","app",MockEncrypt("app","v10"),0,0,"",0},
      {"https://basic.example/","https://basic.example/","carol",MockEncrypt("basic","v10"),9,0,"",0}});
  write("Login Data For Account",{
      {"https://example.org/","https://example.org/login","alice",MockEncrypt("new password","v10"),0,0,"",200}});
  const auto files=crescent::ReadSourceLoginData(root,"Chrome","Default");
  check(files.databases.size()==2 && !files.busy,"Did not read both Login Data files");
  std::vector<base::span<const uint8_t>> spans;
  for(const auto& file:files.databases) spans.emplace_back(base::as_byte_span(file));
  const auto logins=crescent::ReadLoginDatabases(spans);
  check(logins.size()==4,"Wrong logins read (federated, Android or unknown schemes kept, or duplicates)");
  for(const auto& login:logins)
    if(login.blocked_by_user) check(login.username_value.empty() && login.encrypted_password.empty(),
                                    "Never-save site kept a username the password store refuses");
  // What the browser accepts from the sandbox, checked again there.
  {
    crescent::ImportedLogin odd;
    odd.signon_realm="https://example.org/";odd.encrypted_password="v10x";odd.scheme=99;
    check(!crescent::KeepImportedLogin(odd),"Kept a login of a scheme Chromium doesn't have");
    odd.scheme=0;odd.blocked_by_user=true;odd.username_value="someone";
    check(crescent::KeepImportedLogin(odd) && odd.username_value.empty() && odd.encrypted_password.empty(),
          "Never-save site not cleaned");
    odd.blocked_by_user=false;odd.encrypted_password=std::string(crescent::kMaxEncryptedPasswordBytes+1,'x');
    check(!crescent::KeepImportedLogin(odd),"Kept an over-long password");
  }
  auto key=base::MakeRefCounted<crescent::SourceSafeStorage>("Chrome");
  const auto decrypted=crescent::DecryptLogins(logins,*key);
  std::map<std::string,std::u16string> passwords;
  bool blocked=false;
  for(const auto& item:decrypted.logins) {
    passwords[item.login.username_value]=item.password;
    blocked|=item.login.blocked_by_user && item.login.signon_realm=="https://blocked.example/";
  }
  check(passwords[std::string("alice")]==u"new password","Kept the older copy of a login");
  check(passwords[std::string("bob")]==u"pässwörd ✓","Lost a v11 password or its accents");
  check(blocked && decrypted.unreadable==1 && !decrypted.locked && decrypted.logins.size()==3,
        "Never-save site lost, or an undecryptable password not counted");
  auto none=base::MakeRefCounted<crescent::SourceSafeStorage>("");
  const auto refused=crescent::DecryptLogins(logins,*none);
  // Never-save sites need no key; nothing is counted as unreadable either.
  check(refused.locked && refused.unreadable==0 && refused.logins.size()==1 &&
        refused.logins.front().login.blocked_by_user,"Passwords imported without the source's key, or never-save sites lost");
  check(crescent::ReadSourceLoginData(root,"Firefox","Default").databases.empty(),"Read Login Data for a browser without it");
  // A browser in the middle of saving a password: its file is left out, and said.
  CHECK(base::WriteFile(profile.AppendASCII("Login Data-journal"),"transaction in progress"));
  const auto busy=crescent::ReadSourceLoginData(root,"Chrome","Default");
  check(busy.busy && busy.databases.size()==1,"Read a Login Data file while it was being written");
  return pass;
}
#if BUILDFLAG(IS_WIN)
// One byte of a file, leaving its size and last write time as they were.
void ChangeByte(const base::FilePath& path,char to) {
  base::File::Info info;
  CHECK(base::GetFileInfo(path,&info));
  {
    base::File writer(path,base::File::FLAG_OPEN|base::File::FLAG_WRITE);
    CHECK(writer.IsValid());
    const std::string byte(1,to);
    CHECK(writer.WriteAndCheck(150,base::as_byte_span(byte)));
  }
  CHECK(base::TouchFile(path,info.last_accessed,info.last_modified));
}
// Windows (import_sources.h `windows`): where each source is looked for, and
// reading beside a browser that holds some of its files open. Made-up folders
// in a temporary directory only.
bool CheckWindowsImport() {
  bool pass=true;
  auto check=[&](bool b,std::string_view what){ if(!b) std::cerr<<"IMPORT_WINDOWS_FAIL "<<what<<'\n'; pass&=b; };
  // As in the product: no key can be had, even with the mock switch (only a
  // smoke's own call lets it count, in the checks after these).
  base::CommandLine::ForCurrentProcess()->AppendSwitch("use-mock-keychain");
  check(!crescent::SourceSafeStorage::CanRead(),"a PC took the mock keychain");
  for(const auto& s:crescent::kImportSources) check(!crescent::ImportOffersPasswords(s),"passwords offered on a PC");
  base::ScopedTempDir dir; CHECK(dir.CreateUniqueTempDir());
  const auto temp=base::MakeAbsoluteFilePath(dir.GetPath());
  crescent::ImportFolders folders;
  folders.local=temp.AppendASCII("Local");
  folders.roaming=temp.AppendASCII("Roaming");
  check(!crescent::SystemImportFolders().local.empty() && !crescent::SystemImportFolders().roaming.empty(),
        "no AppData folders");
  for(const auto& s:crescent::kImportSources) {
    const auto folder=crescent::UsualSourceFolder(s,folders);
    const auto words=crescent::UsualSourceFolderWords(s);
    if(s.file || s.windows.base==crescent::ImportWinBase::kNone) {
      check(folder.empty() && words.empty() && crescent::SourcePickerStart(s,folders).empty(),s.name);
      continue;
    }
    const bool local=s.windows.base==crescent::ImportWinBase::kLocal;
    check(words.starts_with(local?"%LOCALAPPDATA%\\":"%APPDATA%\\") && words.find('/')==std::string::npos,s.name);
    if(!s.windows.package.empty()) { check(folder.empty(),"a package that isn't installed"); continue; }
    check((local?folders.local:folders.roaming).IsParent(folder) && folder.value().find(L'/')==std::wstring::npos &&
          crescent::SourcePickerStart(s,folders)==folder,s.name);
  }
  auto write=[](const base::FilePath& path,std::string_view text) {
    CHECK(base::CreateDirectory(path.DirName()));
    CHECK(base::WriteFile(path,text));
  };
  auto usual=[&](const char* browser) { return crescent::UsualSourceFolder(*crescent::FindImportSource(browser),folders); };
  auto read=[](const base::FilePath& folder,const char* browser) {
    auto bytes=crescent::ReadBrowserImportSnapshot(folder,browser,nullptr);
    crescent::BrowserImportResult result;
    if(bytes.error.empty()) {
      auto source=crescent::DecodeBrowserImportSnapshotBytes(bytes.json);
      if(source && source->is_dict()) result=crescent::NormalizeBrowserImport(source->GetDict(),bytes.instance);
    }
    return std::make_pair(std::move(bytes),std::move(result));
  };
  // Every Profile's values of `key` in its `list`.
  auto values=[](const crescent::BrowserImportResult& result,const char* list,const char* key) {
    std::multiset<std::string> out;
    if(const auto* profiles=result.document.FindList("profiles"))
      for(const auto& p:*profiles)
        if(const auto* entries=p.GetDict().FindList(list))
          for(const auto& entry:*entries)
            if(const auto* value=entry.GetDict().FindString(key)) out.insert(*value);
    return out;
  };
  const std::string session("SNSS\3\0\0\0",8);
  // Addresses of files here and on a share stay as they were written.
  const std::string bookmarks=R"({"version":1,"roots":{"bookmark_bar":{"type":"folder","name":"Bar","children":[
      {"type":"url","name":"Drive","url":"file:///C:/Users/made-up/notes%20a.pdf"},
      {"type":"url","name":"Share","url":"file://server/share/b.txt"},
      {"type":"url","name":"Web","url":"https://example.org/"}]}}})";
  const std::multiset<std::string> urls={"file:///C:/Users/made-up/notes%20a.pdf","file://server/share/b.txt",
                                         "https://example.org/"};

  // The Chromium family.
  const auto chrome=usual("Chrome"),profile=chrome.AppendASCII("Default");
  const auto session_file=profile.AppendASCII("Sessions").AppendASCII("Session_13400000000000000");
  // What a real one also holds, made up: none of it may reach the parser.
  write(chrome.AppendASCII("Local State"),R"({"os_crypt":{"encrypted_key":"secret-wrapped","app_bound_encrypted_key":"secret-bound"},
      "profile":{"info_cache":{"DEFAULT":{"name":"Made up","gaia_id":"secret-account"},"Gone":{"name":"Left over"},
          "Leftover":{"name":"Left over too"}}}})");
  // A folder a Profile left behind: no Preferences, so no Profile.
  write(chrome.AppendASCII("Leftover").AppendASCII("Bookmarks"),bookmarks);
  // Besides a plain record: one that is no object; one with objects where values
  // belong; and one whose second file takes its manifest and its verdict away.
  const std::string preferences=R"({"account_info":[{"token":"secret-token"}],"extensions":{"settings":{
      "abcdefghijklmnopabcdefghijklmnop":{"location":1,"state":1,"granted_permissions":{"api":["secret-grant"]},
          "manifest":{"name":"Made-up extension","manifest_version":3,"key":"secret-key"}},
      "ponmlkjihgfedcbaponmlkjihgfedcba":"secret-record",
      "cccccccccccccccccccccccccccccccc":{"location":{"a":"secret-location"},"disable_reasons":{"a":"secret-reasons"},"state":1,
          "manifest":{"name":{"a":"secret-name"},"manifest_version":3}},
      "eeeeeeeeeeeeeeeeeeeeeeeeeeeeeeee":{"location":1,"disable_reasons":["secret-reason"],"blacklist_state":"secret-verdict",
          "manifest":{"name":"Made-up replaced","manifest_version":3}}}}})";
  const std::string secure_preferences=R"({"protection":{"macs":"secret-mac"},"extensions":{"settings":{
      "dddddddddddddddddddddddddddddddd":{"location":1,"state":1,"manifest":{"name":"Made-up secured","manifest_version":3}},
      "eeeeeeeeeeeeeeeeeeeeeeeeeeeeeeee":{"manifest":"secret-manifest"}}}})";
  write(profile.AppendASCII("Preferences"),preferences);
  write(profile.AppendASCII("Secure Preferences"),secure_preferences);
  write(profile.AppendASCII("Bookmarks"),bookmarks);
  write(session_file,session);
  write(profile.AppendASCII("Favicons"),"made-up favicons");
  const auto whole=read(chrome,"Chrome");
  check(whole.first.error.empty() && !whole.first.source_running && values(whole.second,"nodes","url")==urls,
        "Chrome's data folder");
  check(whole.first.json.find("secret-")==std::string::npos,"a key or token handed on to the parser");
  const auto* made=whole.second.document.FindList("profiles");
  check(made && made->size()==1 && *made->front().GetDict().FindString("name")=="Made up",
        "a Profile's name by its folder in another casing, and none for a name without a folder");
  // A name that is no text gives way to the id; the manifest taken away leaves none.
  check(values(whole.second,"extensions","name")==
            std::multiset<std::string>{"Made-up extension",std::string(32,'c'),"Made-up secured"} &&
        values(whole.second,"issues","reason").contains("invalid-extension-record"),"extension records cut wrongly");
  // The cut files tell the parser what the whole ones do.
  auto uncut=crescent::DecodeBrowserImportSnapshotBytes(whole.first.json);
  CHECK(uncut && uncut->is_dict());
  auto& entire=uncut->GetDict().FindList("profiles")->front().GetDict();
  entire.Set("preferences",std::move(*base::JSONReader::Read(preferences,base::JSON_PARSE_RFC)));
  entire.Set("secure_preferences",std::move(*base::JSONReader::Read(secure_preferences,base::JSON_PARSE_RFC)));
  check(crescent::NormalizeBrowserImport(uncut->GetDict(),whole.first.instance).document==whole.second.document,
        "cut settings read otherwise than the whole ones");
  std::wstring shouted=chrome.value();
  for(auto& c:shouted) c=base::ToUpperASCII(c);
  check(read(base::FilePath(shouted),"Chrome").first.instance==whole.first.instance,"another casing made another source");
  const auto above=read(chrome.DirName(),"Chrome");
  check(above.first.error.empty() && above.first.instance==whole.first.instance &&
        values(above.second,"nodes","url")==urls,"User Data picked one level up");
  check(read(base::FilePath(chrome.value()+L"\\"),"Chrome").first.instance==whole.first.instance,
        "a trailing separator made another source");
  {
    // Someone renaming or deleting the folder right then: said, and nothing read.
    const base::win::ScopedHandle moving(::CreateFileW(chrome.value().c_str(),DELETE,
        FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,nullptr,OPEN_EXISTING,FILE_FLAG_BACKUP_SEMANTICS,nullptr));
    CHECK(moving.is_valid());
    const auto moved=crescent::ReadBrowserImportSnapshot(chrome,"Chrome",nullptr);
    check(moved.json.empty() && moved.error.find("that folder open")!=std::string::npos,"a folder being moved not said");
  }
  write(chrome.AppendASCII("lockfile"),"");
  {
    // As Chrome holds the session it is writing: nothing shared.
    base::File alone(session_file,base::File::FLAG_OPEN|base::File::FLAG_READ|base::File::FLAG_WRITE|
                                  base::File::FLAG_WIN_EXCLUSIVE_READ|base::File::FLAG_WIN_EXCLUSIVE_WRITE);
    CHECK(alone.IsValid());
    // Held to write and to delete, but shared: read like any other.
    base::File shared(profile.AppendASCII("Bookmarks"),base::File::FLAG_OPEN|base::File::FLAG_READ|
                                                        base::File::FLAG_WRITE|base::File::FLAG_CAN_DELETE_ON_CLOSE);
    CHECK(shared.IsValid());
    const auto running=read(chrome,"Chrome");
    const auto reasons=values(running.second,"issues","reason");
    check(running.first.error.empty() && running.first.source_running,"a running browser not said");
    check(reasons.contains("source-session-locked") && !reasons.contains("source-bookmarks-locked") &&
          values(running.second,"nodes","url")==urls,"a held session took the rest, or a shared file wasn't read");
    const auto* first=running.second.document.FindList("profiles");
    check(first && !first->empty() && crescent::ImportSourceHeldFiles(*first->front().GetDict().FindList("issues")),
          "held files not flagged");
  }
  {
    base::File held_bookmarks(profile.AppendASCII("Bookmarks"),base::File::FLAG_OPEN|base::File::FLAG_READ|
                                                                base::File::FLAG_WIN_EXCLUSIVE_READ);
    base::File held_preferences(profile.AppendASCII("Preferences"),base::File::FLAG_OPEN|base::File::FLAG_READ|
                                                                    base::File::FLAG_WIN_EXCLUSIVE_READ);
    CHECK(held_bookmarks.IsValid() && held_preferences.IsValid());
    const auto held=read(chrome,"Chrome");
    const auto reasons=values(held.second,"issues","reason");
    check(held.first.error.empty() && reasons.contains("source-bookmarks-locked") &&
          reasons.contains("source-settings-locked") && values(held.second,"nodes","url").empty(),
          "held bookmarks or settings not reported");
  }
  // A file this user may not read is not one the browser holds.
  CHECK(crescent::SetModeForTesting(profile.AppendASCII("Bookmarks"),0));
  const auto denied=read(chrome,"Chrome");
  check(denied.first.json.empty() && denied.first.error.find("Windows doesn't let Crescent read")!=std::string::npos &&
        denied.first.error.find("Quit")==std::string::npos,"a forbidden file called in use");
  CHECK(crescent::SetModeForTesting(profile.AppendASCII("Bookmarks"),0600));
  // Text that isn't JSON stops the import; JSON that isn't an object names nothing.
  write(chrome.AppendASCII("Local State"),R"({"os_crypt":)");
  const auto broken=read(chrome,"Chrome");
  check(broken.first.json.empty() && broken.first.error.find("Malformed source JSON")!=std::string::npos,"broken Local State");
  write(chrome.AppendASCII("Local State"),R"(["secret-list"])");
  const auto listed=read(chrome,"Chrome");
  check(listed.first.error.empty() && listed.first.json.find("secret-")==std::string::npos &&
        values(listed.second,"nodes","url")==urls,"a Local State that is no object");
  // A name no ASCII spells.
  const base::FilePath accented=chrome.Append(L"Profil \u00e9");
  write(accented.AppendASCII("Preferences"),"{}");
  write(accented.AppendASCII("Favicons"),"accented favicons");
  check(crescent::ReadSourceFavicons(chrome,"Chrome","Profil \xc3\xa9")=="accented favicons","a Profile folder's accents");
  // Only what really lies in the picked folder is opened.
  const auto picked=temp.AppendASCII("Picked"),outside=temp.AppendASCII("Outside");
  write(picked.AppendASCII("own"),"own");
  write(outside.AppendASCII("theirs"),"theirs");
  CHECK(crescent::MakeFolderLinkForTesting(outside,picked.AppendASCII("way out")));
  check(crescent::internal::SourceFileOpensForTesting(picked,picked.AppendASCII("own")),"a file of the folder refused");
  check(!crescent::internal::SourceFileOpensForTesting(picked,picked.AppendASCII("way out").AppendASCII("theirs")),
        "a file outside the folder, through a link, opened");
  check(!crescent::internal::SourceFileOpensForTesting(picked.AppendASCII("way out"),
            picked.AppendASCII("way out").AppendASCII("theirs")),"a link taken for the picked folder");
  // A database is copied while its browser shares it and isn't writing it.
  {
    base::File shared(profile.AppendASCII("Favicons"),base::File::FLAG_OPEN|base::File::FLAG_READ|base::File::FLAG_WRITE);
    CHECK(shared.IsValid());
    check(crescent::ReadSourceFavicons(chrome,"Chrome","Default")=="made-up favicons","Favicons beside a browser");
    // A folder below another, as readable as a Profile: only the check of the key refuses this.
    write(chrome.AppendASCII("Group").AppendASCII("Nested").AppendASCII("Favicons"),"nested favicons");
    check(crescent::ReadSourceFavicons(chrome,"Chrome","Group\\Nested").empty(),"a Profile key with a path in it");
    // What a write-ahead log holds is not in the database yet.
    write(profile.AppendASCII("Favicons-wal"),"log");
    check(crescent::ReadSourceFavicons(chrome,"Chrome","Default").empty(),"Favicons read beside a write-ahead log");
    write(profile.AppendASCII("Favicons-wal"),"");
    check(crescent::ReadSourceFavicons(chrome,"Chrome","Default")=="made-up favicons","an empty write-ahead log");
    base::File journal(profile.AppendASCII("Favicons-journal"),base::File::FLAG_CREATE_ALWAYS|base::File::FLAG_WRITE);
    CHECK(journal.IsValid());
    CHECK(journal.WriteAtCurrentPosAndCheck(base::as_byte_span(std::string_view("transaction"))));
    check(crescent::ReadSourceFavicons(chrome,"Chrome","Default").empty(),"Favicons read while being written");
  }

  // A write between the two reads of a copy, which leaves size and time alone:
  // only the reads tell. Once settled, the copy is taken.
  const auto busy=chrome.AppendASCII("Profile 2").AppendASCII("Favicons");
  write(busy,std::string(200,'a'));
  crescent::internal::SetBetweenDatabaseReadsForTesting([](const base::FilePath& path) {
    static char next='b';
    ChangeByte(path,next++);
  });
  check(crescent::ReadSourceFavicons(chrome,"Chrome","Profile 2").empty(),"two different reads taken for a copy");
  crescent::internal::SetBetweenDatabaseReadsForTesting([](const base::FilePath& path) { ChangeByte(path,'z'); });
  const auto settled=crescent::ReadSourceFavicons(chrome,"Chrome","Profile 2");
  check(settled.size()==200 && settled[150]=='z',"a database that settled not copied");
  crescent::internal::SetBetweenDatabaseReadsForTesting(nullptr);

  // Opera: under %APPDATA%, with its only Profile in the data folder itself.
  const auto opera=usual("Opera");
  write(opera.AppendASCII("Local State"),"{}");
  write(opera.AppendASCII("Preferences"),"{}");
  write(opera.AppendASCII("Bookmarks"),bookmarks);
  const auto opera_read=read(opera,"Opera");
  check(opera_read.first.error.empty() && values(opera_read.second,"nodes","url")==urls,"Opera's data folder");

  // What a PC's browser keeps encrypted stays unread, and said; no password file is opened.
  const auto edge=usual("Microsoft Edge");
  write(edge.AppendASCII("Local State"),"{}");
  write(edge.AppendASCII("Default").AppendASCII("Preferences"),"{}");
  write(edge.AppendASCII("Default").AppendASCII("EncryptedBookmarks2"),"v20 made up");
  write(edge.AppendASCII("Default").AppendASCII("Sessions_Encrypted").AppendASCII("Session_13400000000000000"),"made up");
  write(edge.AppendASCII("Default").AppendASCII("Login Data"),"made up");
  check(!crescent::SourceNeedsKey(edge,"Microsoft Edge"),"a key asked for on a PC");
  const auto sealed=read(edge,"Microsoft Edge");
  const auto sealed_reasons=values(sealed.second,"issues","reason");
  check(sealed.first.error.empty() && sealed_reasons.contains("encrypted-bookmarks-locked") &&
        sealed_reasons.contains("encrypted-session-locked"),"encrypted files not reported");
  check(crescent::ReadSourceLoginData(edge,"Microsoft Edge","Default").databases.empty(),"Login Data read on a PC");

  // Arc: a packaged app, found by the start of its package's name.
  const auto* arc=crescent::FindImportSource("Arc");
  const auto packages=folders.local.AppendASCII("Packages");
  const auto arc_folder=packages.AppendASCII("TheBrowserCompany.Arc_madeup0000000").AppendASCII("LocalCache")
      .AppendASCII("Local").AppendASCII("Arc");
  write(arc_folder.AppendASCII("StorableSidebar.json"),"{}");
  write(arc_folder.AppendASCII("User Data").AppendASCII("Default").AppendASCII("Preferences"),"{}");
  // One whose name begins the same way but holds no sidebar is passed over.
  CHECK(base::CreateDirectory(packages.AppendASCII("TheBrowserCompany.Arc_empty")));
  check(crescent::UsualSourceFolder(*arc,folders)==arc_folder,"Arc's package folder");
  check(crescent::SourcePickerStart(*arc,folders)==packages,"Arc's picker start");
  const auto arc_read=read(arc_folder,"Arc");
  check(arc_read.first.error.empty() && arc_read.first.json.find("\"arc\":{}")!=std::string::npos &&
        arc_read.first.json.find("\"key\":\"Default\"")!=std::string::npos,"Arc's folder not read");
  write(arc_folder.AppendASCII("User Data").AppendASCII("Default").AppendASCII("Bookmarks"),bookmarks);
  {
    base::File held(arc_folder.AppendASCII("StorableSidebar.json"),base::File::FLAG_OPEN|base::File::FLAG_READ|
                                                                    base::File::FLAG_WIN_EXCLUSIVE_READ);
    CHECK(held.IsValid());
    const auto without=read(arc_folder,"Arc");
    const auto reasons=values(without.second,"issues","reason");
    check(without.first.error.empty() && reasons.contains("source-sidebar-locked") && !reasons.contains("missing-arc-sidebar") &&
          values(without.second,"nodes","url")==urls,"a held sidebar took the rest, or wasn't said");
    const auto* left=without.second.document.FindList("profiles");
    check(left && !left->empty() && crescent::ImportSourceHeldFiles(*left->front().GetDict().FindList("issues")),
          "a held sidebar not flagged");
  }

  // Firefox and Zen: under %APPDATA%. profiles.ini only marks the folder; the Profiles are the folders under Profiles.
  std::string compressed("mozLz40\0",8);
  compressed.append("\2\0\0\0",4);
  compressed.push_back(0x20);
  compressed+="{}";
  for(const char* name:{"Firefox","Zen"}) {
    const auto data=usual(name),gecko=data.AppendASCII("Profiles").AppendASCII("made.default");
    write(data.AppendASCII("profiles.ini"),
          "[Profile0]\r\nName=default\r\nIsRelative=1\r\nPath=Profiles\\made.default\r\n");
    write(gecko.AppendASCII("prefs.js"),"");
    write(gecko.AppendASCII("sessionstore.jsonlz4"),compressed);
    const auto closed=read(data,name);
    check(closed.first.error.empty() && !closed.first.source_running &&
          closed.first.json.find("\"key\":\"made.default\"")!=std::string::npos &&
          closed.first.json.find("gecko_session_bytes")!=std::string::npos,name);
    // Firefox holds parent.lock in the Profile while it runs.
    write(gecko.AppendASCII("parent.lock"),"");
    check(read(data,name).first.source_running,name);
  }

  // The wrong folder names the right one.
  const auto wrong=crescent::ReadBrowserImportSnapshot(folders.roaming,"Brave",nullptr);
  check(wrong.error.find("%LOCALAPPDATA%\\BraveSoftware\\Brave-Browser\\User Data")!=std::string::npos,"Brave's folder");
  const auto unknown=crescent::ReadBrowserImportSnapshot(folders.roaming,"Comet",nullptr);
  check(unknown.error.find("Local State")!=std::string::npos && unknown.error.find("Application Support")==std::string::npos,
        "a macOS folder named on a PC");
  if(pass) std::cout<<"IMPORT_WINDOWS_PASS\n";
  return pass;
}
#endif
// Page icons as the source keeps them (ReadSourcePageIcons): Arc's picture for each sidebar item, by the item's id; and the addresses icons are asked from and stored under.
bool CheckSourcePageIcons() {
  bool pass=true;
  auto check=[&](bool ok,const char* what){ if(!ok){std::cerr<<"IMPORT_PAGE_ICONS_FAIL "<<what<<'\n';pass=false;} return ok; };
  base::ScopedTempDir temp;
  CHECK(temp.CreateUniqueTempDir());
  const auto root=base::MakeAbsoluteFilePath(temp.GetPath()).AppendASCII("Arc");
  const auto cache=root.AppendASCII("SidebarItemsFaviconCache");
  CHECK(base::CreateDirectory(cache));
  // The MD5 of "abc" and of "" (RFC 1321), and of "item-2".
  CHECK(base::WriteFile(cache.AppendASCII("900150983cd24fb0d6963f7d28e17f72"),"first picture"));
  CHECK(base::WriteFile(cache.AppendASCII("d41d8cd98f00b204e9800998ecf8427e"),"nobody's"));
  CHECK(base::WriteFile(root.AppendASCII("elsewhere"),"outside"));
  if(crescent::SymbolicLinksAllowedForTesting("a linked page picture is not read"))
    CHECK(crescent::MakeSymbolicLinkForTesting(root.AppendASCII("elsewhere"),cache.AppendASCII("f96b697d7cb7938d525a2f31aaf161d0")));  // md5("message digest")
  CHECK(base::WriteFile(cache.AppendASCII("c3fcd3d76192e4007dfb496cca67e13b"),std::string(300*1024,'x')));                 // md5("abcdefghijklmnopqrstuvwxyz")
  const auto icons=crescent::ReadSourcePageIcons(root,"Arc","Default",{{"abc","https://one.example/"},{"","https://two.example/"},
      {"message digest","https://three.example/"},{"abcdefghijklmnopqrstuvwxyz","https://four.example/"},{"missing","https://five.example/"},{"abc","https://six.example/"}});
  check(icons.pictures.size()==1 && icons.pictures.begin()->second=="first picture","one picture, read once, for two pages");
  check(icons.picture_of.size()==2 && icons.picture_of.contains("https://one.example/") && icons.picture_of.contains("https://six.example/"),
        "only the items with a picture: not a linked file, one too large or an item with no id");
  check(icons.database.empty(),"no Favicons file here");
  check(crescent::ReadSourcePageIcons(root,"Chrome","Default",{{"abc","https://one.example/"}}).pictures.empty(),"only Arc keeps such pictures");
  const auto site=[](const char* url) { return crescent::SiteIconAddress(GURL(url)); };
  check(crescent::MayFollowIconRedirect(GURL("https://www.site.com/static/icon.png?v=2")) && !crescent::MayFollowIconRedirect(GURL("http://www.site.com/favicon.ico")) &&
        !crescent::MayFollowIconRedirect(GURL("https://127.0.0.1/favicon.ico")) && !crescent::MayFollowIconRedirect(GURL("https://router.lan/favicon.ico")) &&
        !crescent::MayFollowIconRedirect(GURL("https://www.site.com:8443/favicon.ico")),"a site's redirect leads to a public https address or is not followed");
  check(site("https://www.example.com/a/b?c#d")=="https://www.example.com/favicon.ico","a public site");
  for(const char* refused:{"http://www.example.com/","https://user:secret@www.example.com/","https://www.example.com:8443/","https://192.168.1.4/","https://[::1]/","https://router/",
                           "https://nas.local/","https://box.home.arpa/","https://hub.tail1234.ts.net/","file:///etc/hosts","chrome://settings/",""})
    check(site(refused).empty(),refused);
  check(crescent::PictureIconAddress(GURL("https://docs.example.com/d/1"),"0123456789abcdef0123")=="https://docs.example.com/favicon.ico#0123456789abcdef","a picture's address");
  if(pass) std::cout<<"IMPORT_PAGE_ICONS_PASS\n";
  return pass;
}
// An imported split view is one row, in the folder it came from (owner decision 2026-12-12): not a group of pages in the Imported pages list
// while its folder waits to be opened, and one row (every page, whatever the layout) where it does show there.
bool CheckSplitRows() {
  bool pass=true;
  auto check=[&](bool ok,const char* what){ if(!ok){std::cerr<<"IMPORT_SPLIT_ROWS_FAIL "<<what<<'\n';pass=false;} return ok; };
  auto id=[](int n){ return base::StringPrintf("30000000-0000-4000-8000-%012d",n); };
  const std::string space=id(1);
  base::DictValue library;
  library.Set("version",1);
  base::ListValue spaces;
  base::DictValue record;record.Set("id",space);record.Set("name","Rows");spaces.Append(std::move(record));
  library.Set("spaces",std::move(spaces));
  base::ListValue nodes;
  auto add=[&](int n,const std::string& parent,const char* kind,const char* category,bool openable=true,const char* url=nullptr) {
    base::DictValue d;
    d.Set("id",id(n));d.Set("source_key","k"+base::NumberToString(n));d.Set("parent_id",parent);d.Set("space_id",space);
    d.Set("kind",kind);d.Set("category",category);d.Set("title","Item "+base::NumberToString(n));
    if(std::string(kind)=="tab") {d.Set("url",url?std::string(url):"https://example.com/"+base::NumberToString(n));d.Set("openable",openable);}
    nodes.Append(std::move(d));
  };
  add(2,"","folder","saved");                                  // a folder that is native now (marked below)
  add(3,id(2),"split","saved");add(4,id(3),"tab","saved");add(5,id(3),"tab","saved");  // its pinned split view
  add(6,"","split","today");add(7,id(6),"tab","today");add(8,id(6),"tab","today");     // a Today split view, never a pin
  add(9,"","split","today");add(10,id(9),"tab","today");add(11,id(9),"tab","today");add(12,id(9),"tab","today");add(13,id(9),"tab","today",false);
  add(14,"","split","today");add(15,id(14),"tab","today");                              // one page: not a split view
  // Splits from before the import left iPhone app files out: one of three pages, one of two, and both of two are such a file.
  const char* kPhoneFile="file:///private/var/mobile/Containers/Data/Application/A/Documents/a.pdf";
  add(20,"","split","today");add(21,id(20),"tab","today",false,kPhoneFile);add(22,id(20),"tab","today");add(23,id(20),"tab","today");
  add(24,"","split","today");add(25,id(24),"tab","today",false,kPhoneFile);add(26,id(24),"tab","today");
  add(27,"","split","today");add(28,id(27),"tab","today",false,kPhoneFile);add(29,id(27),"tab","today",false,"file:///var/mobile/Containers/b.pdf");
  // A three-pane vertical Arc split whose first page is an iPhone file: weights 1:1:3 and the focus on the third pane, by the source's item keys.
  add(40,"","split","today");add(41,id(40),"tab","today",false,kPhoneFile);add(42,id(40),"tab","today");add(43,id(40),"tab","today");
  {
    const std::array<const char*,3> keys={"item-a","item-b","item-c"};
    for(int i=0;i<3;++i) nodes[nodes.size()-3+i].GetDict().Set("source_key",keys[i]);
    base::DictValue layout;
    layout.Set("layoutOrientation","vertical");layout.Set("focusItemID","item-c");
    base::ListValue factors;
    factors.Append("item-a");factors.Append(1.0);factors.Append("item-b");factors.Append(1.0);factors.Append("item-c");factors.Append(3.0);
    layout.Set("itemWidthFactors",std::move(factors));
    nodes[nodes.size()-4].GetDict().Set("layout",std::move(layout));
    base::ListValue source_children;
    for(const char* key:keys) source_children.Append(key);
    nodes[nodes.size()-4].GetDict().Set("source_children",std::move(source_children));
  }
  // The same with the iPhone file in the middle and the focus on it: no pane to focus, so the first page left.
  add(44,"","split","today");add(45,id(44),"tab","today");add(46,id(44),"tab","today",false,kPhoneFile);add(47,id(44),"tab","today");
  {
    const std::array<const char*,3> keys={"mid-a","mid-b","mid-c"};
    for(int i=0;i<3;++i) nodes[nodes.size()-3+i].GetDict().Set("source_key",keys[i]);
    base::DictValue layout;
    layout.Set("layoutOrientation","horizontal");layout.Set("focusItemID","mid-b");
    base::ListValue factors;
    factors.Append("mid-a");factors.Append(2.0);factors.Append("mid-b");factors.Append(1.0);factors.Append("mid-c");factors.Append(2.0);
    layout.Set("itemWidthFactors",std::move(factors));
    nodes[nodes.size()-4].GetDict().Set("layout",std::move(layout));
    base::ListValue source_children;
    for(const char* key:keys) source_children.Append(key);
    nodes[nodes.size()-4].GetDict().Set("source_children",std::move(source_children));
  }
  library.Set("nodes",std::move(nodes));
  if(!check(crescent::IsValidImportedLibrary(library),"fixture is valid")) return false;
  auto native=library.Clone();
  crescent::MarkImportedMaterialized(native,{id(2)});
  const auto ids=[&](const crescent::ImportedCatalogPage& page) {
    std::set<std::string> out;
    for(const auto& row:page.rows) out.insert(*(*native.FindList("nodes"))[row.node_index].GetDict().FindString("id"));
    return out;
  };
  const auto listed=ids(crescent::BuildImportedCatalogPage(native,space,0));
  // The pinned split view in the native folder waits there with its pages; it is not listed beside the folder.
  check(!listed.contains(id(3)) && !listed.contains(id(4)) && !listed.contains(id(5)),"a pinned split in a native folder is not listed");
  // What was open in the source is never a row of that list: it becomes tabs of Today (below), so a Space has no second place for pages.
  check(!listed.contains(id(6)) && !listed.contains(id(7)) && !listed.contains(id(9)) && !listed.contains(id(15)) && !listed.contains(id(21)),"no page of Today that opens is listed");
  check(listed.contains(id(13)),"a site's page that must not open here (it was in a container) keeps a greyed row, also out of a split view");
  {
    const auto tabs=crescent::PendingImportedToday(library,{});
    std::vector<std::string> made;
    for(const auto& tab:tabs) {made.push_back(tab.id);check(tab.today && !tab.favorite && tab.folder_id.empty() && tab.space_id==space && !tab.url.empty(),"a Today tab");}
    check(made==std::vector<std::string>({id(7),id(8),id(10),id(11),id(12),id(15),id(22),id(23),id(26),id(42),id(43),id(45),id(47)}),"every page that opens, in the source's order");
    check(crescent::PendingImportedToday(library,{id(7)}).size()==tabs.size()-1,"one that is a tab already is not made again");
    check(crescent::ImportedTodayWaiting(library,space) && !crescent::ImportedTodayWaiting(library,id(99)),"they wait for their Space");
    auto made_now=library.Clone();
    crescent::MarkImportedMaterialized(made_now,std::set<std::string>(made.begin(),made.end()));
    check(!crescent::ImportedTodayWaiting(made_now,space) && crescent::PendingImportedToday(made_now,{}).empty(),"made once: closing the tab does not bring it back");
    const auto splits=crescent::ImportedTodaySplits(library);
    check(splits.contains(id(6)) && splits.contains(id(9)) && splits.contains(id(20)) && splits.contains(id(40)) && !splits.contains(id(3)) && !splits.contains(id(14)) && !splits.contains(id(24)),
          "the Today split views, not the pinned one or one with a single page");
  }
  // The same split view when its folder is not native: it is not hidden.
  const auto unopened=ids(crescent::BuildImportedCatalogPage(library,space,0));
  check(unopened.contains(id(2)),"the folder is listed while it is not native");
  // What the row shows and opens: every page, with its layout.
  const auto pair=crescent::ImportedSplitPagesOf(library,id(3));
  check(pair && pair->tabs==std::vector<std::string>({id(4),id(5)}) && pair->openable==std::vector<bool>({true,true}) && !pair->stacked && pair->ratio==0.5,"a pair's pages and default layout");
  const auto four=crescent::ImportedSplitPagesOf(library,id(9));
  check(four && four->tabs.size()==4 && four->openable==std::vector<bool>({true,true,true,false}) && four->focused==id(10),"four pages, the last with no usable address");
  check(!crescent::ImportedSplitPagesOf(library,id(14)),"one page is no split view");
  check(!crescent::ImportedSplitPagesOf(library,id(2)) && !crescent::ImportedSplitPagesOf(library,"missing"),"a folder, an unknown id");
  {
    // Another device's local file is no pane of a split row, and does not count towards its two pages.
    const auto mixed=crescent::ImportedSplitPagesOf(library,id(20));
    check(mixed && mixed->tabs==std::vector<std::string>({id(22),id(23)}) && mixed->openable==std::vector<bool>({true,true}),"a split row leaves out the iPhone file");
    const auto three=crescent::ImportedSplitPagesOf(library,id(40));
    check(three && three->tabs==std::vector<std::string>({id(42),id(43)}) && three->stacked && std::abs(three->ratio-0.25)<1e-9 && three->focused==id(43),
          "the layout of the two pages left keeps their weights (1:3) and focus");
    const auto middle=crescent::ImportedSplitPagesOf(library,id(44));
    check(middle && middle->tabs==std::vector<std::string>({id(45),id(47)}) && !middle->stacked && std::abs(middle->ratio-0.5)<1e-9 && middle->focused==id(45),
          "a focus on the page left out falls to the first page left");
    check(!crescent::ImportedSplitPagesOf(library,id(24)) && !crescent::ImportedSplitPagesOf(library,id(27)),"a split left with one page or none is no row");
    const auto rows=crescent::ImportedSplitRows(library);
    check(rows.contains(id(20)) && !rows.contains(id(24)) && !rows.contains(id(27)),"the rows of all splits agree");
    // The list: the iPhone files are not rows, the split of two good pages is one row, an all-filtered split shows nothing.
    std::set<std::string> shown;
    {
      const auto page=crescent::BuildImportedCatalogPage(library,space,0);
      for(const auto& row:page.rows) shown.insert(*(*library.FindList("nodes"))[row.node_index].GetDict().FindString("id"));
    }
    check(!shown.contains(id(20)) && !shown.contains(id(21)) && !shown.contains(id(25)) && !shown.contains(id(28)),"the list hides the iPhone files and what is Today's");
  }
  if(pass) std::cout<<"IMPORT_SPLIT_ROWS_PASS\n";
  return pass;
}
// A pinned split of three or four pages keeps its first two pages as a native split and the others are ordinary pins beside it, in the same folder (owner 2026-12-13);
// a split with fewer than two openable pages is a folder of what opens. Also: the materializer's check before each queued batch, and Delete Space's Move of the records
// (a Today split view keeps its layout in the receiving Space; a record already retired under a folder that moves goes with it).
bool CheckSplitFirstTwo() {
  bool pass=true;
  auto check=[&](bool ok,const char* what){ if(!ok){std::cerr<<"IMPORT_SPLIT_FIRST_TWO_FAIL "<<what<<'\n';pass=false;} return ok; };
  auto id=[](int n){ return base::StringPrintf("40000000-0000-4000-8000-%012d",n); };
  const std::string s1=id(1),s2=id(2);
  base::DictValue library;
  library.Set("version",1);
  base::ListValue spaces;
  for(const auto& [space,name]:{std::pair(s1,"One"),std::pair(s2,"Two")}) {
    base::DictValue record;record.Set("id",space);record.Set("name",name);spaces.Append(std::move(record));
  }
  library.Set("spaces",std::move(spaces));
  base::ListValue nodes;
  auto add=[&](int n,const std::string& parent,const char* kind,const char* category,bool openable=true,const std::string& space="") {
    base::DictValue d;
    d.Set("id",id(n));d.Set("source_key","k"+base::NumberToString(n));d.Set("parent_id",parent);d.Set("space_id",space.empty()?s1:space);
    d.Set("kind",kind);d.Set("category",category);d.Set("title","Item "+base::NumberToString(n));
    if(std::string(kind)=="tab") {d.Set("url","https://example.com/"+base::NumberToString(n));d.Set("openable",openable);}
    nodes.Append(std::move(d));
  };
  add(10,"","folder","saved");                                                         // a folder
  add(11,id(10),"split","saved");add(12,id(11),"tab","saved");add(13,id(11),"tab","saved");  // its pinned pair: a native split
  add(14,id(10),"split","saved");add(15,id(14),"tab","saved");add(16,id(14),"tab","saved");add(17,id(14),"tab","saved");  // three pages
  add(18,"","split","saved");add(19,id(18),"tab","saved");add(20,id(18),"tab","saved",false);        // a pair with a page that cannot open
  add(21,id(10),"tab","saved");                                                       // a plain pin in the folder
  add(30,"","split","today");add(31,id(30),"tab","today");add(32,id(30),"tab","today");  // a Today split view
  add(33,"","tab","today");                                                           // a Today page
  add(34,"","folder","today");add(35,id(34),"tab","today");add(36,id(34),"tab","today");  // a Today folder; one of its pages is removed below
  add(40,"","tab","saved",true,s2);                                                   // a pin of the other Space
  library.Set("nodes",std::move(nodes));
  if(!check(crescent::IsValidImportedLibrary(library),"fixture is valid")) return false;
  // The pair stays a native split view; the split of three keeps its first two as one and its third is a pin beside them; the pair with a closed page is a folder of what opens.
  const auto organization=crescent::BuildImportedOrganization(library);
  check(organization.pinned_splits==std::vector<std::string>({id(11),id(14)}),"the pair and the first two of the three are native splits");
  const auto pinned=crescent::ImportedPinnedSplits(library);
  check(pinned.size()==2 && pinned.at(id(14)).tabs==std::vector<std::string>({id(15),id(16)}) && pinned.at(id(11)).tabs==std::vector<std::string>({id(12),id(13)}),"two panes each");
  std::set<std::string> folder_ids;
  if(const auto* list=organization.folders.FindList("folders"))
    for(const auto& value:*list) folder_ids.insert(*value.GetDict().FindString("id"));
  check(folder_ids==std::set<std::string>({id(10),id(18)}),"the splits that stay split views are no folders; the pair with a closed page is one");
  std::vector<std::string> pins;
  const auto pending=crescent::PendingImportedPins(library,organization.tab_folder,{});
  for(const auto& pin:pending) pins.push_back(pin.id);
  check(pins==std::vector<std::string>({id(12),id(13),id(15),id(16),id(17),id(19),id(21),id(40)}),"every openable page is a pin, in the source's order");
  const auto folder_of=[&](int n) { for(const auto& pin:pending) if(pin.id==id(n)) return pin.folder_id; return std::string("?"); };
  check(folder_of(15)==id(10) && folder_of(16)==id(10) && folder_of(17)==id(10) && folder_of(21)==id(10) && folder_of(19)==id(18) && folder_of(40)=="","the third page is in the folder of its split");
  // The third page follows its split's row (the split stands at its first pane), then the plain pin; one list per folder keeps the source's order.
  if(const auto* list=organization.folders.FindList("folders"))
    for(const auto& value:*list) if(*value.GetDict().FindString("id")==id(18)) check(*value.GetDict().FindString("name")=="Item 18","the folder of what opens keeps the split's name");
  // The listed ones are one row each in the catalog; the pages of a row are not rows, a page that follows a split row is.
  {
    auto native=library.Clone();
    crescent::MarkImportedMaterialized(native,{id(10)});
    std::set<std::string> listed;
    for(const auto& row:crescent::BuildImportedCatalogPage(native,s1,0).rows)
      listed.insert(*(*native.FindList("nodes"))[row.node_index].GetDict().FindString("id"));
    check(!listed.contains(id(14)) && !listed.contains(id(15)) && !listed.contains(id(17)),"the three-page split waits in its native folder, with its pin");
    check(listed.contains(id(18)) && !listed.contains(id(19)) && !listed.contains(id(20)),"the pair with a closed page is one row");
    check(!listed.contains(id(11)) && !listed.contains(id(12)),"the native pair waits in its folder");
    const auto three=crescent::ImportedSplitPagesOf(native,id(14));
    check(three && three->tabs==std::vector<std::string>({id(15),id(16)}) && three->openable==std::vector<bool>({true,true}),"its row has its two panes");
    // Not in a native folder (a Space never opened): the split row, then its third page level with it.
    auto top=library.Clone();
    for(auto& value:*top.FindList("nodes")) if(*value.GetDict().FindString("id")==id(14)) value.GetDict().Set("parent_id","");
    const auto page=crescent::BuildImportedCatalogPage(top,s1,0);
    std::vector<std::string> order;
    for(const auto& row:page.rows) {
      const auto& n=(*top.FindList("nodes"))[row.node_index].GetDict();
      if(*n.FindString("id")==id(14) || *n.FindString("id")==id(17)) order.push_back(*n.FindString("id")+":"+base::NumberToString(row.depth));
      check(*n.FindString("id")!=id(15) && *n.FindString("id")!=id(16),"a page in a row is no row of its own");
    }
    check(order==std::vector<std::string>({id(14)+":0",id(17)+":0"}),"the split row, then its third page, level with it");
  }
  // The materializer's check before a queued batch: a pin is still wanted only where the library and the Spaces still say so.
  {
    const auto& registry=organization.registry;
    auto wanted=crescent::ImportedPinsStillWanted(library,registry,{});
    check(wanted.contains(id(12)) && wanted.at(id(12))==s1 && wanted.at(id(40))==s2 && wanted.contains(id(15)) && wanted.contains(id(17)),"the pins to make, in their Spaces");
    // Made another way since (Delete Space moved it): not made again.
    auto moved=library.Clone();
    crescent::MarkImportedMaterialized(moved,{id(12),id(13),id(21)});
    check(!crescent::ImportedPinsStillWanted(moved,registry,{}).contains(id(12)),"a pin marked made is not wanted");
    check(!crescent::ImportedPinsStillWanted(library,registry,{id(21)}).contains(id(21)),"a pin already open is not wanted");
    // The Space is gone (deleted, its records retired): nothing of it is wanted.
    auto gone=library.Clone();
    crescent::TombstoneImportedNodes(gone,{id(40)});
    check(!crescent::ImportedPinsStillWanted(gone,registry,{}).contains(id(40)),"a retired page is not wanted");
    base::DictValue only_s1;only_s1.Set("version",1);
    base::ListValue one;
    for(const auto& value:*registry.FindList("spaces")) if(*value.GetDict().FindString("id")==s1) one.Append(value.Clone());
    only_s1.Set("spaces",std::move(one));
    check(!crescent::ImportedPinsStillWanted(library,only_s1,{}).contains(id(40)) && crescent::ImportedPinsStillWanted(library,only_s1,{}).contains(id(12)),"a Space the registry no longer holds wants nothing");
    check(crescent::ImportedPinsWaiting(library) && crescent::ImportedPinsWaiting(moved),"pins still wait");
    crescent::MarkImportedMaterialized(moved,{id(15),id(16),id(17),id(19),id(40)});
    check(!crescent::ImportedPinsWaiting(moved),"no pin waits once every pin is made");
    // What is left is what was open in the source: tabs of Today, wanted by the same rule.
    const auto open=crescent::ImportedPinsStillWanted(moved,registry,{id(33)});
    check(open.size()==4 && open.contains(id(31)) && open.contains(id(32)) && open.contains(id(35)) && open.contains(id(36)) && open.at(id(31))==s1,"the Today tabs not made yet");
  }
  // Delete Space with Move: the pins and folders made native retire; the Today split view follows the Space, whole, with its parents.
  {
    auto draft=library.Clone();
    crescent::MarkImportedMaterialized(draft,{id(10),id(11),id(12),id(13),id(14),id(15),id(16),id(17),id(18),id(19),id(21)});  // what the move made native
    base::DictValue layout;layout.Set("layoutOrientation","vertical");layout.Set("ratio",0.25);
    for(auto& value:*draft.FindList("nodes")) if(*value.GetDict().FindString("id")==id(30)) value.GetDict().Set("layout",layout.Clone());
    // A page of the Today folder the person removed, the other kept: the removed record hangs under a folder that moves.
    check(crescent::TombstoneImportedNodes(draft,{id(35)}),"a page of the Today folder is removed");
    auto before=draft.Clone();
    check(crescent::MoveImportedSpaceNodes(draft,s1,s2,organization.registry)==crescent::ImportedMove::kMoved,"the move changes the library, whole");
    check(crescent::IsValidImportedLibrary(draft),"and the result is a valid library");
    std::map<std::string,const base::DictValue*> by_id;
    for(const auto& value:*draft.FindList("nodes")) by_id.emplace(*value.GetDict().FindString("id"),&value.GetDict());
    const auto space_of=[&](int n){ return *by_id.at(id(n))->FindString("space_id"); };
    const auto removed=[&](int n){ return by_id.at(id(n))->FindBool("removed").value_or(false); };
    check(space_of(30)==s2 && space_of(31)==s2 && space_of(32)==s2 && !removed(30) && !removed(31),"the Today split view moves with its pages");
    check(*by_id.at(id(31))->FindString("parent_id")==id(30) && *by_id.at(id(30))->FindString("parent_id")=="","its pages stay under it; it is at the top");
    const auto today=crescent::ImportedSplitPagesOf(draft,id(30));
    check(today && today->tabs==std::vector<std::string>({id(31),id(32)}) && today->stacked && today->ratio==0.25,"it is still a split view, with its layout");
    check(space_of(34)==s2 && space_of(36)==s2 && !removed(34) && !removed(36) && removed(35) && space_of(35)==s2,"the Today folder moves, and so does the page of it that was removed");
    check(space_of(20)==s2 && *by_id.at(id(20))->FindString("parent_id")=="" && space_of(33)==s2 && *by_id.at(id(33))->FindString("parent_id")=="","the other unopened pages move too");
    check(removed(10) && removed(11) && removed(12) && removed(13) && removed(14) && removed(15) && removed(17) && removed(18) && removed(19) && removed(21),"what was made native is retired");
    check(space_of(40)==s2 && !removed(40),"the other Space's page is not touched");
    check(crescent::MoveImportedSpaceNodes(draft,s1,s2,organization.registry)==crescent::ImportedMove::kNothingToMove,"asked again, nothing changes");
    auto same=library.Clone();
    check(crescent::MoveImportedSpaceNodes(same,s1,s1,organization.registry)==crescent::ImportedMove::kInvalid && same==library,"a move into the same Space changes nothing");
    check(crescent::MoveImportedSpaceNodes(same,s1,id(99),organization.registry)==crescent::ImportedMove::kInvalid && same==library,"a move into an unknown Space changes nothing");
  }
  // Remove on the row of a split of three: the row's two pages and the split go; the third stays a page of its folder. A pair and a plain page: as before.
  {
    auto edited=library.Clone();
    check(crescent::RemoveImportedRow(edited,id(14)) && crescent::IsValidImportedLibrary(edited),"Remove on the row of the split of three works");
    std::map<std::string,const base::DictValue*> by_id;
    for(const auto& value:*edited.FindList("nodes")) by_id.emplace(*value.GetDict().FindString("id"),&value.GetDict());
    const auto gone=[&](int n){ return by_id.at(id(n))->FindBool("removed").value_or(false); };
    check(gone(14) && gone(15) && gone(16),"the split and the two pages of its row are removed");
    check(!gone(17) && *by_id.at(id(17))->FindString("parent_id")==id(10),"the third page stays, in the folder the split was in");
    check(!gone(10) && !gone(11) && !gone(12) && !gone(21),"nothing else is touched");
    auto pair=library.Clone();
    check(crescent::RemoveImportedRow(pair,id(11)),"Remove on a pair row works");
    auto plain=library.Clone();
    check(crescent::RemoveImportedRow(plain,id(21)) && crescent::RemoveImportedNode(plain,id(21))==false,"a plain page: as before");
    // A library that is stored but has no node list is no library: nothing is marked and nothing is dereferenced (Delete Space's move refuses it).
    base::DictValue broken;broken.Set("version",1);
    check(!crescent::IsValidImportedLibrary(broken) && !crescent::MarkImportedMaterialized(broken,{id(1)}) && !crescent::RemoveImportedRow(broken,id(14)),"a library with no nodes is refused, not dereferenced");
  }
  // A Move marks only the pins that really are tabs as made: one that failed to appear stays pending (still listed, and made by a retry), whatever happened to the others.
  {
    auto draft=library.Clone();
    const std::set<std::string> wanted={id(12),id(13),id(21)};
    const auto made=crescent::ImportedPinsToMarkMade(wanted,{id(12),id(21),id(99)});
    check(made==std::set<std::string>({id(12),id(21)}),"only the pins that exist as tabs are to be marked");
    crescent::MarkImportedMaterialized(draft,made);
    const auto still=crescent::ImportedPinsStillWanted(draft,organization.registry,{});
    check(still.contains(id(13)) && !still.contains(id(12)) && !still.contains(id(21)),"the pin that failed to appear is still wanted, so that a retry makes it");
    check(crescent::ImportedPinsWaiting(draft),"and it still waits");
  }
  // The Remove dialog's commit (the Imported pages view): it removes the row's records from the Preferences as they are after the unpin observers ran, and moves the pages the row did not show under the split's
  // parent in the same write. Run here as the dialog runs it: the working copy decides what goes (RemovedImportedIds), the stored library takes it (ApplyRemovedRow).
  {
    auto working=library.Clone();
    check(crescent::RemoveImportedRow(working,id(14)),"the working copy removes the row");
    const auto removed=crescent::RemovedImportedIds(working);
    check(removed.contains(id(14)) && removed.contains(id(15)) && removed.contains(id(16)) && !removed.contains(id(17)),"the row's records are the ones to remove");
    auto stored=library.Clone();
    check(crescent::RenameImportedNode(stored,id(21),"Renamed by an observer"),"an observer changed the stored library meanwhile");
    check(crescent::ApplyRemovedRow(stored,id(14),removed) && crescent::IsValidImportedLibrary(stored),"the commit works on the stored library");
    std::map<std::string,const base::DictValue*> by_id;
    for(const auto& value:*stored.FindList("nodes")) by_id.emplace(*value.GetDict().FindString("id"),&value.GetDict());
    const auto gone=[&](int n){ return by_id.at(id(n))->FindBool("removed").value_or(false); };
    check(gone(14) && gone(15) && gone(16) && !gone(17),"the split and its two panes go, the third page stays");
    check(*by_id.at(id(17))->FindString("parent_id")==id(10),"and it no longer points at the removed split (it would vanish from Imported pages)");
    check(*by_id.at(id(21))->FindString("title")=="Renamed by an observer","the observer's change is kept");
    // A plain page: the same commit removes it and its subtree, and reparents nothing.
    auto plain_working=library.Clone();
    check(crescent::RemoveImportedRow(plain_working,id(10)),"the folder row is removed in the working copy");
    auto plain=library.Clone();
    check(crescent::ApplyRemovedRow(plain,id(10),crescent::RemovedImportedIds(plain_working)) && crescent::IsValidImportedLibrary(plain),"a folder's commit works too");
  }
  // A Today folder with a subfolder the person removed, and a page removed in that: the removed records hang below the folder that moves, to any depth, so the whole removed subtree moves with it
  // (one left behind has a parent of another Space, and the move was refused every time).
  {
    auto draft=library.Clone();
    crescent::MarkImportedMaterialized(draft,{id(10),id(11),id(12),id(13),id(14),id(15),id(16),id(17),id(18),id(19),id(21)});
    for(const auto& [n,parent,kind] : {std::tuple<int,std::string,const char*>{37,id(34),"folder"},{38,id(37),"folder"},{39,id(38),"tab"}}) {
      base::DictValue d;
      d.Set("id",id(n));d.Set("source_key","k"+base::NumberToString(n));d.Set("parent_id",parent);d.Set("space_id",s1);
      d.Set("kind",kind);d.Set("category","today");d.Set("title","Item "+base::NumberToString(n));
      if(std::string(kind)=="tab") {d.Set("url","https://example.com/"+base::NumberToString(n));d.Set("openable",true);}
      draft.FindList("nodes")->Append(std::move(d));
    }
    check(crescent::IsValidImportedLibrary(draft),"the Today folder with its subfolders is a valid library");
    check(crescent::TombstoneImportedNodes(draft,{id(37),id(38),id(39)}),"the subfolder and what was in it are removed");
    check(crescent::IsValidImportedLibrary(draft),"still valid");
    check(crescent::MoveImportedSpaceNodes(draft,s1,s2,organization.registry)==crescent::ImportedMove::kMoved,"the move is made, not refused");
    check(crescent::IsValidImportedLibrary(draft),"and it leaves a valid library");
    std::map<std::string,const base::DictValue*> by_id;
    for(const auto& value:*draft.FindList("nodes")) by_id.emplace(*value.GetDict().FindString("id"),&value.GetDict());
    const auto space_of=[&](int n){ return *by_id.at(id(n))->FindString("space_id"); };
    check(space_of(34)==s2 && space_of(36)==s2 && space_of(37)==s2 && space_of(38)==s2 && space_of(39)==s2,"the Today folder, its page and the whole removed subtree are in the receiving Space");
    check(*by_id.at(id(38))->FindString("parent_id")==id(37) && *by_id.at(id(39))->FindString("parent_id")==id(38),"the removed records keep their places under each other");
  }
  if(pass) std::cout<<"IMPORT_SPLIT_FIRST_TWO_PASS\n";
  return pass;
}
// Visual import review rules (crescent/import_review.h).
// A library of many pinned split views is read once, not once per split: building its organization costs a few
// validations of it, on the browser's UI thread.
bool CheckSplitScale() {
  bool pass=true;
  auto check=[&](bool ok,const char* what){ if(!ok){std::cerr<<"IMPORT_SPLITS_FAIL "<<what<<'\n';pass=false;} return ok; };
  auto id=[](int n){ return base::StringPrintf("20000000-0000-4000-8000-%012d",n); };
  const std::string space=id(1);
  base::DictValue library;
  library.Set("version",1);
  base::ListValue spaces;
  base::DictValue record;record.Set("id",space);record.Set("name","Splits");spaces.Append(std::move(record));
  library.Set("spaces",std::move(spaces));
  base::ListValue nodes;
  auto add=[&](int n,const std::string& parent,const char* kind) {
    base::DictValue d;
    d.Set("id",id(n));d.Set("source_key","k"+base::NumberToString(n));d.Set("parent_id",parent);d.Set("space_id",space);
    d.Set("kind",kind);d.Set("category","saved");d.Set("title","Item "+base::NumberToString(n));
    if(std::string(kind)=="tab") {d.Set("url","https://example.com/"+base::NumberToString(n));d.Set("openable",true);}
    nodes.Append(std::move(d));
  };
  add(2,"","folder");
  constexpr int kSplits=400;
  for(int s=0;s<kSplits;++s) {
    const int first=10+s*4;
    add(first,s%2?id(2):"","split");add(first+1,id(first),"tab");add(first+2,id(first),"tab");
  }
  add(5000,"","split");add(5001,id(5000),"tab");add(5002,id(5000),"tab");add(5003,id(5000),"tab");
  for(auto& value:nodes) if(*value.GetDict().FindString("id")==id(10)) {
    base::DictValue layout;layout.Set("layoutOrientation","vertical");layout.Set("ratio",0.25);value.GetDict().Set("layout",std::move(layout));
  }
  library.Set("nodes",std::move(nodes));
  check(crescent::IsValidImportedLibrary(library),"split fixture is valid");
  base::ElapsedTimer validating;
  for(int i=0;i<5;++i) crescent::IsValidImportedLibrary(library);
  const base::TimeDelta validation=validating.Elapsed()/5;
  base::ElapsedTimer building;
  const auto organization=crescent::BuildImportedOrganization(library);
  const base::TimeDelta built=building.Elapsed();
  std::cout<<"IMPORT_SPLITS "<<kSplits<<" splits: validation "<<validation.InMillisecondsF()<<" ms, organization "<<built.InMillisecondsF()<<" ms\n";
  check(organization.pinned_splits.size()==kSplits+1 && organization.pinned_splits.front()==id(10) && organization.pinned_splits.back()==id(5000),"every pair stays a split, in order, and so does the first two of the three");
  // A pinned split of three pages is no folder: its first two stay a split view and its third is a pin beside them (owner 2026-12-13).
  check(!organization.tab_folder.contains(id(5001)),"three pages do not become a folder");
  {
    bool folder_made=false;
    if(const auto* list=organization.folders.FindList("folders"))
      for(const auto& value:*list) folder_made=folder_made || *value.GetDict().FindString("id")==id(5000);
    check(!folder_made,"no folder for the three-page split");
    check(crescent::PendingImportedPins(library,organization.tab_folder,{}).size()==static_cast<size_t>(kSplits)*2+3,"all three pages are pins");
    check(crescent::ImportedPinsWaiting(library),"the pairs still wait");
  }
  // Read all at once, each split is what it is read one by one.
  const auto pinned=crescent::ImportedPinnedSplits(library);
  const auto openable=crescent::ResolveImportedSplits(library);
  check(pinned.size()==kSplits+1 && openable.size()==kSplits && pinned.contains(id(5000)) && pinned.at(id(5000)).tabs.size()==2 && !openable.contains(id(5000)),"the same splits, and the first two of the three");
  const auto one=crescent::ResolveImportedSplit(library,id(10));
  check(one && one->stacked && one->ratio==0.25 && pinned.at(id(10)).tabs==one->tabs && pinned.at(id(10)).ratio==0.25 &&
            openable.at(id(10)).stacked && openable.at(id(10)).focused==one->focused,"the same layout");
  check(built<validation*20+base::Milliseconds(100),"the organization reads the library a few times, not once a split");
  // A deletion keeps a pinned split view as one only when every one of its panes goes with it.
  {
    std::set<std::string> all;
    for(const auto& [split_id,split]:pinned) all.insert(split.tabs.begin(),split.tabs.end());
    const auto whole=crescent::ImportedSplitsWithin(pinned,all);
    check(whole.size()==kSplits+1 && whole.front().stacked && whole.front().ratio==0.25 && whole.front().tabs==pinned.at(id(10)).tabs,
          "every split within the deletion, with its panes, order and layout");
    auto without=all;
    without.erase(pinned.at(id(10)).tabs[1]);
    const auto most=crescent::ImportedSplitsWithin(pinned,without);
    check(most.size()==kSplits && std::ranges::none_of(most,[&](const auto& split){return split.tabs==pinned.at(id(10)).tabs;}),
          "a split view with a pane outside the deletion is not taken whole");
    check(crescent::ImportedSplitsWithin(pinned,{}).empty() && crescent::ImportedSplitsWithin({},all).empty(),"none within nothing");
  }
  if(pass) std::cout<<"IMPORT_SPLITS_PASS\n";
  return pass;
}

bool CheckImportReview() {
  bool pass=true;
  auto check=[&](bool ok,const char* what){ if(!ok){std::cerr<<"IMPORT_REVIEW_FAIL "<<what<<'\n';pass=false;} return ok; };
  auto id=[](int n){ return base::StringPrintf("10000000-0000-4000-8000-%012d",n); };
  const std::string s1=id(1),s2=id(2);
  auto node=[&](int n,const std::string& parent,const std::string& space,const char* kind,const char* category,
                const char* title,const char* url=nullptr,bool openable=true) {
    base::DictValue d;
    d.Set("id",id(n));d.Set("source_key","k"+base::NumberToString(n));d.Set("parent_id",parent);
    d.Set("space_id",space);d.Set("kind",kind);d.Set("category",category);d.Set("title",title);
    if(url){d.Set("url",url);d.Set("openable",openable);}
    return d;
  };
  base::DictValue library;
  library.Set("version",1);
  library.Set("source_token","review-fixture");
  base::ListValue spaces;
  for(const auto& [space,name]:{std::pair{s1,"Work"},std::pair{s2,"Home"}}) {
    base::DictValue s;s.Set("id",space);s.Set("name",name);s.Set("icon","💼");spaces.Append(std::move(s));
  }
  library.Set("spaces",std::move(spaces));
  base::ListValue nodes;
  nodes.Append(node(10,"",s1,"tab","favorite","Mail","https://mail.example/"));
  nodes.Append(node(20,"",s1,"folder","saved","Projects"));
  nodes.Append(node(21,id(20),s1,"tab","saved","Plan","https://a.example/plan"));
  nodes.Append(node(22,id(20),s1,"tab","saved","Board","https://b.example/"));
  nodes.Append(node(30,"",s1,"tab","saved","Docs","https://C.example/docs#top"));
  nodes.Append(node(31,"",s1,"tab","saved","Settings","chrome://settings/",false));
  nodes.Append(node(40,"",s1,"tab","today","News","https://d.example/"));
  nodes.Append(node(50,"",s2,"tab","saved","Recipes","https://e.example/"));
  nodes.Append(node(60,"",s1,"folder","bookmark","Bookmarks Bar"));
  nodes.Append(node(61,id(60),s1,"tab","bookmark","Shop","https://shop.example/"));
  nodes.Append(node(62,id(60),s1,"tab","bookmark","Wiki","https://wiki.example/"));
  library.Set("nodes",std::move(nodes));
  base::ListValue issues;
  for(const char* reason:{"arc-easel-not-supported","arc-easel-not-supported","title-shortened",
                          "encrypted-bookmarks-locked","session-commands-skipped","something-new"}) {
    base::DictValue issue;issue.Set("source_key","x");issue.Set("reason",reason);issues.Append(std::move(issue));
  }
  library.Set("issues",std::move(issues));
  library.Set("extensions",base::ListValue());
  check(crescent::IsValidImportedLibrary(library),"fixture library is valid");

  // A Space that leaves (Delete Space): its records are retired, but a page the Archive did not take (a 9,000-byte address an older build
  // imported, which the Archive's limit refuses) stays with the import, is reported as too long to keep, once, and nothing else of the Space does.
  {
    auto draft=library.Clone();
    const std::string big="https://long.example/?q="+std::string(9000,'x');
    draft.FindList("nodes")->Append(node(70,"",s2,"tab","saved","Long page",big.c_str()));
    check(crescent::IsValidImportedLibrary(draft),"a library with a 9,000-byte address is valid (older builds imported it)");
    check(!crescent::ArchiveRecordFromDict(base::DictValue().Set("id",id(70)).Set("url",big).Set("space",s1)),"the Archive refuses that address");
    check(crescent::RetireImportedSpaceNodes(draft,s2,{id(70)}),"the Space's records are retired");
    bool recipes_removed=false,long_removed=true,work_untouched=true;
    for(const auto& value:*draft.FindList("nodes")) {
      const auto& n=value.GetDict();
      if(*n.FindString("id")==id(50)) recipes_removed=n.FindBool("removed").value_or(false);
      if(*n.FindString("id")==id(70)) long_removed=n.FindBool("removed").value_or(false);
      if(*n.FindString("space_id")==s1 && n.FindBool("removed").value_or(false)) work_untouched=false;
    }
    check(recipes_removed && !long_removed && work_untouched,"the page the Archive did not take stays; the rest of the Space goes; another Space is untouched");
    size_t reported=0;
    for(const auto& value:*draft.FindList("issues"))
      if(*value.GetDict().FindString("reason")=="oversized-field-not-imported" && *value.GetDict().FindString("source_key")=="k70") ++reported;
    check(reported==1,"the page too long to keep is reported once");
    check(!crescent::RetireImportedSpaceNodes(draft,s2,{id(70)}),"asked again, nothing changes and nothing is reported twice");
    check(crescent::ImportedPinnedSplits(draft).empty(),"(no split views here)");
    auto all=library.Clone();
    check(crescent::RetireImportedSpaceNodes(all,s2,{}) && crescent::RetireImportedSpaceNodes(all,s1,{}) && !all.FindList("issues")->empty()==!library.FindList("issues")->empty(),"with nothing to keep, every page of the Space is retired as before");
  }
  // An inert saved page (a file: page, a page with a sign-in in its address, a browser page) is never one the Archive takes, so a Space that leaves does not retire
  // it with the rest; its folders, bookmarks and openable pages go (the openable ones are the Archive's), and another Space's pages are untouched.
  {
    auto draft=library.Clone();
    draft.FindList("nodes")->Append(node(80,"",s2,"tab","saved","Local file","file:///tmp/synthetic.html",false));
    draft.FindList("nodes")->Append(node(81,"",s2,"tab","today","Signed in","https://user:secret@signed.example/",false));
    check(crescent::IsValidImportedLibrary(draft),"a library with inert file: and signed-in pages is valid");
    check(crescent::RetireImportedSpaceNodes(draft,s2,{}),"the Space leaves with nothing the Archive refused");
    std::map<std::string,bool> removed;
    for(const auto& value:*draft.FindList("nodes")) removed[*value.GetDict().FindString("id")]=value.GetDict().FindBool("removed").value_or(false);
    check(removed[id(50)] && !removed[id(80)] && !removed[id(81)],"an openable page of the Space goes, its inert pages stay with the import");
    check(!removed[id(31)] && !removed[id(10)] && !removed[id(21)],"another Space's pages (inert or not) are untouched");
    auto other=library.Clone();
    check(crescent::RetireImportedSpaceNodes(other,s1,{}),"a Space with an inert page, a folder, bookmarks and pages leaves");
    std::map<std::string,bool> gone;
    for(const auto& value:*other.FindList("nodes")) gone[*value.GetDict().FindString("id")]=value.GetDict().FindBool("removed").value_or(false);
    check(!gone[id(31)] && gone[id(20)] && gone[id(21)] && gone[id(30)] && gone[id(40)] && gone[id(60)] && gone[id(61)] && gone[id(62)],
          "its inert page stays; its folders, bookmarks and openable pages are retired");
    check(!crescent::RetireImportedSpaceNodes(other,s1,{}),"asked again, nothing changes");
  }
  // Export into Folder: the Space leaves, and what it never opened (a Today page, an inert page) joins the Space it goes into instead of being retired with it;
  // what the export made natively (the pins created first, the folders) and the bookmarks are retired; nothing of another Space is touched.
  {
    const auto organization=crescent::BuildImportedOrganization(library);
    check(crescent::IsValidWorkspaceRegistry(organization.registry),"the registry the import writes is valid");
    auto draft=library.Clone();
    // As ExportSpace makes them first: the Space's pending pins are tabs now.
    crescent::MarkImportedMaterialized(draft,{id(10),id(21),id(22),id(30)});
    draft.FindList("nodes")->Append(node(82,"",s1,"tab","today","Opened later","https://opened.example/",true));
    check(crescent::RetireExportedSpaceNodes(draft,s1,s2,organization.registry),"the export changes the library");
    std::map<std::string,const base::DictValue*> by_id;
    for(const auto& value:*draft.FindList("nodes")) by_id[*value.GetDict().FindString("id")]=&value.GetDict();
    const auto removed=[&](int n){ return by_id.at(id(n))->FindBool("removed").value_or(false); };
    const auto space_of=[&](int n){ return *by_id.at(id(n))->FindString("space_id"); };
    check(!removed(40) && space_of(40)==s2 && by_id.at(id(40))->FindString("parent_id")->empty(),"an unopened Today page is not retired: it is in the Space the export went into");
    check(!removed(31) && space_of(31)==s2 && !removed(82) && space_of(82)==s2,"an inert page and another unopened page too");
    check(removed(10) && removed(21) && removed(22) && removed(30) && removed(20) && removed(60) && removed(61) && removed(62),"the pins made, the folders and the bookmarks are retired");
    check(!removed(50) && space_of(50)==s2,"another Space's page is untouched");
    const auto listed=crescent::BuildImportedCatalogPage(draft,s2,0);
    bool news_waits=false,inert_listed=false;
    for(const auto& tab:crescent::PendingImportedToday(draft,{})) news_waits|=tab.title=="News" && tab.space_id==s2;
    for(const auto& row:listed.rows) {
      const auto title=*(*draft.FindList("nodes"))[row.node_index].GetDict().FindString("title");
      inert_listed|=title=="Settings";
    }
    check(news_waits && inert_listed,"the destination gets them: a tab of its Today, and the inert page in its list");
    check(!crescent::RetireExportedSpaceNodes(draft,s1,s2,organization.registry),"asked again, nothing changes");
    // A re-import with the same source identity keeps the Space they are in now.
    size_t added=0;
    const auto merged=crescent::MergeImportedLibrary(draft,library,&added);
    bool kept_here=false;
    if(!merged.empty()) for(const auto& value:*merged.FindList("nodes"))
      if(*value.GetDict().FindString("id")==id(40)) kept_here=*value.GetDict().FindString("space_id")==s2 && !value.GetDict().FindBool("removed").value_or(false);
    check(kept_here,"a re-import keeps the page where the export put it");
    // The helper retires nothing of what it could not move. The same Space, or a Space the registry does not hold, is no export: nothing changes at all.
    {
      auto same=library.Clone();
      check(!crescent::RetireExportedSpaceNodes(same,s1,s1,organization.registry) && same==library,"an export into the same Space changes nothing");
      auto missing=library.Clone();
      check(!crescent::RetireExportedSpaceNodes(missing,s1,id(99),organization.registry) && missing==library,"an export into a Space the registry does not hold changes nothing");
    }
    // A library that cannot take one more Space (1,024 of them already) cannot receive the pages: they stay with the import, the rest of the Space is retired.
    {
      auto full=library.Clone();
      const std::string s3=id(1003);
      for(int n=0;full.FindList("spaces")->size()<1024;++n) full.FindList("spaces")->Append(base::DictValue().Set("id",id(2000+n)).Set("name","Filler"));
      check(crescent::IsValidImportedLibrary(full) && full.FindList("spaces")->size()==1024,"a library with 1,024 Spaces is valid");
      base::DictValue registry3=base::DictValue().Set("version",1);
      base::ListValue three;
      for(const auto& value:*organization.registry.FindList("spaces")) three.Append(value.Clone());
      three.Append(base::DictValue().Set("id",s3).Set("name","Third"));
      registry3.Set("spaces",std::move(three));
      check(crescent::IsValidWorkspaceRegistry(registry3) && !crescent::MoveImportedPagesToSpace(full,s1,s3,registry3),"the move into a new Space of a full library fails");
      crescent::MarkImportedMaterialized(full,{id(10),id(21),id(22),id(30)});
      check(crescent::RetireExportedSpaceNodes(full,s1,s3,registry3),"the export still retires what it can");
      std::map<std::string,bool> gone;
      for(const auto& value:*full.FindList("nodes")) gone[*value.GetDict().FindString("id")]=value.GetDict().FindBool("removed").value_or(false);
      check(!gone[id(40)] && !gone[id(31)],"the pages it could not move stay with the import (the Today page, the inert page)");
      check(gone[id(10)] && gone[id(20)] && gone[id(61)] && !gone[id(50)],"the pins made, the folders and the bookmarks are retired; another Space is untouched");
    }
    // A Space the registry does not hold is not a destination: nothing moves and nothing is retired for it.
    auto none=library.Clone();
    check(!crescent::MoveImportedPagesToSpace(none,s1,id(99),organization.registry) && none==library,"a destination that is no Space moves nothing");
  }
  // Page keys: no fragment, scheme and host in lower case.
  check(crescent::ImportUrlKey("HTTPS://Example.COM/a?b=1#c")=="https://example.com/a?b=1","URL key");
  check(crescent::ImportUrlKey("not a url").empty(),"invalid URL key");

  // A first import: everything new, in the source's order, by section.
  const auto first=crescent::BuildImportReview(library,{});
  check(first.favorites.size()==1 && first.favorites[0].title=="Mail","Favorites section");
  check(first.spaces.size()==2 && first.spaces[0].name=="Work" && !first.spaces[0].imported,"Spaces in order");
  const auto& work=first.spaces[0].pinned;
  check(work.size()==5 && work[0].kind==crescent::ImportRowKind::kFolder && work[1].depth==1 &&
        work[1].parent_id==id(20) && work[3].title=="Docs" && !work[4].openable,"pinned rows, depth and inert page");
  check(first.spaces[0].today.size()==1 && first.spaces[1].pinned.size()==1,"Today rows and the second Space");
  check(first.bookmarks==2,"bookmark pages counted");
  bool all_new=true;
  for(const auto& row:work) all_new&=row.state==crescent::ImportRowState::kNew;
  check(all_new,"first import rows are new");
  check(first.left_out==std::vector<std::string>{
            "2 Easels stay behind: Crescent has no Easels.",
            "Some open tabs from the browser’s last session couldn’t be read and stay behind.",
            "1 very long name was shortened.",
            "1 item is saved in a form Crescent doesn’t read and stays behind."},"left-out sentences");
  const auto defaults=crescent::DefaultImportChoices(first);
  check(defaults.spaces.empty() && defaults.nodes.empty() && defaults.bookmarks,"first import defaults tick everything");
  check(crescent::ImportRowsThatCome(first,defaults).size()==8,"every row comes by default");

  // Leaving out a folder takes its pages; leaving out the first Space moves
  // the Favorites and bookmarks it stored to the next Space.
  crescent::ImportChoices choices;
  choices.nodes={id(20)};
  choices.spaces={s1};
  const auto come=crescent::ImportRowsThatCome(first,choices);
  check(come.contains(id(10)) && !come.contains(id(21)) && !come.contains(id(30)) && come.contains(id(50)),
        "rows that come follow folders and Spaces");
  const auto applied=crescent::ApplyImportChoices(library,{},choices);
  check(!applied.empty() && crescent::IsValidImportedLibrary(applied),"applied library is valid");
  if(!applied.empty()) {
    std::set<std::string> kept;std::string favorite_space,bookmark_space;
    for(const auto& v:*applied.FindList("nodes")) {
      const auto& n=v.GetDict();kept.insert(*n.FindString("id"));
      if(*n.FindString("id")==id(10)) favorite_space=*n.FindString("space_id");
      if(*n.FindString("id")==id(61)) bookmark_space=*n.FindString("space_id");
    }
    check(kept==std::set<std::string>{id(10),id(50),id(60),id(61),id(62)},"left-out Space and folder are gone");
    check(favorite_space==s2 && bookmark_space==s2,"Favorites and bookmarks move to the next Space");
    check(applied.FindList("spaces")->size()==1,"left-out Space is not made");
    const auto* left=applied.FindDict(crescent::kImportLeftOutKey);
    check(left && left->FindList("spaces")->size()==1 && left->FindList("nodes")->size()==1 &&
          !left->FindBool("bookmarks").value_or(true),"left-out record");
  }
  // A look for a Space: an Afterglow colour, which the importer keeps as the Space's own look; a colour that
  // isn't one is ignored.
  auto space_record=[](const base::DictValue& library_dict,const std::string& space_id)->const base::DictValue* {
    for(const auto& v:*library_dict.FindList("spaces")) if(*v.GetDict().FindString("id")==space_id) return &v.GetDict();
    return nullptr;
  };
  crescent::ImportChoices look_choices;
  look_choices.looks={{s1,"tide"},{s2,"not-a-colour"}};
  const auto with_looks=crescent::ApplyImportChoices(library,{},look_choices);
  check(!with_looks.empty() && crescent::IsValidImportedLibrary(with_looks),"a library with looks is valid");
  if(!with_looks.empty()) {
    const auto* tide=space_record(with_looks,s1);
    check(tide && tide->FindDict("look") && *tide->FindDict("look")->FindString("preset")=="tide" &&
              *tide->FindDict("look")->FindString("theme")=="afterglow","the picked colour is the Space's look");
    const auto* other=space_record(with_looks,s2);
    check(other && !other->FindDict("look"),"a colour that isn't one of the offered is ignored");
    const auto organization=crescent::BuildImportedOrganization(with_looks);
    const auto* first_space=organization.registry.FindList("spaces") ? &(*organization.registry.FindList("spaces"))[0].GetDict() : nullptr;
    const auto settings=first_space ? crescent::SpaceLookSettings(*first_space,crescent::AppearanceMode::kSpectrum) : std::nullopt;
    check(settings && settings->theme==crescent::ThemeRef(crescent::Theme::kAfterglow) && settings->preset=="tide",
          "the importer makes the Space with that look");
    check(first_space && !(*organization.registry.FindList("spaces"))[1].GetDict().FindDict("look"),"a Space left as it came has none");
  }
  {
    // What "as it came" is: the source's two colours, and its own look when it has one (a Crescent export's).
    auto coloured=library.Clone();
    auto& first_source=(*coloured.FindList("spaces"))[0].GetDict();
    first_source.Set("color","#112233");
    first_source.Set("color2","#445566");
    base::DictValue own_look;
    own_look.Set("theme","lumen");
    own_look.Set("preset","green");
    first_source.Set("look",std::move(own_look));
    const auto review_of_coloured=crescent::BuildImportReview(coloured,{});
    check(review_of_coloured.spaces[0].color=="#112233" && review_of_coloured.spaces[0].color2=="#445566" &&
              review_of_coloured.spaces[0].look.FindString("theme") && *review_of_coloured.spaces[0].look.FindString("theme")=="lumen",
          "the review carries a source Space's colours and own look");
    check(review_of_coloured.spaces[1].color2.empty() && review_of_coloured.spaces[1].look.empty(),"a Space without them has none");
  }
  check(crescent::IsImportLookPreset("sage") && !crescent::IsImportLookPreset("") && !crescent::IsImportLookPreset("blue"),
        "the offered colours");
  {
    crescent::ImportChoices relook;
    relook.looks={{s2,"rose"}};
    const auto kept_look=crescent::ApplyImportChoices(library,applied,relook);
    const auto* earlier=kept_look.empty()?nullptr:space_record(kept_look,s2);
    check(earlier && !earlier->FindDict("look"),"a Space an earlier import made keeps its own look");
  }
  crescent::ImportChoices nothing;
  nothing.spaces={s1,s2};
  check(crescent::ApplyImportChoices(library,{},nothing).empty(),"no Space left: nothing to import");
  crescent::ImportChoices no_bookmarks;
  no_bookmarks.bookmarks=false;
  const auto without_bookmarks=crescent::ApplyImportChoices(library,{},no_bookmarks);
  check(!without_bookmarks.empty() && without_bookmarks.FindList("nodes")->size()==8,"bookmarks left out");

  // The next import from the same source: what came is locked, what was
  // left out is unticked again, and a page already there is a duplicate.
  auto incoming=library.Clone();
  incoming.FindList("nodes")->Append(node(32,"",s1,"tab","saved","Docs again","https://c.example/docs"));
  incoming.FindList("nodes")->Append(node(51,"",s2,"tab","saved","Recipes copy","https://e.example/#top"));
  const auto again=crescent::BuildImportReview(incoming,applied);
  check(again.spaces.size()==2 && again.spaces[0].left_out_before && again.spaces[1].imported,"Spaces remembered");
  check(again.favorites.size()==1 && again.favorites[0].state==crescent::ImportRowState::kImported,"brought rows locked");
  const auto& home=again.spaces[1].pinned;
  check(home.size()==2 && home[0].state==crescent::ImportRowState::kImported &&
        home[1].state==crescent::ImportRowState::kDuplicate,"duplicate of a page the Space has");
  check(again.spaces[0].pinned[0].state==crescent::ImportRowState::kLeftOutBefore,"left-out folder remembered");
  const auto next=crescent::DefaultImportChoices(again);
  check(next.spaces==std::set<std::string>{s1} && next.nodes.contains(id(51)) && next.nodes.contains(id(20)) &&
        next.bookmarks,"defaults repeat the last choices");
  // What was left out of the bookmarks is left out again the same way.
  const auto stored_no_bookmarks=crescent::ApplyImportChoices(library,{},no_bookmarks);
  const auto bookmarks_again=crescent::BuildImportReview(incoming,stored_no_bookmarks);
  check(bookmarks_again.bookmarks_left_out_before && !crescent::DefaultImportChoices(bookmarks_again).bookmarks,
        "bookmarks left out stay left out by default");
  const auto reapplied=crescent::ApplyImportChoices(incoming,applied,next);
  size_t added=0;
  const auto merged=crescent::MergeImportedLibrary(applied,reapplied,&added);
  check(!merged.empty() && added==0,"nothing left out comes back on merge");
  // Ticking the left-out folder this time brings it.
  auto tick=next;tick.nodes.erase(id(20));tick.spaces.clear();
  const auto with_folder=crescent::ApplyImportChoices(incoming,applied,tick);
  const auto merged_folder=crescent::MergeImportedLibrary(applied,with_folder,&added);
  check(!merged_folder.empty() && added>=3,"a left-out folder ticked again comes");
  // Bookmarks whose write hasn't succeeded stay listed: only live bookmarks of the library, and an empty list is no list.
  auto pending=applied.Clone();
  check(crescent::PendingImportedBookmarks(pending).empty(),"nothing pending at first");
  crescent::SetPendingImportedBookmarks(pending,{id(61),id(62),id(30),id(99)});
  check(crescent::IsValidImportedLibrary(pending) &&
            crescent::PendingImportedBookmarks(pending)==std::set<std::string>{id(61),id(62)},"only the library's bookmarks wait");
  for(auto& v:*pending.FindList("nodes")) if(*v.GetDict().FindString("id")==id(62)) v.GetDict().Set("removed",true);
  check(crescent::PendingImportedBookmarks(pending)==std::set<std::string>{id(61)},"a removed bookmark no longer waits");
  crescent::SetPendingImportedBookmarks(pending,{});
  check(!pending.Find(crescent::kPendingBookmarksKey),"a saved list is dropped");
  check(!crescent::ImportLeftOutChanged(applied,applied) && crescent::ImportLeftOutChanged(applied,with_folder) &&
        !crescent::ImportLeftOutChanged({},crescent::ApplyImportChoices(library,{},defaults)),
        "a changed left-out record is noticed, an unchanged or empty one is not");
  // A row removed in Crescent since stays removed and can't be ticked.
  auto removed_stored=applied.Clone();
  for(auto& v:*removed_stored.FindList("nodes")) if(*v.GetDict().FindString("id")==id(50)) v.GetDict().Set("removed",true);
  const auto with_removed=crescent::BuildImportReview(incoming,removed_stored);
  check(with_removed.spaces[1].pinned[0].state==crescent::ImportRowState::kRemovedEarlier &&
        !crescent::ImportRowsThatCome(with_removed,crescent::DefaultImportChoices(with_removed)).contains(id(50)),
        "removed rows stay removed");
  // Whatever the person ticks, the import keeps exactly the rows the review says
  // come (with the bookmarks when ticked, and what an earlier import brought).
  {
    auto kept_ids=[&](const base::DictValue& lib) {
      std::set<std::string> ids;
      if(const auto* list=lib.FindList("nodes")) for(const auto& v:*list) ids.insert(*v.GetDict().FindString("id"));
      return ids;
    };
    const auto review_of=[&](const base::DictValue& lib,const base::DictValue& stored) {return crescent::BuildImportReview(lib,stored);};
    bool same=true;
    const std::vector<crescent::ImportChoices> sets=[&]{
      std::vector<crescent::ImportChoices> out;
      for(const auto& nodes:{std::set<std::string>{},{id(20)},{id(21)},{id(30)},{id(20),id(40)},{id(10),id(50)},{id(60)}})
        for(const auto& left:{std::set<std::string>{},{s1},{s2}})
          for(const bool bookmarks:{true,false}) {
            crescent::ImportChoices c;c.nodes=nodes;c.spaces=left;c.bookmarks=bookmarks;out.push_back(c);
          }
      return out;
    }();
    for(const auto& c:sets) {
      const auto applied_set=crescent::ApplyImportChoices(library,{},c);
      if(applied_set.empty()) continue;  // every Space left out
      auto expect=crescent::ImportRowsThatCome(review_of(library,{}),c);
      if(c.bookmarks && !c.nodes.contains(id(60))) for(const int n:{60,61,62}) expect.insert(id(n));
      if(kept_ids(applied_set)!=expect) {
        same=false;
        std::cerr<<"  choices: nodes";for(const auto& n:c.nodes) std::cerr<<' '<<n.substr(n.size()-3);
        std::cerr<<" spaces";for(const auto& n:c.spaces) std::cerr<<' '<<n.substr(n.size()-3);
        std::cerr<<" bookmarks "<<c.bookmarks<<"\n  only kept:";
        for(const auto& n:kept_ids(applied_set)) if(!expect.contains(n)) std::cerr<<' '<<n.substr(n.size()-3);
        std::cerr<<"\n  only expected:";
        for(const auto& n:expect) if(!kept_ids(applied_set).contains(n)) std::cerr<<' '<<n.substr(n.size()-3);
        std::cerr<<"\n";
      }
    }
    check(same,"the import keeps exactly the rows the review says come");
  }
  // A folder the person made in the source since, holding a folder an earlier import
  // brought, can't be left out; what is new inside both comes.
  {
    const auto old_library=[&]{
      base::DictValue lib;lib.Set("version",1);lib.Set("source_token","t");
      base::ListValue sp;{base::DictValue s;s.Set("id",s1);s.Set("name","Work");s.Set("icon","💼");sp.Append(std::move(s));}
      lib.Set("spaces",std::move(sp));
      base::ListValue ns;
      ns.Append(node(20,"",s1,"folder","saved","F"));
      ns.Append(node(21,id(20),s1,"tab","saved","P1","https://p1.example/"));
      lib.Set("nodes",std::move(ns));lib.Set("issues",base::ListValue());lib.Set("extensions",base::ListValue());
      return lib;
    }();
    const auto stored0=crescent::ApplyImportChoices(old_library,{},{});
    auto moved=old_library.Clone();
    {
      base::ListValue ns;
      ns.Append(node(70,"",s1,"folder","saved","G"));
      ns.Append(node(20,id(70),s1,"folder","saved","F"));
      ns.Append(node(21,id(20),s1,"tab","saved","P1","https://p1.example/"));
      ns.Append(node(22,id(20),s1,"tab","saved","P2","https://p2.example/"));
      ns.Append(node(71,id(70),s1,"tab","saved","Q","https://q.example/"));
      moved.Set("nodes",std::move(ns));
    }
    const auto review_moved=crescent::BuildImportReview(moved,stored0);
    check(!review_moved.spaces.empty() && review_moved.spaces[0].pinned.size()==5 &&
          review_moved.spaces[0].pinned[0].state==crescent::ImportRowState::kHoldsImported,"a folder holding an earlier import's folder is locked");
    crescent::ImportChoices try_left;
    try_left.nodes={id(70)};
    const auto kept_moved=crescent::ApplyImportChoices(moved,stored0,try_left);
    std::set<std::string> kept;
    if(!kept_moved.empty()) for(const auto& v:*kept_moved.FindList("nodes")) kept.insert(*v.GetDict().FindString("id"));
    check(kept==std::set<std::string>{id(70),id(20),id(21),id(22),id(71)} &&
          crescent::ImportRowsThatCome(review_moved,try_left).size()==5,"leaving out that folder leaves out nothing");
    // A new page inside a folder removed in Crescent stays out, in both.
    auto removed=stored0.Clone();
    for(auto& v:*removed.FindList("nodes")) v.GetDict().Set("removed",true);
    auto with_new=old_library.Clone();
    with_new.FindList("nodes")->Append(node(23,id(20),s1,"tab","saved","Fresh","https://fresh.example/"));
    const auto review_removed=crescent::BuildImportReview(with_new,removed);
    const auto applied_removed=crescent::ApplyImportChoices(with_new,removed,crescent::DefaultImportChoices(review_removed));
    std::set<std::string> kept_removed;
    if(!applied_removed.empty()) for(const auto& v:*applied_removed.FindList("nodes")) kept_removed.insert(*v.GetDict().FindString("id"));
    check(!applied_removed.empty() && !kept_removed.contains(id(23)) && kept_removed.contains(id(20)) &&
          !crescent::ImportRowsThatCome(review_removed,crescent::DefaultImportChoices(review_removed)).contains(id(23)),
          "what is new inside a removed folder stays out");
  }
  // A source whose ids change from one reading to the next (a browser's session
  // ids): what was left out is matched by the page's address and the folder's name.
  {
    auto reading=[&](int tab,int group,int grouped,const char* keep="https://k.example/keep") {
      base::DictValue lib;lib.Set("version",1);lib.Set("source_token","t");
      base::ListValue sp;{base::DictValue s;s.Set("id",s1);s.Set("name","Window");s.Set("icon","🪟");sp.Append(std::move(s));}
      lib.Set("spaces",std::move(sp));
      base::ListValue ns;
      ns.Append(node(tab,"",s1,"tab","today","Loose","https://k.example/a"));
      ns.Append(node(group,"",s1,"folder","today","Group"));
      ns.Append(node(grouped,id(group),s1,"tab","today","Inside","https://k.example/b"));
      ns.Append(node(tab+3,"",s1,"tab","today","Kept",keep));
      lib.Set("nodes",std::move(ns));lib.Set("issues",base::ListValue());lib.Set("extensions",base::ListValue());
      return lib;
    };
    const auto first_reading=reading(80,81,82);
    crescent::ImportChoices left;
    left.nodes={id(80),id(81)};
    const auto stored_reading=crescent::ApplyImportChoices(first_reading,{},left);
    const auto second_reading=reading(90,91,92,"https://k.example/new");
    const auto review_second=crescent::BuildImportReview(second_reading,stored_reading);
    const auto& rows=review_second.spaces[0].today;
    check(rows.size()==4 && rows[0].state==crescent::ImportRowState::kLeftOutBefore &&
          rows[1].state==crescent::ImportRowState::kLeftOutBefore && rows[2].state==crescent::ImportRowState::kLeftOutBefore &&
          rows[3].state==crescent::ImportRowState::kNew,"left-out pages and folders are found again under new ids");
    const auto reapplied_reading=crescent::ApplyImportChoices(second_reading,stored_reading,crescent::DefaultImportChoices(review_second));
    check(!reapplied_reading.empty() && reapplied_reading.FindList("nodes")->size()==1,"they stay out");
    // A reading that lacks what was left out doesn't forget it.
    base::DictValue gap=reading(95,96,97);
    gap.Set("nodes",base::ListValue());
    gap.FindList("nodes")->Append(node(99,"",s1,"tab","today","Other","https://k.example/other"));
    const auto after_gap=crescent::ApplyImportChoices(gap,stored_reading,crescent::DefaultImportChoices(crescent::BuildImportReview(gap,stored_reading)));
    check(!after_gap.empty() && !crescent::ImportLeftOutChanged(stored_reading,after_gap),"a reading without them keeps the record");
    // Bookmarks left out stay left out when a reading has none.
    const auto stored_no_bookmarks2=crescent::ApplyImportChoices(library,{},no_bookmarks);
    auto without_any=library.Clone();
    base::ListValue kept_only;
    for(const auto& v:*without_any.FindList("nodes")) if(*v.GetDict().FindString("category")!="bookmark") kept_only.Append(v.Clone());
    without_any.Set("nodes",std::move(kept_only));
    const auto review_none=crescent::BuildImportReview(without_any,stored_no_bookmarks2);
    check(review_none.bookmarks_left_out_before && !crescent::DefaultImportChoices(review_none).bookmarks,
          "bookmarks left out stay left out when a reading has none");
    // An open tab now pinned isn't a duplicate; one that is pinned already is.
    base::DictValue t0;t0.Set("version",1);t0.Set("source_token","t");
    base::ListValue sp0;{base::DictValue s;s.Set("id",s1);s.Set("name","Work");sp0.Append(std::move(s));}
    t0.Set("spaces",std::move(sp0));
    base::ListValue n0;
    n0.Append(node(100,"",s1,"tab","today","Was open","https://t.example/open"));
    n0.Append(node(101,"",s1,"tab","saved","Pinned","https://t.example/pinned"));
    t0.Set("nodes",std::move(n0));t0.Set("issues",base::ListValue());t0.Set("extensions",base::ListValue());
    const auto stored_t0=crescent::ApplyImportChoices(t0,{},{});
    base::DictValue t1=t0.Clone();
    base::ListValue n1;
    n1.Append(node(110,"",s1,"tab","saved","Now pinned","https://t.example/open"));
    n1.Append(node(111,"",s1,"tab","today","Open again","https://t.example/pinned"));
    t1.Set("nodes",std::move(n1));
    const auto review_t1=crescent::BuildImportReview(t1,stored_t0);
    check(review_t1.spaces[0].pinned.size()==1 && review_t1.spaces[0].pinned[0].state==crescent::ImportRowState::kNew &&
          review_t1.spaces[0].today.size()==1 && review_t1.spaces[0].today[0].state==crescent::ImportRowState::kDuplicate,
          "a page pinned since it was an open tab comes; an open tab of a pin is a duplicate");
    // What an earlier import brought keeps its Space when the source moves it into a Space left out.
    base::DictValue moved_space=t0.Clone();
    base::ListValue sp1;
    for(const auto& [space,name]:{std::pair{s1,"Work"},std::pair{s2,"New"}}) {base::DictValue s;s.Set("id",space);s.Set("name",name);sp1.Append(std::move(s));}
    moved_space.Set("spaces",std::move(sp1));
    base::ListValue n2;
    n2.Append(node(100,"",s2,"tab","today","Was open","https://t.example/open"));
    n2.Append(node(101,"",s1,"tab","saved","Pinned","https://t.example/pinned"));
    moved_space.Set("nodes",std::move(n2));
    crescent::ImportChoices leave_new;leave_new.spaces={s2};
    const auto kept_space=crescent::ApplyImportChoices(moved_space,stored_t0,leave_new);
    std::string space_of_open;
    if(!kept_space.empty()) for(const auto& v:*kept_space.FindList("nodes")) if(*v.GetDict().FindString("id")==id(100)) space_of_open=*v.GetDict().FindString("space_id");
    check(space_of_open==s1,"an item an earlier import brought stays in its Space");
  }
  if(pass) std::cout<<"IMPORT_REVIEW_PASS\n";
  return pass;
}

// An Arc Space keeps its look (browser_import.cc ArcSpaceLook): an Afterglow look of its own from Arc's background, in its light or dark, with its noise as grain,
// drawn so once the Space is made. Synthetic Spaces only.
bool CheckArcSpaceLooks() {
  bool pass=true;
  auto check=[&](bool ok,const std::string& what){ if(!ok){std::cerr<<"ARC_LOOKS_FAIL "<<what<<'\n';pass=false;} return ok; };
  auto rgb=[](double r,double g,double b){
    return base::StringPrintf(R"({"alpha":1,"red":%g,"green":%g,"blue":%g,"colorSpace":"extendedSRGB"})",r,g,b);
  };
  // A windowTheme whose background is `kind` ("blendedGradient" or "blendedSingleColor") with `body`.
  auto background=[](const std::string& appearance,const std::string& kind,const std::string& body){
    return R"({"background":{"single":{"_0":{"contentOverBackgroundAppearance":")"+appearance+
        R"(","isVibrant":true,"style":{"color":{"_0":{")"+kind+R"(":{"_0":)"+body+"}}}}}}}}";
  };
  const std::vector<std::pair<std::string,std::string>> themes={
    {"Three",background("light","blendedGradient","{\"baseColors\":["+rgb(1,0,0)+","+rgb(0,1,0)+","+rgb(0,0,1)+
        R"(],"modifiers":{"intensityFactor":0.8,"noiseFactor":0.35},"translucencyStyle":"light"})")},
    {"Base",background("dark","blendedSingleColor","{\"baseColor\":"+rgb(0.5,0.25,0.75)+R"(,"modifiers":{"noiseFactor":1.7}})")},
    {"List",background("system","blendedSingleColor","{\"baseColors\":["+rgb(0,0,0)+"]}")},
    {"Wrapped",background("light","blendedSingleColor","{\"color\":{\"_0\":"+rgb(1,1,1)+R"(},"modifiers":{"noiseFactor":-0.5}})")},
    {"Palette only","{\"primaryColorPalette\":{\"midTone\":"+rgb(0.2,0.4,0.6)+"}}"},
    {"Pastel",background("light","blendedGradient","{\"baseColors\":["+rgb(0.96,0.85,0.8)+","+rgb(0.85,0.88,0.97)+
        R"(],"modifiers":{"intensityFactor":0.76,"noiseFactor":0}})")},
    {"Night",background("dark","blendedSingleColor","{\"color\":"+rgb(0.45,0.2,0.6)+
        R"(,"modifiers":{"intensityFactor":0.59,"noiseFactor":0.1},"translucencyStyle":"light"})")},
    {"Theme's grain",background("dark","blendedSingleColor","{\"color\":"+rgb(0.45,0.2,0.6)+R"(,"modifiers":{"noiseFactor":0.2}})")},
    // Display P3 is converted to sRGB; a gradient of four keeps its ends and its middle; an empty colour does not hide the next name's.
    {"P3",background("dark","blendedSingleColor",R"({"color":{"alpha":1,"red":0.8,"green":0.4,"blue":0.2,"colorSpace":"displayP3"}})")},
    {"Four",background("light","blendedGradient","{\"baseColors\":["+rgb(1,0,0)+","+rgb(0,1,0)+","+rgb(0,0,1)+","+rgb(1,1,1)+"]}")},
    {"Empty first",background("dark","blendedSingleColor","{\"color\":{},\"baseColor\":"+rgb(0.5,0.25,0.75)+"}")},
  };
  std::string list;
  for(size_t i=0;i<themes.size();++i) {
    const std::string id="space-"+base::NumberToString(i);
    if(!list.empty()) list+=",";
    list+="\""+id+"\",{\"id\":\""+id+"\",\"title\":\""+themes[i].first+"\",\"profile\":{\"default\":true},\"customInfo\":{\"windowTheme\":"+themes[i].second+"}}";
  }
  const auto snapshot=base::JSONReader::Read(R"({"browser":"Arc","profiles":[{"key":"Default","name":"Personal"}],)"
      R"("arc":{"version":1,"sidebar":{"containers":[{"global":{}},{"items":[],"spaces":[)"+list+"]}]}}}",base::JSON_PARSE_RFC);
  if(!check(snapshot && snapshot->is_dict(),"the snapshot reads")) return false;
  const auto result=crescent::NormalizeBrowserImport(snapshot->GetDict(),"fixture-instance");
  const auto* profiles=result.document.FindList("profiles");
  if(!check(result.error.empty() && profiles && profiles->size()==1,"one library: "+result.error)) return false;
  const auto& library=(*profiles)[0].GetDict();
  check(crescent::IsValidImportedLibrary(library),"a valid library");
  std::map<std::string,const base::DictValue*> by_name;
  for(const auto& value:*library.FindList("spaces")) by_name[*value.GetDict().FindString("name")]=&value.GetDict();
  if(!check(by_name.size()==themes.size(),"every Space")) return false;
  auto dict=[](std::string_view json)->base::DictValue {
    auto value=base::JSONReader::Read(json,base::JSON_PARSE_RFC);
    CHECK(value && value->is_dict());
    return std::move(value->GetDict());
  };
  auto text=[](const base::DictValue* d,const char* key){ const auto* v=d?d->FindString(key):nullptr; return v?*v:std::string(); };
  auto look_is=[&](const std::string& name,std::string_view expected) {
    const auto* look=by_name[name]->FindDict("look");
    check(look && *look==dict(expected),name+" has the look "+std::string(expected)+", not "+(look?look->DebugString():"none"));
    check(by_name[name]->FindInt(crescent::kImportOldDefaultsKey)==crescent::kCalmerDefaultsVersion,name+" says its look writes every value out");
  };
  // Three colours: top, middle, bottom. The record keeps Arc's first two, as before.
  look_is("Three",R"({"theme":"afterglow","custom1":"#ff0000","custom3":"#00ff00","custom2":"#0000ff","scheme":"light","grain":35})");
  check(text(by_name["Three"],"color")=="#FF0000" && text(by_name["Three"],"color2")=="#00FF00","Three keeps its colours");
  // One colour, under each name it may have; noise outside 0..1 is held to it; a word that is neither light nor dark says nothing.
  look_is("Base",R"({"theme":"afterglow","custom1":"#8040bf","scheme":"dark","grain":100})");
  check(text(by_name["Base"],"color")=="#8040BF" && !by_name["Base"]->FindString("color2"),"Base's colour");
  look_is("List",R"({"theme":"afterglow","custom1":"#000000"})");
  look_is("Wrapped",R"({"theme":"afterglow","custom1":"#ffffff","scheme":"light","grain":0})");
  // No background this reads: the colour as before, and no look.
  check(text(by_name["Palette only"],"color")=="#336699" && !by_name["Palette only"]->FindDict("look") &&
        !by_name["Palette only"]->Find(crescent::kImportOldDefaultsKey),"a palette alone is a colour, not a look");
  look_is("Pastel",R"({"theme":"afterglow","custom1":"#f5d9cc","custom2":"#d9e0f7","scheme":"light","grain":0})");
  look_is("Night",R"({"theme":"afterglow","custom1":"#733399","scheme":"dark","grain":10})");
  look_is("Theme's grain",R"({"theme":"afterglow","custom1":"#733399","scheme":"dark","grain":20})");
  look_is("P3",R"({"theme":"afterglow","custom1":"#db5e1f","scheme":"dark"})");
  look_is("Four",R"({"theme":"afterglow","custom1":"#ff0000","custom3":"#0000ff","custom2":"#ffffff","scheme":"light"})");
  look_is("Empty first",R"({"theme":"afterglow","custom1":"#8040bf","scheme":"dark"})");
  // The review shows the look it came with.
  const auto review=crescent::BuildImportReview(library,base::DictValue());
  check(review.spaces.size()==themes.size() && !review.spaces[5].look.empty() && review.spaces[4].look.empty(),"the review has each look");
  // The Spaces made: each look kept, what is Afterglow's own let go, and drawn in Arc's light or dark whatever the computer's is.
  const auto organization=crescent::BuildImportedOrganization(library);
  std::map<std::string,const base::DictValue*> made;
  if(const auto* registry=organization.registry.FindList("spaces"))
    for(const auto& value:*registry) made[*value.GetDict().FindString("name")]=&value.GetDict();
  if(!check(made.size()==themes.size(),"every Space is made")) return false;
  check(made["Night"]->FindDict("look") && *made["Night"]->FindDict("look")==*by_name["Night"]->FindDict("look"),"Night's look is kept");
  check(made["Theme's grain"]->FindDict("look") &&
        *made["Theme's grain"]->FindDict("look")==dict(R"({"theme":"afterglow","custom1":"#733399","scheme":"dark"})"),
        "a grain that is Afterglow's own follows the theme");
  check(!made["Palette only"]->FindDict("look") && text(made["Palette only"],"color")=="#336699","the palette's colour is the Space's");
  const auto pastel=crescent::SpaceLookSettings(*made["Pastel"],crescent::AppearanceMode::kSpectrum);
  const auto night=crescent::SpaceLookSettings(*made["Night"],crescent::AppearanceMode::kSpectrum);
  if(check(pastel && night,"the looks are looks")) {
    const auto light=crescent::ResolveTheme(*pastel,/*system_dark=*/true);
    check(light.theme==crescent::Theme::kAfterglow && !light.dark && crescent::themecolor::Luminance(light.sidebar_top)>0.5,
          "a light pastel Arc Space is light on a dark computer");
    check(light.grain_alpha==0,"with no grain");
    const auto dark=crescent::ResolveTheme(*night,/*system_dark=*/false);
    check(dark.dark && crescent::themecolor::Luminance(dark.sidebar_top)<0.1,"a dark Arc Space is dark on a light computer");
    check(night->grain()==10 && dark.grain_alpha==10*255*26/(100*100),"with Arc's noise as its grain");
  }
  if(pass) std::cout<<"ARC_SPACE_LOOKS_PASS\n";
  return pass;
}
}  // namespace

// BEGIN import-default-smoke (docs/plans/onboarding-first-pull.md part B; import_default_policy.h). Uses only <import_default_policy.h> and the standard library: tools/check-policy-smokes.sh compiles exactly this block on a computer with no Chromium.
namespace import_default_smoke {
namespace id = ::crescent::import_default;

struct Checks {
  bool pass = true;
  void operator()(bool ok, const char* what) {
    if (!ok) {
      std::cerr << "FAIL " << what << '\n';
      pass = false;
    }
  }
};

id::Candidate Source(const char* token, bool eligible = true, bool skipped = false) {
  id::Candidate candidate;
  candidate.token = token;
  candidate.eligible = eligible;
  candidate.skipped = skipped;
  return candidate;
}

// Which source takes Default, and when Default is used at all.
bool CheckImportDefaultPlanning() {
  Checks check;
  id::Setup first_setup;
  first_setup.welcome_run = true;
  id::ProfileFacts clean;
  check(id::IsPristine(clean), "a Default with nothing of the person's is pristine");
  clean.spaces = 1;
  check(id::IsPristine(clean), "one Space the browser made is still pristine");
  auto dirty = [&](auto change) {
    id::ProfileFacts facts = clean;
    change(facts);
    return !id::IsPristine(facts);
  };
  check(dirty([](id::ProfileFacts& f) { f.spaces = 2; }), "a second Space is not pristine");
  check(dirty([](id::ProfileFacts& f) { f.first_space_untouched = false; }), "a Space the person changed is not pristine");
  check(dirty([](id::ProfileFacts& f) { f.folders = 1; }), "a folder (other than the local Welcome folder) is not pristine");
  check(dirty([](id::ProfileFacts& f) { f.pins = 1; }), "a pin is not pristine");
  check(dirty([](id::ProfileFacts& f) { f.favorites = 1; }), "a Favorite is not pristine");
  check(dirty([](id::ProfileFacts& f) { f.bookmarks = 1; }), "a bookmark is not pristine");
  check(dirty([](id::ProfileFacts& f) { f.extensions = 1; }), "an extension is not pristine");
  check(dirty([](id::ProfileFacts& f) { f.has_import_library = true; }), "an imported library is not pristine");
  check(dirty([](id::ProfileFacts& f) { f.readable = false; }), "a registry that does not read is not pristine");
  check(dirty([](id::ProfileFacts& f) { f.regular = false; }), "a private or Guest Profile is never Default");

  // The first eligible, not-skipped source takes Default; it is reserved at once.
  id::State state;
  id::Decision first = id::Decide(state, first_setup, true, Source("arc-1"));
  check(first.target == id::Target::kDefaultInPlace && first.next.phase == id::Phase::kReserved && first.next.token == "arc-1", "the first eligible source is imported into Default and reserved");
  check(id::Decide(state, first_setup, true, Source("arc-1", false)).target == id::Target::kNewProfile, "a source with nothing left to bring does not take Default");
  check(id::Decide(state, first_setup, true, Source("arc-1", true, true)).target == id::Target::kNewProfile, "a source the person unticked does not take Default");
  check(id::Decide(state, first_setup, true, Source("arc-1", false)).next == state, "and the reservation stays free for the next one");
  id::Decision second = id::Decide(first.next, first_setup, true, Source("arc-2"));
  check(second.target == id::Target::kNewProfile && second.next == first.next, "the second source becomes a new Profile, as before, and Default stays reserved");
  check(id::Decide(first.next, first_setup, false, Source("arc-1")).target == id::Target::kDefaultInPlace, "a retry of the reserved source goes back in place, even though Default changed meanwhile");
  state = id::Committed(first.next);
  check(state.phase == id::Phase::kCommitted && id::Decide(state, first_setup, false, Source("arc-1")).target == id::Target::kDefaultInPlace, "the committed source is updated in place later");
  check(id::Decide(state, first_setup, false, Source("chrome-1")).target == id::Target::kNewProfile, "a later source is a new Profile");
  // Only genuine first setup, only while Default is untouched.
  check(id::Decide(id::State(), id::Setup{false, false}, true, Source("a")).target == id::Target::kNewProfile, "a sheet opened from Settings never uses Default");
  check(id::Decide(id::State(), id::Setup{true, true}, true, Source("a")).target == id::Target::kNewProfile, "Welcome reopened after setup never uses Default");
  check(id::Decide(id::State(), first_setup, false, Source("a")).target == id::Target::kNewProfile, "a Default with things of the person's is never imported into");
  check(id::Decide(id::State(), first_setup, true, Source("")).target == id::Target::kNewProfile, "a source with no token is never imported in place");
  // Default keeps its sign-in, Hub id, import journal and Welcome prefs.
  for (const std::string_view kept : id::kKeptPrefs) check(!id::WritesPref(kept), "an in-place import never writes a pref Default keeps");
  for (const std::string_view written : id::kWrittenPrefs) check(id::WritesPref(written), "the prefs an in-place import writes are listed");
  check(!id::WritesPref("crescent.profile_id") && !id::WritesPref("crescent.import_jobs"), "the Hub id and the journal are Default's own and stay");
  return check.pass;
}

// A failure, a retry and Undo, on the Hub route and the local route (the commit is the same; only what is published after it differs).
bool CheckImportDefaultFailureRetryUndo() {
  Checks check;
  id::Setup first_setup;
  first_setup.welcome_run = true;
  for (const char* route : {"hub", "local"}) {
    const std::string at = std::string(" (") + route + " route)";
    // The failure after every step is undone, and Default is never made ephemeral or omitted.
    for (const id::Step step : id::kSteps) {
      const id::Rollback rollback = id::RollbackAfter(step);
      check(rollback.state_none && !rollback.make_ephemeral, ("a failure after any step gives the reservation up and never makes Default ephemeral" + at).c_str());
      check(rollback.open_gate == (step >= id::Step::kGated), ("Default is readable and publishable again after a rollback" + at).c_str());
      check(rollback.restore_organization == (step >= id::Step::kOrganizationWritten) && rollback.drop_journal_entry == rollback.restore_organization, ("what was written is put back" + at).c_str());
      check(rollback.remove_bookmarks == (step >= id::Step::kBookmarksStarted), ("bookmarks are removed once their step began: some may have been added before a later operation failed" + at).c_str());
    }
    check(id::RollbackAfter(std::nullopt) == id::Rollback(), ("a failure before anything changes nothing" + at).c_str());
    check(!id::MarksEphemeralOnFailure(id::Target::kDefaultInPlace) && id::MarksEphemeralOnFailure(id::Target::kNewProfile), ("only a new Profile is made ephemeral by a failed save" + at).c_str());
    // Nothing is published before the last step: on the Hub route the library is published under the existing hosting id only after the commit.
    check(!id::PublishableAfter(id::Step::kPrefsSaved) && !id::PublishableAfter(id::Step::kCommitSaved) && id::PublishableAfter(id::Step::kReleased), ("Default is published only after the commit" + at).c_str());
    check(!id::MayRelease(id::Step::kPrefsSaved) && id::MayRelease(id::Step::kCommitSaved) && id::MayRelease(id::Step::kReleased), ("the gate opens only once the committed state is on disk" + at).c_str());
    check(id::NeedsRecovery(id::Phase::kReserved, false) && !id::NeedsRecovery(id::Phase::kReserved, true) && !id::NeedsRecovery(id::Phase::kCommitted, false) && !id::NeedsRecovery(id::Phase::kNone, false),
          ("a reservation left on disk with no import running is rolled back when the Profile starts, and a finished import never is" + at).c_str());
    check(id::Gated(id::Step::kGated) && id::Gated(id::Step::kPrefsSaved) && !id::Gated(id::Step::kReleased) && !id::Gated(id::Step::kCaptured), ("Default is held back from sync between the gate and the release" + at).c_str());
    // Fail, roll back, retry: the same source takes Default again.
    id::State state = id::Decide(id::State(), first_setup, true, Source("arc-1")).next;
    check(state.phase == id::Phase::kReserved, ("reserved before the commit" + at).c_str());
    state = id::RolledBack(state);
    check(state == id::State() && id::Decide(state, first_setup, true, Source("arc-1")).target == id::Target::kDefaultInPlace, ("after the rollback the retry takes Default again" + at).c_str());
    check(id::Decide(state, first_setup, true, Source("arc-2")).next.token == "arc-2", ("or another source does, if the person left the first one out this time" + at).c_str());
    state = id::Committed(id::Decide(state, first_setup, true, Source("arc-1")).next);
    check(state.phase == id::Phase::kCommitted, ("committed after the last step" + at).c_str());
  }
  // Undo: what the import added goes; what the person changed or made since stays; the registry is never left empty.
  id::UndoRecord record;
  record.token = "arc-1";
  record.name_before = "Your Crescent";
  record.name_imported = "Work";
  record.icon_before = "";
  record.icon_imported = "briefcase";
  record.spaces_added = {"s1", "s2"};
  record.folders_added = {"f1"};
  record.bookmarks_added = {"b1", "b2"};
  record.icon_pages = {"https://a.test/", "https://b.test/"};
  record.logins_added = 2;
  id::NowFacts now;
  now.name = "Work";
  now.icon = "briefcase";
  now.spaces = {"s1", "s2"};
  now.folders = {"f1"};
  now.bookmarks = {"b1", "b2"};
  id::UndoPlan plan = id::PlanUndo(record, now);
  check(plan.restore_name && plan.restore_icon, "Undo puts the name and the icon back");
  check(plan.remove_spaces == now.spaces && plan.remove_folders == now.folders && plan.remove_bookmarks == now.bookmarks, "Undo removes the Spaces, folders and bookmarks the import added");
  check(plan.reinitialize_registry, "with no Space left Default gets its starter Home again");
  check(plan.remove_icon_pages == record.icon_pages && plan.logins_kept == 2 && plan.forget_library && plan.forget_journal && plan.state_none,
        "every page icon the import stored is removed one by one, the saved passwords stay and are counted, the library and the journal entry are cleared, and Default is free to be imported into again");
  now.name = "My own name";
  now.icon = "star";
  now.spaces = {"s1", "mine"};
  now.folders = {"f1", "mine-folder"};
  now.bookmarks = {"b2", "my-bookmark"};
  plan = id::PlanUndo(record, now);
  check(!plan.restore_name && !plan.restore_icon, "a name or icon the person changed since stays");
  check(plan.remove_spaces == std::vector<std::string>{"s1"} && plan.remove_folders == std::vector<std::string>{"f1"} && plan.remove_bookmarks == record.bookmarks_added, "Spaces and folders are removed only where still there; bookmarks by the RECORDED ids (the model's own mark check keeps the person's)");
  check(!plan.reinitialize_registry, "a Space the person made since keeps the registry as it is");
  now.spaces = {"gone-already"};
  check(id::PlanUndo(record, now).remove_spaces.empty(), "a Space that is already gone is not removed twice");
  return check.pass;
}

// Undo after the person went on using Default: starter organisation back, later work kept or moved out of the way.
bool CheckUndoKeepsLaterWork() {
  Checks check;
  id::UndoRecord record;
  record.token = "arc-1";
  record.spaces_added = {"s1", "s2"};
  record.folders_added = {"f1", "f2"};
  record.starter_space = "home";
  id::LayoutNow now;
  now.spaces = {"s1", "s2"};
  now.welcome_space = "s1";
  // f1, f2 imported; "w" the Welcome folder (re-homed in s1); "mine" the person's own folder in s2; "nest" theirs inside imported f1.
  now.folders = {{"w", "s1", "", true}, {"f1", "s1", "", false}, {"nest", "s1", "f1", false}, {"f2", "s2", "", false}, {"mine", "s2", "", false}};
  id::LayoutPlan plan = id::PlanUndoLayout(record, now);
  check(plan.restore_starter && plan.home == "home" && !plan.new_home, "the starter Home is put back at the front");
  check(plan.remove_spaces == now.spaces && plan.remove_folders == std::vector<std::string>({"f1", "f2"}), "the imported Spaces and folders go");
  const id::FolderMove w{"w", "home", ""}, mine{"mine", "home", ""}, nest{"nest", "home", ""};
  check(std::find(plan.moves.begin(), plan.moves.end(), w) != plan.moves.end(), "the Welcome folder goes back to the starter Space, at the top level");
  check(std::find(plan.moves.begin(), plan.moves.end(), mine) != plan.moves.end(), "a folder the person made in an imported Space is moved out of the way into the starter Space, not deleted");
  check(std::find(plan.moves.begin(), plan.moves.end(), nest) != plan.moves.end(), "and so is one they nested in an imported folder (its Space is removed too)");
  check(plan.rehome_welcome_refs, "Welcome's references (its Space, its pending pins) follow the folder");
  // A Space and a folder of the person's own, made after the import, stay.
  now.spaces = {"s1", "s2", "my-space"};
  now.folders = {{"w", "s1", "", true}, {"f1", "s1", "", false}, {"nest2", "my-space", "f1", false}, {"keep", "my-space", "", false}};
  plan = id::PlanUndoLayout(record, now);
  check(plan.remove_spaces == std::vector<std::string>({"s1", "s2"}) && std::find(plan.remove_spaces.begin(), plan.remove_spaces.end(), "my-space") == plan.remove_spaces.end(), "a Space the person made stays");
  check(std::find(plan.moves.begin(), plan.moves.end(), id::FolderMove{"nest2", "my-space", ""}) != plan.moves.end(), "a folder of theirs inside an imported folder goes to the top of its own Space");
  check(std::none_of(plan.moves.begin(), plan.moves.end(), [](const id::FolderMove& m) { return m.id == "keep"; }), "a folder of theirs in their own Space is left alone");
  // No starter recorded (Default had no Space yet) and nothing of the person's left: Default gets a new Home.
  record.starter_space.clear();
  now.spaces = {"s1", "s2"};
  now.folders = {{"w", "s1", "", true}};
  plan = id::PlanUndoLayout(record, now);
  check(plan.new_home && plan.home.empty() && !plan.restore_starter, "with no starter and nothing of theirs left, a new Home is made");
  now.spaces = {"s1", "mine"};
  plan = id::PlanUndoLayout(record, now);
  check(!plan.new_home && plan.home == "mine", "with a Space of theirs left, the Welcome folder goes there");
  // Already undone, or nothing imported is left: nothing to do twice.
  now.spaces = {"home"};
  now.folders = {{"w", "home", "", true}};
  now.welcome_space = "home";
  record.starter_space = "home";
  plan = id::PlanUndoLayout(record, now);
  check(plan.remove_spaces.empty() && plan.remove_folders.empty() && plan.moves.empty() && !plan.restore_starter && !plan.rehome_welcome_refs, "undoing twice changes nothing");
  return check.pass;
}

// The Welcome folder lands in the first imported Space, at the top, and that Space is selected.
bool CheckWelcomeFolderTarget() {
  Checks check;
  check(id::WelcomeSpace({"imported-first", "imported-second", "imported-third"}) == "imported-first", "the Welcome folder goes to the first imported Space");
  check(id::WelcomeSpace({"home"}) == "home" && id::WelcomeSpace({}).empty(), "with no import it is the Home Space, and with no Space there is no target");
  const std::vector<id::FolderRef> imported = {{"a", "imported-first"}, {"b", "imported-first"}, {"c", "imported-second"}, {"welcome", "imported-first"}};
  const std::vector<id::FolderRef> top = id::WelcomeFolderFirst(imported, "welcome");
  check(top.size() == 4 && top[0].id == "welcome" && top[1].id == "a" && top[2].id == "b" && top[3].id == "c", "folder creation appends, so the Welcome folder is moved to the top of the list and the others keep their order");
  check(id::WelcomeFolderFirst(imported, "missing") == imported, "a folder that is not there changes nothing");
  check(id::WelcomeFolderFirst(top, "welcome") == top, "and one already on top stays");
  check(id::SpaceToSelect("imported-first", "home") == "imported-first" && id::SpaceToSelect("", "home") == "home", "the Welcome Space is selected before the guide opens");
  return check.pass;
}
// What Undo takes out of the stores: only what is still what the import wrote; and the receipt waits for the bookmarks.
bool CheckUndoKeepsLaterReplacements() {
  Checks check;
  const id::IconEntry written{"https://example.com/page", "https://example.com/favicon.ico", "aaaa"};
  const std::string text = id::IconEntryText(written);
  const auto parsed = id::ParseIconEntry(text);
  check(parsed && *parsed == written, "an icon entry says the page, the icon written for it and a fingerprint of its bytes, and reads back");
  const std::string unit(1, id::kEntryUnit);
  check(!id::ParseIconEntry("https://example.com/page") && !id::ParseIconEntry("https://example.com/page" + unit + "https://example.com/favicon.ico") && !id::ParseIconEntry(unit + "x" + unit + "y") &&
            !id::ParseIconEntry("x" + unit + "y" + unit) && !id::ParseIconEntry("x" + unit + unit + "z") && !id::ParseIconEntry("x" + unit + "y" + unit + "z" + unit + "w"),
        "an entry that does not say what was written (the older form with no fingerprint, or a malformed one) cannot be checked, so it stays");
  check(id::IconRemovable(written, id::IconNow{"https://example.com/favicon.ico", "aaaa"}), "the icon the page still has (same address, same bytes) is the one the import wrote: removed");
  check(!id::IconRemovable(written, id::IconNow{"https://example.com/new-icon.png", "aaaa"}), "an icon at another address is the person's: kept");
  check(!id::IconRemovable(written, id::IconNow{"https://example.com/favicon.ico", "bbbb"}), "a refreshed icon at the SAME address, with other bytes, is the person's: kept");
  check(!id::IconRemovable(written, std::nullopt), "a page with no icon has nothing to remove");
  const id::IconEntry unchecked{"https://example.com/page", "https://example.com/favicon.ico", ""};
  check(!id::IconRemovable(unchecked, id::IconNow{"https://example.com/favicon.ico", ""}), "an entry with no fingerprint is never removed");
  // Saved passwords are never taken out: Undo plans none, and only says how many it kept.
  id::UndoRecord with_logins;
  with_logins.logins_added = 3;
  check(id::PlanUndo(with_logins, id::NowFacts{}).logins_kept == 3 && id::PlanUndo(id::UndoRecord{}, id::NowFacts{}).logins_kept == 0, "Undo counts the saved passwords the import added and keeps them");
  check(id::KeptLoginsNote(0).empty() && id::KeptLoginsNote(1) == "1 saved password from the import was kept. You can remove it in Settings \u203a Passwords." && id::KeptLoginsNote(3) == "3 saved passwords from the import were kept. You can remove them in Settings \u203a Passwords.",
        "Undo says how many imported passwords it kept and where to remove them");
  check(id::StoreStepConfirmed(id::StoreAnswer::kNoEntries) && id::StoreStepConfirmed(id::StoreAnswer::kEntryGone), "nothing recorded, or a store that answered with the entry gone, is done");
  check(!id::StoreStepConfirmed(id::StoreAnswer::kUnavailable) && !id::StoreStepConfirmed(id::StoreAnswer::kEntryStill), "an unavailable store, or an entry still there, is retry later: the receipt stays");
  check(id::ReceiptMayClear(true, true), "the receipt is cleared once the bookmarks are gone from disk");
  check(!id::ReceiptMayClear(false, true) && !id::ReceiptMayClear(true, false) && !id::ReceiptMayClear(false, false), "never while the bookmark model had not loaded, or the flush did not confirm: the Profile stays held back and the next start tries again");
  return check.pass;
}
// A first Undo that removed the bookmarks in memory and failed to write the file: the retry still has the recorded ids, requires a successful flush even though the nodes are gone, and the receipt stays until then.
bool CheckBookmarkUndoRetryAfterFailedFlush() {
  Checks check;
  id::UndoRecord record;
  record.token = "arc-1";
  record.bookmarks_added = {"b1", "b2"};
  std::set<std::string> model = {"b1", "b2", "mine"};  // what the bookmark model holds
  int flush_failures_left = 1;
  bool file_has_imported = true;
  // The removal as the browser does it: removes those it finds and carries the import's mark, then ALWAYS flushes; the answer is the flush's.
  auto remove = [&](const std::vector<std::string>& ids) {
    if (ids.empty()) return true;  // (nothing recorded: nothing to flush)
    for (const auto& id : ids) model.erase(id);
    if (flush_failures_left > 0) {--flush_failures_left; return false;}
    file_has_imported = false;
    return true;
  };
  bool receipt_kept = true;
  id::NowFacts now;
  now.bookmarks = {"b1", "b2"};
  bool confirmed = remove(id::PlanUndo(record, now).remove_bookmarks);
  if (id::ReceiptMayClear(true, confirmed)) receipt_kept = false;
  check(!confirmed && receipt_kept && file_has_imported && model == std::set<std::string>{"mine"}, "the first attempt removed the bookmarks in memory, the write failed: the receipt stays");
  // The retry: no node is left to find.
  now.bookmarks = {};
  const id::UndoPlan retry = id::PlanUndo(record, now);
  check(retry.remove_bookmarks == record.bookmarks_added, "the retry removes by the recorded ids, although no node is left to find");
  confirmed = remove(retry.remove_bookmarks);
  if (id::ReceiptMayClear(true, confirmed)) receipt_kept = false;
  check(confirmed && !receipt_kept && !file_has_imported && model.contains("mine"), "the retry flushes again, the file holds the removal, and only then is the receipt cleared; the person's own bookmark stayed");
  return check.pass;
}
}  // namespace import_default_smoke
// END import-default-smoke
int main(int argc,char** argv) {
  base::AtExitManager at_exit;
  base::CommandLine::Init(argc,argv);
  // As in the browser and its utility processes: URL parsing of
  // internationalized host names needs ICU's data.
  CHECK(base::i18n::InitializeICU());
  // Decoding a session with tab groups names their colours from the locale
  // strings (TabGroupVisualData), as the import parser process can.
  crescent::LoadShippedThemesForTesting();  // the names, shades and defaults the browser reads at startup
  base::FilePath exe;
  CHECK(base::PathService::Get(base::DIR_EXE,&exe));
#if BUILDFLAG(IS_WIN)
  const auto locale=exe.AppendASCII("locales").AppendASCII("en-US.pak");
#else
  const auto locale=exe.Append("Crescent Browser Framework.framework/Resources/en.lproj/locale.pak");
#endif
  if(base::PathExists(locale)) ui::ResourceBundle::InitSharedInstanceWithPakPath(locale);
  const auto args=base::CommandLine::ForCurrentProcess()->GetArgs();
  std::string text;
  auto* command=base::CommandLine::ForCurrentProcess();
  if(command->HasSwitch("sources")) return CheckImportSources() ? 0 : 1;
#if BUILDFLAG(IS_WIN)
  if(command->HasSwitch("windows")) return CheckWindowsImport() ? 0 : 1;
#endif
  if(command->HasSwitch("import-default")) return import_default_smoke::CheckImportDefaultPlanning() && import_default_smoke::CheckImportDefaultFailureRetryUndo() && import_default_smoke::CheckUndoKeepsLaterWork() && import_default_smoke::CheckUndoKeepsLaterReplacements() && import_default_smoke::CheckWelcomeFolderTarget() && import_default_smoke::CheckBookmarkUndoRetryAfterFailedFlush() ? 0 : 1;
  if(command->HasSwitch("crescent-export")) return CheckCrescentExport() ? 0 : 1;
  if(command->HasSwitch("review")) return CheckImportReview() && CheckSplitScale() && CheckSplitRows() && CheckSplitFirstTwo() ? 0 : 1;
  if(command->HasSwitch("arc-looks")) return CheckArcSpaceLooks() ? 0 : 1;
  if(command->HasSwitch("snapshot-directory")) {
    auto bytes=crescent::ReadBrowserImportSnapshot(command->GetSwitchValuePath("snapshot-directory"),command->GetSwitchValueASCII("source"),nullptr);
    if(!bytes.error.empty()) {std::cerr<<bytes.error<<'\n';return 3;}
    text=std::move(bytes.json);
  } else {
    // Without a path, the made-up Chrome snapshot this checkout carries.
    if(args.size()>1 || !base::ReadFileToString(args.empty()
          ? base::FilePath::FromUTF8Unsafe(CRESCENT_FIXTURES "/import/chrome-snapshot.json")
          : base::FilePath(args[0]),&text)) return 2;
  }
  auto source=crescent::DecodeBrowserImportSnapshotBytes(text);
  if(!source || !source->is_dict()) return 2;
  const auto original=source->Clone();
  auto result=crescent::NormalizeBrowserImport(source->GetDict(),"fixture-instance");
  if(command->HasSwitch("dump")) {
    // Synthetic fixtures only: the full normalized document.
    if(!result.error.empty()) {std::cerr<<result.error<<'\n';return 1;}
    std::cout<<result.document.DebugString()<<'\n';
    return 0;
  }
  if(command->HasSwitch("organization")) {
    // Synthetic fixtures only: native organization and pin creation order.
    if(!result.error.empty()) {std::cerr<<result.error<<'\n';return 1;}
    base::ListValue out;
    for(const auto& value:*result.document.FindList("profiles")) {
      const auto& library=value.GetDict();
      auto organization=crescent::BuildImportedOrganization(library);
      base::DictValue entry;
      entry.Set("source_profile",*library.FindString("source_profile"));
      entry.Set("registry",std::move(organization.registry));
      entry.Set("folders",std::move(organization.folders));
      entry.Set("profile_icon",organization.profile_icon);
      entry.Set("profile_color",organization.profile_color);
      base::ListValue pinned_splits;
      for(const auto& id:organization.pinned_splits) pinned_splits.Append(id);
      entry.Set("pinned_splits",std::move(pinned_splits));
      base::ListValue pins;
      for(const auto& pin:crescent::PendingImportedPins(library,organization.tab_folder,{})) {
        base::DictValue d;d.Set("id",pin.id);d.Set("space_id",pin.space_id);d.Set("folder_id",pin.folder_id);
        d.Set("title",pin.title);d.Set("custom_name",pin.custom_name);d.Set("favorite",pin.favorite);
        pins.Append(std::move(d));
      }
      entry.Set("pins",std::move(pins));
      // Marking every pin materialized leaves nothing pending.
      auto marked=library.Clone();std::set<std::string> ids;
      for(const auto& n:*marked.FindList("nodes")) ids.insert(*n.GetDict().FindString("id"));
      crescent::MarkImportedMaterialized(marked,ids);
      entry.Set("pending_after_mark",static_cast<int>(crescent::PendingImportedPins(marked,{},{}).size()));
      // After every pin and native folder exists: what the imported list
      // still shows per Space (node ids).
      auto native=library.Clone();std::set<std::string> created;
      for(const auto& pin:crescent::PendingImportedPins(library,organization.tab_folder,{})) created.insert(pin.id);
      created.insert(organization.pinned_splits.begin(),organization.pinned_splits.end());
      if(const auto* folders=entry.FindDict("folders"))
        if(const auto* list=folders->FindList("folders"))
          for(const auto& f:*list) created.insert(*f.GetDict().FindString("id"));
      crescent::MarkImportedMaterialized(native,created);
      base::DictValue catalog;
      for(const auto& space:*library.FindList("spaces")) {
        const auto& sid=*space.GetDict().FindString("id");
        base::ListValue rows;
        const auto page=crescent::BuildImportedCatalogPage(native,sid,0);
        for(const auto& row:page.rows) {
          base::DictValue r;
          r.Set("id",*(*native.FindList("nodes"))[row.node_index].GetDict().FindString("id"));
          r.Set("depth",static_cast<int>(row.depth));
          rows.Append(std::move(r));
        }
        catalog.Set(sid,std::move(rows));
      }
      entry.Set("catalog",std::move(catalog));
      // Re-import of the same source: nothing new, created items stay created.
      size_t added=0;
      auto merged=crescent::MergeImportedLibrary(native,library,&added);
      entry.Set("merge_added",static_cast<int>(added));
      entry.Set("pending_after_merge",merged.empty()?-1:static_cast<int>(crescent::PendingImportedPins(merged,{},{}).size()));
      out.Append(std::move(entry));
    }
    std::cout<<out.DebugString()<<'\n';
    return 0;
  }
  if(command->HasSwitch("summary")) {
    // Counts only: never prints titles, URLs or names.
    if(!result.error.empty()) {std::cerr<<result.error<<'\n';return 1;}
    base::DictValue summary;
    base::ListValue profiles_out;
    for(const auto& value:*result.document.FindList("profiles")) {
      const auto& library=value.GetDict();
      base::DictValue profile;
      profile.Set("source_profile",*library.FindString("source_profile"));
      std::map<std::string,base::DictValue> spaces;
      for(const auto& s:*library.FindList("spaces")) {
        const auto& d=s.GetDict();base::DictValue space;
        space.Set("has_icon",d.FindString("icon")!=nullptr);
        space.Set("has_color",d.FindString("color")!=nullptr);
        spaces.emplace(*d.FindString("id"),std::move(space));
      }
      for(const auto& n:*library.FindList("nodes")) {
        const auto& d=n.GetDict();
        auto it=spaces.find(*d.FindString("space_id"));if(it==spaces.end()) continue;
        const std::string key=*d.FindString("category")+"."+*d.FindString("kind");
        it->second.Set(key,it->second.FindInt(key).value_or(0)+1);
        if(d.FindString("custom_name")) it->second.Set("renamed",it->second.FindInt("renamed").value_or(0)+1);
      }
      base::ListValue spaces_out;for(auto& [id,space]:spaces) spaces_out.Append(std::move(space));
      profile.Set("spaces",std::move(spaces_out));
      base::DictValue reasons;
      for(const auto& i:*library.FindList("issues")) {
        const auto& r=*i.GetDict().FindString("reason");reasons.Set(r,reasons.FindInt(r).value_or(0)+1);
      }
      profile.Set("issues",std::move(reasons));
      profiles_out.Append(std::move(profile));
    }
    summary.Set("profiles",std::move(profiles_out));
    std::cout<<summary.DebugString()<<'\n';
    return 0;
  }
  auto again=crescent::NormalizeBrowserImport(source->GetDict(),"fixture-instance");
  auto check=[](bool b,const char* s){ if(!b) std::cerr<<s<<'\n'; return b; };
  bool pass=check(result.error.empty(),result.error.c_str()) &&
      check(result.document==again.document,"Non-idempotent normalization") &&
      check(*source==original,"Mutated source");
  const auto* profiles=result.document.FindList("profiles");
  size_t expected_profiles=2;
  if(command->HasSwitch("profile-count") && !base::StringToSizeT(command->GetSwitchValueASCII("profile-count"),&expected_profiles)) return 2;
  pass &= check(profiles && profiles->size()==expected_profiles,"Lost empty or second Profile");
  if(!profiles || profiles->size()!=expected_profiles) return 1;
  for(const auto& profile:*profiles) pass &= check(crescent::IsValidImportedLibrary(profile.GetDict()),"Invalid library");
  if(command->HasSwitch("expect-issue")) {
    const auto expected=command->GetSwitchValueASCII("expect-issue");bool found=false;
    for(const auto& p:*profiles) for(const auto& issue:*p.GetDict().FindList("issues"))
      found|=issue.GetDict().FindString("reason") && *issue.GetDict().FindString("reason")==expected;
    pass &= check(found,"Missing explicit source-coverage diagnostic");
  }
  const base::DictValue* populated=nullptr;
  for(const auto& profile:*profiles) if(!profile.GetDict().FindList("nodes")->empty()) populated=&profile.GetDict();
  if(!check(populated!=nullptr,"No imported nodes")) return 1;
  auto corrupted=populated->Clone();
  auto* nodes=corrupted.FindList("nodes");
  pass &= check(nodes && !nodes->empty(),"No imported nodes");
  if(nodes && !nodes->empty()) {
    auto& node=(*nodes)[0].GetDict();
    node.Set("parent_id",*node.FindString("id"));
    pass &= check(!crescent::IsValidImportedLibrary(corrupted),"Accepted cyclic library");
  }
  bool saw_nested=false;
  for(const auto& value:*populated->FindList("nodes")) {
    const auto& node=value.GetDict();
    const auto* parent=node.FindString("parent_id");
    if(parent && !parent->empty()) {
      for(const auto& candidate:*populated->FindList("nodes")) {
        const auto& ancestor=candidate.GetDict();
        if(*ancestor.FindString("id")==*parent && *ancestor.FindString("kind")=="folder") saw_nested=true;
      }
    }
    if(const auto* url=node.FindString("url");url && url->starts_with("javascript:"))
      pass &= check(!node.FindBool("openable").value_or(true),"Imported script became executable");
  }
  if(!command->HasSwitch("snapshot-directory")) pass &= check(saw_nested,"Lost nested folder structure");
  auto different=crescent::NormalizeBrowserImport(source->GetDict(),"another-installation");
  pass &= check(result.document!=different.document,"Source installations merged");
  auto changed_source=original.Clone();
  changed_source.GetDict().FindList("profiles")->front().GetDict().Set("name","Changed source Profile");
  auto changed=crescent::NormalizeBrowserImport(changed_source.GetDict(),"fixture-instance");
  pass &= check(changed.error.empty() && *profiles->front().GetDict().FindString("snapshot_digest")!=
      *changed.document.FindList("profiles")->front().GetDict().FindString("snapshot_digest"),"Changed snapshot matched the previous import receipt");
  auto duplicate=original.Clone();
  auto* inventory=duplicate.GetDict().FindList("profiles");
  inventory->Append((*inventory)[0].Clone());
  pass &= check(!crescent::NormalizeBrowserImport(duplicate.GetDict(),"fixture").error.empty(),"Accepted ambiguous Profile inventory");
  auto edited=populated->Clone();
  for(const auto& n:*edited.FindList("nodes")) if(*n.GetDict().FindString("kind")=="split" && n.GetDict().FindList("source_children")) {
    const auto id=*n.GetDict().FindString("id");
    const auto layout=crescent::ResolveImportedSplit(edited,id);
    if(layout) {
      auto reordered=edited.Clone();
      for(auto& item:*reordered.FindList("nodes")) if(*item.GetDict().FindString("id")==id) {
        auto* factors=item.GetDict().FindDict("layout")->FindList("itemWidthFactors");
        if(factors && factors->size()==4) {std::swap((*factors)[0],(*factors)[2]);std::swap((*factors)[1],(*factors)[3]);}
      }
      const auto reordered_layout=crescent::ResolveImportedSplit(reordered,id);
      pass &= check(reordered_layout && layout->tabs==reordered_layout->tabs && layout->ratio==reordered_layout->ratio && layout->focused==reordered_layout->focused,"Split ratio depended on dictionary pair order");
      base::DictValue registry;registry.Set("version",1);registry.Set("spaces",reordered.FindList("spaces")->Clone());
      for(const auto& child:layout->tabs) {
        for(const auto& candidate:*edited.FindList("nodes")) if(*candidate.GetDict().FindString("id")==child) {
          const auto& child_node=candidate.GetDict();
          crescent::UpdateImportedTab(reordered,child,true,*child_node.FindString("url"),*child_node.FindString("title"),"",*child_node.FindString("space_id"),id,registry);
        }
      }
      pass &= check(crescent::ResolveImportedSplit(reordered,id).has_value(),"Native restore metadata detached saved split children");
    }
  }
  std::string tab_id,tab_parent,tab_category;
  for(const auto& value:*edited.FindList("nodes")) {
    const auto& node=value.GetDict();
    if(*node.FindString("kind")=="tab" && *node.FindString("category")!="bookmark") {
      tab_id=*node.FindString("id");tab_parent=*node.FindString("parent_id");tab_category=*node.FindString("category");
      if(const auto* brought=node.FindString("imported_category")) tab_category=*brought;
      break;
    }
  }
  if(!tab_id.empty()) {
    base::DictValue registry;registry.Set("version",1);registry.Set("spaces",edited.FindList("spaces")->Clone());
    const auto space=*edited.FindList("spaces")->front().GetDict().FindString("id");
    pass &= check(crescent::UpdateImportedTab(edited,tab_id,true,"https://example.com/updated","Renamed pin","🌙",space,tab_parent,registry),"Native pin edit was not recorded");
    pass &= check(!crescent::UpdateImportedTab(edited,tab_id,true,"https://example.com/updated","Renamed pin","🌙",space,tab_parent,registry),"Repeated native state created another revision");
    pass &= check(crescent::UpdateImportedTab(edited,tab_id,false,"","Renamed pin","",space,"",registry),"Unpin did not update saved organization");
    for(const auto& value:*edited.FindList("nodes")) if(*value.GetDict().FindString("id")==tab_id) {
      const auto* brought=value.GetDict().FindString("imported_category");
      pass &= check((brought?*brought:*value.GetDict().FindString("category"))==tab_category,"Unpin lost what the import brought the page as");
    }
    pass &= check(crescent::RemoveImportedNode(edited,tab_id),"Today close did not leave a tombstone");
    pass &= check(!crescent::RemoveImportedNode(edited,tab_id),"Repeated close changed a tombstone");
    pass &= check(!crescent::UpdateImportedTab(edited,tab_id,false,"","Renamed pin","",space,"",registry),"Unpin resurrected a removed imported item");
    pass &= check(crescent::IsValidImportedLibrary(edited),"Native editing corrupted the graph");
  }
  // A Today page an earlier build opened carries the import's title as its name:
  // that is not a name the person gave. A name they gave (in the source, or by
  // renaming the item, opened or not) is the item's "custom_name".
  {
    auto named=populated->Clone();
    const auto space=*named.FindList("spaces")->front().GetDict().FindString("id");
    // Pages of their own: not every fixture has two pages outside its bookmarks.
    const auto add=[&](const std::string& kind,const std::string& category,const std::string& title) {
      const auto id=base::Uuid::GenerateRandomV4().AsLowercaseString();
      base::DictValue n;
      n.Set("id",id);n.Set("source_key","synthetic/"+id);n.Set("parent_id","");n.Set("space_id",space);
      n.Set("kind",kind);n.Set("title",title);n.Set("category",category);
      if(kind=="tab") {n.Set("url","https://synthetic.test/page");n.Set("openable",true);}
      named.FindList("nodes")->Append(std::move(n));
      return id;
    };
    const auto today_id=add("tab","today","Imported title"),saved_id=add("tab","saved","Pinned title"),
        folder_id=add("folder","saved","A folder");
    const auto node=[&](const std::string& id)->base::DictValue* {
      for(auto& value:*named.FindList("nodes")) if(*value.GetDict().FindString("id")==id) return &value.GetDict();
      return nullptr;
    };
    pass &= check(crescent::IsValidImportedLibrary(named),"Synthetic pages made an invalid library");
    pass &= check(crescent::IsImportTitleName(named,today_id,"Imported title"),"Import title taken for a given name");
    pass &= check(!crescent::IsImportTitleName(named,today_id,"My name"),"Another name taken for the import title");
    pass &= check(!crescent::IsImportTitleName(named,saved_id,"Pinned title"),"A pin's title was dropped");
    pass &= check(!crescent::IsImportTitleName(named,"no-such-id","Imported title"),"Unknown item matched");
    pass &= check(!crescent::IsImportTitleName(named,today_id,"") && !crescent::IsImportTitleName(base::DictValue(),today_id,"Imported title"),"Empty input matched");
    node(today_id)->Set("custom_name","Imported title");
    pass &= check(!crescent::IsImportTitleName(named,today_id,"Imported title"),"A source rename was dropped");
    node(today_id)->Remove("custom_name");
    pass &= check(crescent::RenameImportedNode(named,today_id,"Reading list"),"Imported page not renamed");
    const auto* custom=node(today_id)->FindString("custom_name");
    pass &= check(custom && *custom=="Reading list","Renaming an unopened page left its own name behind");
    pass &= check(!crescent::IsImportTitleName(named,today_id,"Reading list"),"A rename here was dropped");
    pass &= check(crescent::RemoveImportedNode(named,today_id) && !crescent::IsImportTitleName(named,today_id,"Reading list"),"Closed page lost its rename");
    pass &= check(crescent::RenameImportedNode(named,folder_id,"Renamed folder") && !node(folder_id)->FindString("custom_name"),"A folder took a page's name field");
    pass &= check(crescent::IsValidImportedLibrary(named),"Renaming corrupted the graph");
  }
  // Exercise the actual catalog projection beyond the former 500-row cutoff.
  // All pages together must expose every eligible identity exactly once.
  {
    auto catalog=populated->Clone();
    const auto space=*catalog.FindList("spaces")->front().GetDict().FindString("id");
    auto make_node=[&](const std::string& kind,const std::string& parent) {
      base::DictValue n;
      n.Set("id",base::Uuid::GenerateRandomV4().AsLowercaseString());
      n.Set("space_id",space);n.Set("parent_id",parent);n.Set("kind",kind);
      n.Set("title","Catalog fixture");n.Set("source_key","catalog-fixture");
      n.Set("category","saved");n.Set("url","https://example.org/catalog");n.Set("openable",true);
      return n;
    };
    base::ListValue collection;
    auto folder=make_node("folder","");const auto folder_id=*folder.FindString("id");
    collection.Append(std::move(folder));collection.Append(make_node("tab",folder_id));
    for(size_t i=0;i<602;++i) collection.Append(make_node("tab",""));
    catalog.Set("nodes",std::move(collection));
    std::set<std::string> seen;
    size_t projected=0;
    for(size_t page=0;page<13;++page) {
      const auto output=crescent::BuildImportedCatalogPage(catalog,space,page);
      pass &= check(output.page==page && output.total==604 && output.rows.size()<=50,"Wrong catalog page bounds");
      for(const auto& row:output.rows) {
        ++projected;
        pass &= check(seen.insert(*(*catalog.FindList("nodes"))[row.node_index].GetDict().FindString("id")).second,"Catalog pagination duplicated an identity");
      }
      if(page==0) pass &= check(output.rows.size()>1 && output.rows[1].depth==1,"Catalog flattened folder depth");
    }
    pass &= check(projected==604 && seen.size()==604,"Catalog hid items beyond 500");
    const auto last=crescent::BuildImportedCatalogPage(catalog,space,std::numeric_limits<size_t>::max());
    pass &= check(last.page==12 && last.rows.size()==4,"Out-of-range page did not clamp to last items");
    auto* list=catalog.FindList("nodes");
    (*list)[0].GetDict().Set("collapsed",true);
    (*list)[2].GetDict().Set("removed",true);
    (*list)[3].GetDict().Set("category","today");
    (*list)[4].GetDict().Set("category","bookmark");
    const auto filtered=crescent::BuildImportedCatalogPage(catalog,space,12);
    pass &= check(filtered.total==600 && filtered.page==11 && filtered.rows.size()==50,"Collapse/Today/bookmark/removal filtering broke pagination");
    const auto other=crescent::BuildImportedCatalogPage(catalog,"another-space",100);
    pass &= check(other.rows.empty() && other.total==0 && other.page==0,"Catalog crossed Spaces");
    (*list)[0].GetDict().Set("parent_id",folder_id);
    pass &= check(crescent::BuildImportedCatalogPage(catalog,space,0).rows.empty(),"Catalog accepted a cyclic graph");
  }
  // Use the actual Chromium serializer/replayer, and ensure only the intended
  // organization fields cross the source-session boundary.
  std::string snss("SNSS\3\0\0\0",8);
  auto append=[&](std::unique_ptr<sessions::SessionCommand> command) {
    const auto bytes=command->Serialize(nullptr);
    snss.append(reinterpret_cast<const char*>(bytes.data()),bytes.size());
  };
  const auto window_id=SessionID::NewUnique(),session_tab_id=SessionID::NewUnique();
  append(sessions::CreateSetWindowTypeCommand(window_id,sessions::SessionWindow::TYPE_NORMAL));
  append(sessions::CreateSetTabWindowCommand(window_id,session_tab_id));
  append(sessions::CreateSetTabIndexInWindowCommand(session_tab_id,0));
  sessions::SerializedNavigationEntry navigation;navigation.set_index(0);
  navigation.set_virtual_url(GURL("https://example.org/session-pin"));navigation.set_title(u"Session pin");
  append(sessions::CreateUpdateTabNavigationCommand(session_tab_id,navigation));
  append(sessions::CreateSetSelectedNavigationIndexCommand(session_tab_id,0));
  append(sessions::CreatePinnedStateCommand(session_tab_id,true));
  append(std::make_unique<sessions::SessionCommand>(255,0));
  const auto projected=crescent::DecodeChromiumSession(snss);
  const auto* windows=projected.FindList("windows");
  pass &= check(windows && windows->size()==1,"Lost native Chromium session window");
  if(windows && windows->size()==1) {
    const auto* tabs=windows->front().GetDict().FindList("tabs");
    pass &= check(tabs && tabs->size()==1 && tabs->front().GetDict().FindBool("pinned").value_or(false) &&
        *tabs->front().GetDict().FindString("url")=="https://example.org/session-pin","Lost pinned session tab");
  }
  // Tab groups, as Chrome writes them: a named, collapsed group and an
  // unnamed one. Replaying them names their colours from locale strings, so
  // this also guards the decoder's dependency on them.
  {
    std::string grouped("SNSS\3\0\0\0",8);
    auto add=[&](std::unique_ptr<sessions::SessionCommand> command) {
      const auto bytes=command->Serialize(nullptr);
      grouped.append(reinterpret_cast<const char*>(bytes.data()),bytes.size());
    };
    const auto window=SessionID::NewUnique();
    add(sessions::CreateSetWindowTypeCommand(window,sessions::SessionWindow::TYPE_NORMAL));
    const auto named=tab_groups::TabGroupId::GenerateNew(),unnamed=tab_groups::TabGroupId::GenerateNew();
    const std::pair<const char*,std::optional<tab_groups::TabGroupId>> pages[]={
        {"https://example.org/a",named},{"https://example.org/b",named},{"https://example.org/c",unnamed},
        {"https://example.org/d",std::nullopt}};
    int index=0;
    for(const auto& [url,group]:pages) {
      const auto tab=SessionID::NewUnique();
      add(sessions::CreateSetTabWindowCommand(window,tab));
      add(sessions::CreateSetTabIndexInWindowCommand(tab,index++));
      sessions::SerializedNavigationEntry entry;entry.set_index(0);entry.set_virtual_url(GURL(url));entry.set_title(u"Page");
      add(sessions::CreateUpdateTabNavigationCommand(tab,entry));
      add(sessions::CreateSetSelectedNavigationIndexCommand(tab,0));
      if(group) add(sessions::CreateTabGroupCommand(tab,group));
    }
    const tab_groups::TabGroupVisualData named_data(u"Research \U0001F52C",tab_groups::TabGroupColorId::kBlue,true);
    const tab_groups::TabGroupVisualData unnamed_data(u"",tab_groups::TabGroupColorId::kGreen,false);
    add(sessions::CreateTabGroupMetadataUpdateCommand(named,&named_data));
    add(sessions::CreateTabGroupMetadataUpdateCommand(unnamed,&unnamed_data));
    add(std::make_unique<sessions::SessionCommand>(255,0));
    auto decoded=crescent::DecodeChromiumSession(grouped);
    const auto* grouped_windows=decoded.FindList("windows");
    pass &= check(grouped_windows && grouped_windows->size()==1 &&
        grouped_windows->front().GetDict().FindList("groups")->size()==2,"Lost Chromium tab groups");
    base::DictValue grouped_profile;grouped_profile.Set("key","Default");grouped_profile.Set("chromium_session",std::move(decoded));
    base::ListValue grouped_profiles;grouped_profiles.Append(std::move(grouped_profile));
    base::DictValue snapshot;snapshot.Set("browser","Chrome");snapshot.Set("profiles",std::move(grouped_profiles));
    const auto imported=crescent::NormalizeBrowserImport(snapshot,"fixture-instance");
    std::vector<std::string> shape;
    if(const auto* list=imported.document.FindList("profiles");list && list->size()==1)
      for(const auto& n:*list->front().GetDict().FindList("nodes")) {
        const auto& d=n.GetDict();
        shape.push_back(*d.FindString("kind")+":"+*d.FindString("title")+":"+*d.FindString("category")+
            (d.FindBool("collapsed").value_or(false)?":collapsed":""));
      }
    const std::vector<std::string> expected={"folder:Research \U0001F52C:saved:collapsed","tab:Page:saved","tab:Page:saved",
        "folder:Tab group:saved","tab:Page:saved","tab:Page:today"};
    pass &= check(imported.error.empty() && shape==expected,"Tab groups did not become folders as expected");
  }
  auto encrypted=snss;encrypted[4]=5;
  pass &= check(crescent::DecodeChromiumSession(encrypted).FindString("error")!=nullptr,"Decoded an encrypted session as plain");
#if BUILDFLAG(IS_WIN)
  pass &= CheckWindowsImport();
#endif
  pass &= CheckSourceVariants();
  pass &= CheckSplitRows();
  pass &= CheckSplitFirstTwo();
  pass &= CheckLoginImport();
  pass &= CheckSourcePageIcons();
  auto truncated=snss.substr(0,snss.size()-1);
  pass &= check(crescent::DecodeChromiumSession(truncated).FindString("error")!=nullptr,"Truncated session accepted as complete");
  // A restored extension must be disabled before initial registration, but
  // completed records must not re-disable a later user-enabled update.
  base::DictValue library; base::ListValue extension_records; base::DictValue extension;
  extension.Set("id","aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa");extension.Set("status","pending");
  extension.Set("disabled",true);extension.Set("from_webstore",true);
  extension_records.Append(std::move(extension));library.Set("extensions",std::move(extension_records));
  pass &= check(crescent::QuarantineImportedExtension(library,"aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"),"Pending extension escaped quarantine");
  library.FindList("extensions")->front().GetDict().Set("status","installed");
  pass &= check(!crescent::QuarantineImportedExtension(library,"aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"),"Completed record blocks later user choice");
  pass &= check(!crescent::QuarantineImportedExtension(library,"bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb"),"Quarantined unrelated extension");
  library.FindList("extensions")->front().GetDict().Set("status","installing");
  pass &= check(crescent::ReconcileImportedExtensions(library,{})==0,"Reconciled an absent package");
  pass &= check(crescent::ReconcileImportedExtensions(library,{"aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"})==1,"Interrupted completed installation stayed quarantined");
  pass &= check(!crescent::QuarantineImportedExtension(library,"aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa") &&
      library.FindList("extensions")->front().GetDict().FindBool("disabled").value_or(false),"Reconciliation changed the source-disabled choice");
  pass &= check(crescent::ReconcileImportedExtensions(library,{"aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"})==0,"Repeated reconciliation changed a completed record");
  auto valid_extensions=populated->Clone();valid_extensions.Set("extensions",library.FindList("extensions")->Clone());
  pass &= check(crescent::IsValidImportedLibrary(valid_extensions),"Reconciled receipt rejected by browser revalidation");
  for(const char* status:{"pending","installed","already_present"}) {
    auto retry=valid_extensions.Clone();retry.FindList("extensions")->front().GetDict().Set("status",status);
    pass &= check(crescent::ArmImportedExtensionInstall(retry,"aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa") &&
        crescent::QuarantineImportedExtension(retry,"aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa") &&
        retry.FindList("extensions")->front().GetDict().FindBool("disabled").value_or(false),
        "Reinstallation escaped pre-registration quarantine or changed the source-disabled choice");
    pass &= check(!crescent::ArmImportedExtensionInstall(retry,"bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb"),"Armed an unrelated extension");
    retry.FindList("extensions")->front().GetDict().Set("from_webstore",false);
    pass &= check(!crescent::ArmImportedExtensionInstall(retry,"aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"),"Armed a non-Store extension");
  }
  auto malformed_issues=valid_extensions.Clone();malformed_issues.Set("issues",42);
  pass &= check(!crescent::IsValidImportedLibrary(malformed_issues),"Accepted invalid diagnostics container");
  malformed_issues=valid_extensions.Clone();malformed_issues.FindList("issues")->Append(42);
  pass &= check(!crescent::IsValidImportedLibrary(malformed_issues),"Accepted non-dictionary parser diagnostic");
  malformed_issues=valid_extensions.Clone();malformed_issues.FindList("issues")->Append(base::DictValue());
  pass &= check(!crescent::IsValidImportedLibrary(malformed_issues),"Accepted incomplete parser diagnostic");
  // Exercise the actual file verifier against stale, missing and invalid data.
  base::ScopedTempDir saved;pass &= check(saved.CreateUniqueTempDir(),"Cannot create persistence fixture");
  const auto prefs_file=saved.GetPath().AppendASCII("Preferences");
  base::DictValue expected;expected.Set("crescent.import_jobs",base::DictValue().Set("source","Profile 1"));
  pass &= check(!crescent::VerifyImportPreferences(prefs_file,expected),"Accepted a missing preferences file");
  pass &= check(base::WriteFile(prefs_file,"{\"crescent\":{\"import_jobs\":{\"source\":\"Profile 1\"}}}") &&
      crescent::VerifyImportPreferences(prefs_file,expected),"Rejected durable import journal");
  expected.Set("crescent.import_jobs",base::DictValue().Set("source","Profile 2"));
  pass &= check(!crescent::VerifyImportPreferences(prefs_file,expected),"Accepted stale journal after failed write");
  expected.clear();expected.Set("crescent.imported_library",base::DictValue().Set("version",1));
  pass &= check(!crescent::VerifyImportPreferences(prefs_file,expected),"Accepted absent destination organization");
  expected.clear();expected.Set("profile.info_cache.Profile 1.is_ephemeral",false);
  pass &= check(base::WriteFile(prefs_file,"{\"profile\":{\"info_cache\":{\"Profile 1\":{\"is_ephemeral\":true}}}}") &&
      !crescent::VerifyImportPreferences(prefs_file,expected),"Accepted unpublished Profile");
  pass &= check(base::WriteFile(prefs_file,"{\"profile\":{\"info_cache\":{\"Profile 1\":{\"is_ephemeral\":false}}}}") &&
      crescent::VerifyImportPreferences(prefs_file,expected),"Rejected durable Profile publication");
  pass &= check(base::WriteFile(prefs_file,"{broken") && !crescent::VerifyImportPreferences(prefs_file,expected),"Accepted damaged preferences");
  // A pref the round CLEARED must be gone from the file; a Profile's name is also kept in Local State, and a rename that reached only one file is not saved.
  const auto local_state_file=saved.GetPath().AppendASCII("Local State");
  pass &= check(base::WriteFile(prefs_file,"{\"crescent\":{\"workspace_registry\":{\"spaces\":[]}}}") &&
      !crescent::VerifyPreferencesAndAbsent(prefs_file,base::DictValue(),{"crescent.workspace_registry"}),"Accepted a cleared registry that is still on disk");
  pass &= check(base::WriteFile(prefs_file,"{\"crescent\":{}}") &&
      crescent::VerifyPreferencesAndAbsent(prefs_file,base::DictValue(),{"crescent.workspace_registry","profile.name"}),"Rejected a cleared registry that is gone from disk");
  pass &= check(!crescent::VerifyPreferencesAndAbsent(prefs_file,base::DictValue(),{}),"Accepted nothing to verify");
  pass &= check(base::WriteFile(prefs_file,"{\"profile\":{\"name\":\"Old\"}}") &&
      !crescent::VerifyPreferencesAndAbsent(prefs_file,base::DictValue(),{"profile.name"}),"Accepted a cleared Profile name that is still on disk");
  pass &= check(!crescent::VerifyProfileNameInLocalState(local_state_file,"Profile 1","Work",false),"Accepted a missing Local State");
  pass &= check(base::WriteFile(local_state_file,"{\"profile\":{\"info_cache\":{\"Profile 1\":{\"name\":\"Old\",\"is_using_default_name\":true}}}}") &&
      !crescent::VerifyProfileNameInLocalState(local_state_file,"Profile 1","Work",false),"Accepted a rename that reached the Profile's preferences and not Local State");
  pass &= check(base::WriteFile(local_state_file,"{\"profile\":{\"info_cache\":{\"Profile 1\":{\"name\":\"Work\",\"is_using_default_name\":true}}}}") &&
      !crescent::VerifyProfileNameInLocalState(local_state_file,"Profile 1","Work",false),"Accepted a default-name flag that was not saved");
  pass &= check(base::WriteFile(local_state_file,"{\"profile\":{\"info_cache\":{\"Profile 1\":{\"name\":\"Work\",\"is_using_default_name\":false}}}}") &&
      crescent::VerifyProfileNameInLocalState(local_state_file,"Profile 1","Work",false) && !crescent::VerifyProfileNameInLocalState(local_state_file,"Profile 2","Work",false),"Rejected a saved rename, or took another Profile's");
  // A managed Profile shows an enterprise label instead of its name: the check compares the stored `name` (what the round wrote) and never the label.
  pass &= check(base::WriteFile(local_state_file,"{\"profile\":{\"info_cache\":{\"Profile 1\":{\"name\":\"Work\",\"enterprise_label\":\"Acme Corp\",\"is_using_default_name\":false}}}}") &&
      crescent::VerifyProfileNameInLocalState(local_state_file,"Profile 1","Work",false),"Rejected the stored name of a Profile that has an enterprise label");
  pass &= check(!crescent::VerifyProfileNameInLocalState(local_state_file,"Profile 1","Acme Corp",false),"Took the enterprise label for the stored name");
  auto malformed_extensions=valid_extensions.Clone();malformed_extensions.FindList("extensions")->Append(42);
  pass &= check(!crescent::IsValidImportedLibrary(malformed_extensions),"Sandbox output accepted a non-dictionary extension");
  malformed_extensions=valid_extensions.Clone();malformed_extensions.FindList("extensions")->front().GetDict().Set("id","invalid");
  pass &= check(!crescent::IsValidImportedLibrary(malformed_extensions),"Sandbox output accepted an invalid Store identity");
  malformed_extensions=valid_extensions.Clone();malformed_extensions.FindList("extensions")->Append(malformed_extensions.FindList("extensions")->front().Clone());
  pass &= check(!crescent::IsValidImportedLibrary(malformed_extensions),"Sandbox output accepted duplicate extension identities");
  malformed_extensions=valid_extensions.Clone();malformed_extensions.FindList("extensions")->front().GetDict().Remove("disabled");
  pass &= check(!crescent::IsValidImportedLibrary(malformed_extensions),"Sandbox output omitted the source-disabled decision");
  // LZ4 adversarial cases: a valid literal-only Mozilla block, every truncation,
  // invalid offset, oversized output, and mismatched declared output length.
  std::string block("mozLz40\0",8); block.append("\2\0\0\0",4);block.push_back(0x20);block+="{}";
  pass &= check(crescent::DecodeMozLz4(block)==std::optional<std::string>("{}"),"Valid Mozilla block rejected");
  for(size_t i=0;i<block.size();++i) pass &= check(!crescent::DecodeMozLz4(std::string_view(block).substr(0,i)),"Truncated LZ4 accepted");
  auto bad=block;bad[8]=3;pass &= check(!crescent::DecodeMozLz4(bad),"Wrong LZ4 length accepted");
  bad=block;bad[11]=0x7f;pass &= check(!crescent::DecodeMozLz4(bad),"LZ4 allocation bomb accepted");
  bad=block;bad.append("\0\0",2);pass &= check(!crescent::DecodeMozLz4(bad),"Zero backreference accepted");
  // The Undo receipt holds no password-derived value: what older builds recorded (an unkeyed fingerprint, a keyed one, a sealed key, an unverified count) is removed wherever it is found, and the logins they
  // named are only counted; a receipt with none of it is left alone; a second pass changes nothing.
  {
    const std::string unit(1,crescent::import_default::kEntryUnit);
    const std::string identity="realm"+unit+"https://a.test/"+unit+"u"+unit+"name"+unit+"p";
    base::DictValue receipt;
    receipt.Set("token","arc-1");
    base::ListValue entries;
    entries.Append(identity+unit+std::string(64,'c'));
    entries.Append(identity+"2"+unit+"hmac1:"+std::string(64,'a'));
    entries.Append(identity);
    entries.Append(42);
    receipt.Set("login_keys",std::move(entries));
    receipt.Set("login_key","c2VhbGVk");
    receipt.Set("logins_unverified",2);
    pass &= check(crescent::ScrubLegacyLoginRecords(&receipt),"The old login records were not found");
    pass &= check(!receipt.Find("login_keys") && !receipt.Find("login_key") && !receipt.Find("logins_unverified") && receipt.FindInt(crescent::kLoginsAddedField)==6 && receipt.FindString("token") && receipt.size()==2,
                  "An old fingerprint or sealed key stayed in the receipt, the logins were not counted, or something else changed");
    std::string receipt_json;
    base::JSONWriter::Write(receipt,&receipt_json);
    pass &= check(receipt_json.find("hmac1")==std::string::npos && receipt_json.find(std::string(64,'c'))==std::string::npos && receipt_json.find("c2VhbGVk")==std::string::npos,"Old login text is still in the receipt");
    const base::DictValue scrubbed=receipt.Clone();
    pass &= check(!crescent::ScrubLegacyLoginRecords(&receipt) && receipt==scrubbed,"A second scrub changed the receipt");
    // A receipt that already counts logins keeps the count and adds the old ones.
    base::DictValue mixed;
    mixed.Set(crescent::kLoginsAddedField,4);
    mixed.Set("login_keys",base::ListValue());
    pass &= check(crescent::ScrubLegacyLoginRecords(&mixed) && mixed.FindInt(crescent::kLoginsAddedField)==4 && !mixed.Find("login_keys"),"An empty old list changed the count, or stayed");
    base::DictValue only_key;
    only_key.Set("login_key","c2VhbGVk");
    pass &= check(crescent::ScrubLegacyLoginRecords(&only_key) && only_key.empty(),"A sealed key alone stayed, or left a count");
    base::DictValue clean;
    clean.Set("token","arc-1");clean.Set(crescent::kLoginsAddedField,2);
    const base::DictValue clean_before=clean.Clone();
    pass &= check(!crescent::ScrubLegacyLoginRecords(&clean) && clean==clean_before && !crescent::ScrubLegacyLoginRecords(nullptr),"A receipt with no old login records was changed");
    base::DictValue empty_receipt;
    pass &= check(!crescent::ScrubLegacyLoginRecords(&empty_receipt) && empty_receipt.empty(),"An empty receipt was changed");
  }
  // Another device's local files (an iPhone's app folder) are not imported and not listed; this computer's files and web pages are.
  pass &= check(crescent::IsOtherDeviceLocalFile("file:///private/var/mobile/Containers/Data/Application/ABC/Documents/a.pdf") &&
                crescent::IsOtherDeviceLocalFile("file:///private/var/mobile/Library/Mobile%20Documents/x.html") &&
                crescent::IsOtherDeviceLocalFile("file:///var/mobile/Containers/a.pdf") &&
                crescent::IsOtherDeviceLocalFile("FILE://localhost/var/mobile/a.pdf"),"An iOS local file was not recognised");
  pass &= check(!crescent::IsOtherDeviceLocalFile("file:///tmp/local.pdf") && !crescent::IsOtherDeviceLocalFile("file:///var/mobilefoo/a.pdf") &&
                !crescent::IsOtherDeviceLocalFile("file:///var/mobile") && !crescent::IsOtherDeviceLocalFile("file://host/var/mobile/a.pdf") &&
                !crescent::IsOtherDeviceLocalFile("https://example.com/var/mobile/a") && !crescent::IsOtherDeviceLocalFile("https://example.com/") &&
                !crescent::IsOtherDeviceLocalFile("") && !crescent::IsOtherDeviceLocalFile("file:"),"A page that opens here was taken for an iOS local file");
  // The address is read as the browser reads it: dot segments and encoded dots are resolved before the folder is looked at.
  pass &= check(!crescent::IsOtherDeviceLocalFile("file:///var/mobile/../../tmp/local.pdf") && !crescent::IsOtherDeviceLocalFile("file:///var/mobile/%2e%2e/%2e%2e/tmp/local.pdf") &&
                crescent::IsOtherDeviceLocalFile("file:///var/tmp/../mobile/Containers/a.pdf") && crescent::IsOtherDeviceLocalFile("file:///private/var/./mobile/a.pdf"),
                "An address with dot segments was judged by its text");
  if(pass) std::cout<<"BROWSER_IMPORT_PASS\n";
  return pass?0:1;
}
