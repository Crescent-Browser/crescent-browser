// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/browser_import.h"
#include "crescent/archive_export.h"
#include "crescent/import_sources.h"
#include "crescent/other_device_file_policy.h"
#include "crescent/themes.h"
#include "crescent/url_display.h"
#include <cmath>
#include <algorithm>
#include <functional>
#include <optional>
#include <map>
#include <set>
#include <cstring>
#include <utility>
#include <vector>
#include "base/hash/sha1.h"
#include "base/memory/raw_ptr.h"
#include "base/memory/raw_ref.h"
#include "base/json/json_writer.h"
#include "crypto/hash.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/string_util.h"
#include "base/uuid.h"
#include "url/gurl.h"

namespace crescent {
BASE_FEATURE(kBrowserImportPreview,"CrescentBrowserImportPreview",base::FEATURE_ENABLED_BY_DEFAULT);
std::string ImportUUID(const std::string& key) {
  auto digest = base::SHA1HashString(key);
  std::string hex = base::ToLowerASCII(base::HexEncode(digest));
  // Content-derived local identity, not a security digest or source locator.
  hex[12] = '5'; hex[16] = '8';
  return hex.substr(0,8)+"-"+hex.substr(8,4)+"-"+hex.substr(12,4)+"-"+
      hex.substr(16,4)+"-"+hex.substr(20,12);
}
namespace {
std::string Text(const base::DictValue& d, std::string_view key,
                 std::string fallback = {}) {
  const auto* s = d.FindString(key); return s ? *s : fallback;
}
bool SafeURL(std::string_view text) {
  const GURL url(text);
  return url.is_valid() && !url.has_username() && !url.has_password() &&
      (url.SchemeIsHTTPOrHTTPS() || url == GURL("about:blank"));
}
std::string UrlHost(const std::string& url);
struct Parser {
  base::DictValue library;
  base::ListValue nodes, spaces, issues;
  std::string prefix;
  std::set<std::string> identities;
  bool exhausted = false;
  size_t field_bytes = 0;
  explicit Parser(std::string key) : prefix(std::move(key)) {}
  void Issue(std::string key, std::string reason) {
    // Do not retain raw malformed URLs/Preferences as diagnostics.
    if (issues.size() >= 4096) return;
    base::DictValue issue;
    issue.Set("source_key", key.substr(0,1024)); issue.Set("reason", std::move(reason));
    issues.Append(std::move(issue));
  }
  std::string Space(std::string key, std::string name) {
    base::DictValue s; auto id = ImportUUID(prefix+"/space/"+key);
    s.Set("id", id); s.Set("name", name.empty() ? "Imported" : name);
    s.Set("source_key", key); spaces.Append(std::move(s)); return id;
  }
  std::string Add(std::string key, std::string parent, std::string space,
      std::string kind, std::string title, std::string url = {},
      std::string category = "saved") {
    // The longest address the Archive holds too (crescent/archive_export.h), so that nothing imported is lost when its folder is deleted.
    if(key.size()>1024 || url.size()>kMaxPageURLBytes) {
      Issue(key,"oversized-field-not-imported"); return {};
    }
    // A very long name is shortened rather than losing the item (and, for a
    // folder, everything in it).
    if(title.size()>4096) {
      title=std::string(base::TruncateUTF8ToByteSize(title,4096));
      Issue(key,"title-shortened");
    }
    // An unnamed page shows where it goes, as the source browser does.
    if (title.empty() && kind!="folder") title = UrlHost(url);
    if (title.empty()) title = kind=="folder" ? "Folder" : "Untitled";
    if (nodes.size() >= kImportMaxNodes || field_bytes+key.size()+title.size()+url.size()>32*1024*1024) {
      if (!exhausted) Issue("", "capacity-exceeded");
      exhausted = true; return {};
    }
    // A file on another device (an iPhone's app folder, synced by Arc's mobile app) can never open here: not imported, and counted as skipped.
    if (kind=="tab" && IsOtherDeviceLocalFile(url)) { Issue(key,"other-device-local-file-skipped"); return {}; }
    if (!identities.insert(key).second) { Issue(key,"duplicate-identity"); return {}; }
    field_bytes+=key.size()+title.size()+url.size();
    base::DictValue n; auto id = ImportUUID(prefix+"/node/"+key);
    n.Set("id", id); n.Set("source_key", key); n.Set("parent_id", parent);
    n.Set("space_id", space); n.Set("kind", kind);
    n.Set("title", title);
    n.Set("category", category);
    if (kind=="tab") {
      n.Set("url", url);
      n.Set("openable", SafeURL(url));
      if (!SafeURL(url)) Issue(key,"unsupported-url-retained-inert");
    }
    nodes.Append(std::move(n)); return id;
  }
  void Bookmarks(const base::DictValue& source, std::string parent,
                 std::string space, std::string path, size_t depth) {
    if (depth > kImportMaxDepth || exhausted) { Issue(path,"depth-or-capacity-exceeded"); return; }
    const auto key = "bookmark/"+path;
    const auto kind = Text(source,"type");
    if (kind=="url") { Add(key,parent,space,"tab",Text(source,"name"),Text(source,"url"),"bookmark"); return; }
    const auto* children = source.FindList("children");
    if (!children) { Issue(key,"invalid-bookmark"); return; }
    const auto id = Add(key,parent,space,"folder",Text(source,"name"),{},"bookmark");
    if (id.empty()) return;
    for (size_t i=0;i<children->size() && !exhausted;++i) {
      if (const auto* child=(*children)[i].GetIfDict())
        Bookmarks(*child,id,space,path+"/"+base::NumberToString(i),depth+1);
      else Issue(key,"invalid-bookmark-child");
    }
  }
  base::DictValue Finish() {
    library.Set("version",1); library.Set("source_token",prefix);
    library.Set("spaces",std::move(spaces)); library.Set("nodes",std::move(nodes));
    library.Set("issues",std::move(issues)); return std::move(library);
  }
};
using Index = std::map<std::string,const base::DictValue*>;
Index Pairs(const base::ListValue* pairs, Parser& p, const char* category) {
  Index out;
  if (!pairs || pairs->size()%2) { p.Issue(category,"invalid-pair-array"); return out; }
  if (pairs->size()>kImportMaxNodes*2) { p.Issue(category,"capacity-exceeded"); return out; }
  for(size_t i=0;i<pairs->size();i+=2) {
    const auto* key=(*pairs)[i].GetIfString(); const auto* d=(*pairs)[i+1].GetIfDict();
    if(!key || !d || Text(*d,"id")!=*key || !out.emplace(*key,d).second)
      p.Issue(category,"invalid-or-duplicate-identity");
  }
  return out;
}
// Arc root kinds: legacy strings ("pinned") or current objects ({pinned:{}}).
std::string ArcRootKind(const base::Value& value) {
  if(const auto* text=value.GetIfString()) return *text;
  if(const auto* dict=value.GetIfDict()) {
    if(dict->contains("pinned")) return "pinned";
    if(dict->contains("unpinned")) return "unpinned";
  }
  return {};
}
// Owning Arc Profile folder: {default:true} or {custom:{_0:{directoryBasename}}}
// (also the flat custom form). Spaces without a Profile belong to Default.
std::string ArcOwner(const base::DictValue* profile) {
  if(!profile || profile->contains("default")) return "Default";
  const auto* custom=profile->FindDict("custom");
  if(!custom) return {};
  if(const auto* nested=custom->FindDict("_0")) custom=nested;
  return Text(*custom,"directoryBasename");
}
// An Arc colour's components 0…1 to sRGB #RRGGBB. Arc saves AppKit colours in their own colour space: sRGB and extended sRGB are
// sRGB already (extended values past 0…1 are clipped); Display P3 is converted to sRGB first, so a P3 orange stays the same orange.
std::string ArcColor(const base::DictValue* color) {
  if(!color) return {};
  const auto red=color->FindDouble("red"),green=color->FindDouble("green"),blue=color->FindDouble("blue");
  if(!red || !green || !blue || !std::isfinite(*red) || !std::isfinite(*green) || !std::isfinite(*blue)) return {};
  double r=*red,g=*green,b=*blue;
  if(base::ToLowerASCII(Text(*color,"colorSpace")).find("p3")!=std::string::npos) {
    // Both use the sRGB transfer curve; only the primaries differ (Display P3 to sRGB, linear light, D65).
    auto linear=[](double v) { const double a=std::abs(v); const double l=a<=0.04045?a/12.92:std::pow((a+0.055)/1.055,2.4); return v<0?-l:l; };
    auto encode=[](double v) { const double a=std::abs(v); const double e=a<=0.0031308?a*12.92:1.055*std::pow(a,1/2.4)-0.055; return v<0?-e:e; };
    const double lr=linear(r),lg=linear(g),lb=linear(b);
    r=encode(1.2249401*lr-0.2249404*lg);
    g=encode(-0.0420569*lr+1.0420571*lg);
    b=encode(-0.0196376*lr-0.0786361*lg+1.0982735*lb);
  }
  auto byte=[](double v) { return static_cast<uint8_t>(std::lround(std::clamp(v,0.0,1.0)*255)); };
  return "#"+base::HexEncode(base::span<const uint8_t>({byte(r),byte(g),byte(b)}));
}
// Arc Space icons (Arc's own camelCase names or SF Symbol names) as the
// closest emoji. Names are compared lowercased without dots, with trailing
// fill/circle/square variants removed ("fileTrayFull" -> "filetrayfull").
std::string ArcSymbolEmoji(const std::string& symbol) {
  std::string name;
  for(char c:symbol) if(c!='.' && c!='_' && c!='-') name+=base::ToLowerASCII(c);
  for(const char* suffix:{"fill","circle","square"})
    if(name.size()>strlen(suffix) && name.ends_with(suffix) &&
       name!="filetrayfull" && name!="trayfull") name.resize(name.size()-strlen(suffix));
  static constexpr std::pair<std::string_view,std::string_view> kMap[]={{"airplane","✈️"},{"ant","🐜"},{"archivebox","📦"},{"atom","⚛️"},{"bag","🛍️"},{"banknote","💵"},{"baseball","⚾"},{"basket","🧺"},{"basketball","🏀"},{"bell","🔔"},{"bicycle","🚲"},{"bird","🐦"},{"bolt","⚡"},{"book","📚"},{"bookmark","🔖"},{"books","📚"},{"booksvertical","📚"},{"brain","🧠"},{"briefcase","💼"},{"bubbleleft","💬"},{"building2","🏢"},{"bus","🚌"},{"calendar","📅"},{"camera","📷"},{"car","🚗"},{"cart","🛒"},{"cat","🐱"},{"chartbar","📊"},{"chartlineuptrendxyaxis","📈"},{"cloud","☁️"},{"cpu","🖥️"},{"creditcard","💳"},{"cross","➕"},{"crown","👑"},{"cupandsaucer","☕"},{"desktopcomputer","🖥️"},{"doc","📄"},{"dog","🐶"},{"dollarsign","💰"},{"drop","💧"},{"dumbbell","🏋️"},{"envelope","✉️"},{"eye","👁️"},{"face","🙂"},{"figurerun","🏃"},{"filetray","🗂️"},{"filetrayfull","🗂️"},{"film","🎬"},{"fish","🐟"},{"flag","🚩"},{"flame","🔥"},{"folder","📁"},{"football","🏈"},{"forkknife","🍴"},{"gamecontroller","🎮"},{"gear","⚙️"},{"gearshape","⚙️"},{"gift","🎁"},{"globe","🌐"},{"graduationcap","🎓"},{"guitars","🎸"},{"hammer","🔨"},{"hand","✋"},{"handthumbsup","👍"},{"hare","🐇"},{"headphones","🎧"},{"heart","❤️"},{"home","🏠"},{"house","🏠"},{"key","🔑"},{"ladybug","🐞"},{"laptopcomputer","💻"},{"leaf","🍃"},{"lightbulb","💡"},{"link","🔗"},{"lock","🔒"},{"magnifyingglass","🔍"},{"map","🗺️"},{"message","💬"},{"mic","🎤"},{"moon","🌙"},{"mountain2","⛰️"},{"music","🎵"},{"musicnote","🎵"},{"newspaper","📰"},{"paintbrush","🎨"},{"paintpalette","🎨"},{"paperplane","📨"},{"pawprint","🐾"},{"pencil","✏️"},{"people","👥"},{"person","👤"},{"person2","👥"},{"phone","📞"},{"pin","📌"},{"puzzlepiece","🧩"},{"sailboat","⛵"},{"scissors","✂️"},{"server","🗄️"},{"shippingbox","📦"},{"smiley","🙂"},{"snowflake","❄️"},{"soccerball","⚽"},{"sparkles","✨"},{"star","⭐"},{"stethoscope","🩺"},{"sun","☀️"},{"sunmax","☀️"},{"tag","🏷️"},{"tennisball","🎾"},{"terminal","💻"},{"theatermasks","🎭"},{"ticket","🎟️"},{"tortoise","🐢"},{"tram","🚋"},{"tray","📥"},{"trayfull","📥"},{"tree","🌳"},{"trophy","🏆"},{"tv","📺"},{"umbrella","☂️"},{"wrench","🔧"}};
  for(const auto& [key,emoji]:kMap) if(name==key) return std::string(emoji);
  return {};
}
// An Arc colour that may come wrapped as {_0:{red,green,blue}}.
const base::DictValue* ArcColorDict(const base::DictValue* color) {
  if(color && !color->contains("red"))
    if(const auto* inner=color->FindDict("_0")) return inner;
  return color;
}
// Space icon, colours and look from Arc's customInfo. `color` and `color2` are Arc's first two colours, as every import has kept them; `look` is the
// Space's own look (themes.h), empty where Arc's background is not one this reads.
//
// The look is Afterglow, the theme that blends a Space's colours (and the one ThemeForImportSources picks for Arc), whichever Arc background it is:
//  * a gradient (blendedGradient): its colours in Arc's order, top to bottom: the first on top (custom1), the last at the bottom (custom2) and, of three,
//    the second in the middle (custom3);
//  * one colour (blendedSingleColor): Afterglow with that one colour, as the Space theme editor's "Use one colour" makes it;
//  * light or dark: Arc's contentOverBackgroundAppearance, read as AppKit names an appearance (how what is drawn over the background looks: "light" is
//    dark text on a light background), as the scheme; another word leaves the theme's own;
//  * grain: Arc's noise (0..1) as 0..100.
// Arc's intensity is left to Afterglow, whose light and dark rules already soften a Space's colours (toward white behind dark text, toward near-black
// behind light text): Crescent's glow is a light along the bottom of the sidebar, which Arc does not have. Arc's translucency and vibrancy have nothing
// in a look; they follow the theme.
void ArcSpaceLook(const base::DictValue* info,std::string& icon,std::string& color,std::string& color2,base::DictValue& look) {
  if(!info) return;
  if(const auto* type=info->FindDict("iconType")) {
    if(const auto* emoji=type->FindString("emoji_v2")) icon=*emoji;
    else if(const auto* legacy=type->FindString("emoji")) icon=*legacy;
    else if(const auto* symbol=type->FindString("icon")) icon=ArcSymbolEmoji(*symbol);
    if(icon.size()>32) icon.clear();
  }
  const auto* theme=info->FindDict("windowTheme");
  if(!theme) return;
  const auto* background=theme->FindDictByDottedPath("background.single._0");
  const auto* style=background?background->FindDictByDottedPath("style.color._0"):nullptr;
  const auto* gradient=style?style->FindDictByDottedPath("blendedGradient._0"):nullptr;
  const auto* single=gradient||!style?nullptr:style->FindDictByDottedPath("blendedSingleColor._0");
  std::vector<std::string> colours;  // "#RRGGBB", top to bottom
  if(gradient) {
    if(const auto* stops=gradient->FindList("baseColors")) {
      if(stops->size()>0) color=ArcColor((*stops)[0].GetIfDict());
      if(stops->size()>1) color2=ArcColor((*stops)[1].GetIfDict());
      for(size_t i=0;i<stops->size();++i)
        if(auto hex=ArcColor((*stops)[i].GetIfDict());!hex.empty()) colours.push_back(std::move(hex));
      // Afterglow blends at most three: a longer gradient keeps its two ends and the stop in its middle.
      if(colours.size()>3) colours={colours.front(),colours[colours.size()/2],colours.back()};
    }
  } else if(single) {
    // Its colour, under whichever name it has: "color", "baseColor", or the first of "baseColors" as a gradient has them.
    // The first of them that is a whole colour (an empty or partial one under the first name does not hide the next).
    std::vector<const base::DictValue*> names={single->FindDict("color"),single->FindDict("baseColor")};
    if(const auto* list=single->FindList("baseColors");list && !list->empty()) names.push_back((*list)[0].GetIfDict());
    for(const auto* one:names) if(color.empty()) color=ArcColor(ArcColorDict(one));
    if(!color.empty()) colours.push_back(color);
  }
  if(color.empty()) color=ArcColor(theme->FindDictByDottedPath("primaryColorPalette.midTone"));
  if(colours.empty()) return;
  ThemeSettings s=DefaultThemeSettings(Theme::kAfterglow);
  s.custom1=themecolor::FromHex(colours.front());
  if(colours.size()>1) s.custom2=themecolor::FromHex(colours.back());
  if(colours.size()>2) s.custom3=themecolor::FromHex(colours[1]);
  // Set directly: this process does not know the theme's own values (none of its files are read), so each is kept as set, and the browser lets go of
  // those that are Afterglow's own (kImportOldDefaultsKey, where the record is made).
  const auto appearance=Text(*background,"contentOverBackgroundAppearance");
  if(appearance=="light") s.chosen_scheme=ThemeScheme::kLight;
  else if(appearance=="dark") s.chosen_scheme=ThemeScheme::kDark;
  const auto* modifiers=(gradient?gradient:single)->FindDict("modifiers");
  if(const auto noise=modifiers?modifiers->FindDouble("noiseFactor"):std::nullopt;noise && std::isfinite(*noise))
    s.chosen_grain=static_cast<int>(std::lround(std::clamp(*noise,0.0,1.0)*100));
  look=SpaceLookDict(s);
}
std::string UrlHost(const std::string& url) {
  // An unnamed page is labelled by where it goes, which never includes a sign-in: the host; for an address with no host (view-source:, blob:), the address
  // without its user name and password; for text that is no address, nothing (the page is "Untitled"), as nothing says where a sign-in is in it.
  const GURL parsed(url);
  if (!parsed.is_valid()) return std::string();
  if (parsed.has_host()) return std::string(parsed.host());
  return std::string(base::TruncateUTF8ToByteSize(DisplaySpec(parsed),256));
}
void Arc(const base::DictValue& root, const std::string& profile, Parser& p,
         const std::set<std::string>& known_profiles) {
  const auto* sidebar=root.FindDict("sidebar");
  const auto* containers=sidebar ? sidebar->FindList("containers") : nullptr;
  if(!containers) { p.Issue("sidebar","unsupported-arc-schema"); return; }
  // `containers` alternates a marker and a container; the data container is
  // the one with `items` and `spaces` (a lone {global} marker may precede it).
  for(const auto& value:*containers) {
    const auto* container=value.GetIfDict();
    if(!container || !container->FindList("items") || !container->FindList("spaces")) continue;
    const auto items=Pairs(container->FindList("items"),p,"items");
    const auto spaces=Pairs(container->FindList("spaces"),p,"spaces");
    std::vector<std::string> space_order;
    if(const auto* pairs=container->FindList("spaces")) for(size_t i=0;i+1<pairs->size();i+=2)
      if(const auto* key=(*pairs)[i].GetIfString();key && spaces.contains(*key)) space_order.push_back(*key);
    std::set<std::string> visiting;
    // Walks an item and its children. Identity is the Arc item id alone (the
    // Parser prefix already scopes it to this install and Profile), so items
    // moved between Spaces or folders keep their identity on re-import.
    std::function<void(std::string,std::string,std::string,std::string,size_t)> walk;
    walk=[&](std::string key,std::string parent,std::string space_id,std::string category,size_t depth) {
      if(p.exhausted) return;
      if(depth>kImportMaxDepth || visiting.contains(key)) { p.Issue(key,"cycle-or-depth"); return; }
      const auto it=items.find(key);
      if(it==items.end()) { p.Issue(key,"dangling-child"); return; }
      const auto& source=*it->second; const auto* data=source.FindDict("data");
      if(!data) { p.Issue(key,"missing-item-data"); return; }
      visiting.insert(key);
      std::string kind="folder",url,title=Text(source,"title"),custom_name;
      const auto* split=data->FindDict("splitView");
      if(const auto* tab=data->FindDict("tab")) {
        kind="tab"; url=Text(*tab,"savedURL");
        const auto saved_title=Text(*tab,"savedTitle");
        // `title` is the user's rename; `savedTitle` the page title.
        if(!title.empty() && title!=saved_title) custom_name=title;
        title=!custom_name.empty() ? custom_name : !saved_title.empty() ? saved_title : UrlHost(url);
      } else if(split) {
        kind="split";
        if(title.empty()) title="Split view";
      } else if(data->contains("easel")) {
        p.Issue(key,"arc-easel-not-supported"); visiting.erase(key); return;
      } else if(!data->contains("list") && !data->contains("itemContainer")) {
        p.Issue(key,"unsupported-item"); visiting.erase(key); return;
      }
      const auto id=p.Add(key,parent,space_id,kind,title,url,category);
      if(!id.empty()) {
        if(!custom_name.empty()) p.nodes.back().GetDict().Set("custom_name",custom_name);
        if(split) {
          auto& n=p.nodes.back().GetDict();
          base::DictValue layout;
          const auto orientation=Text(*split,"layoutOrientation");
          layout.Set("layoutOrientation",orientation=="vertical"?"vertical":"horizontal");
          const auto focus=Text(*split,"focusItemID");
          if(focus.size()<=1024) {layout.Set("focusItemID",focus);p.field_bytes+=focus.size();}
          base::ListValue ratios;
          if(const auto* factors=split->FindList("itemWidthFactors");factors && factors->size()<=8 && factors->size()%2==0) {
            for(size_t i=0;i<factors->size();i+=2) {
              const auto* ratio_key=(*factors)[i].GetIfString();
              const auto ratio=(*factors)[i+1].GetIfDouble();
              if(ratio_key && ratio_key->size()<=1024 && ratio && std::isfinite(*ratio) && *ratio>0) {
                ratios.Append(*ratio_key);ratios.Append(*ratio);p.field_bytes+=ratio_key->size();
              } else p.Issue(key,"invalid-split-ratio");
            }
          }
          layout.Set("itemWidthFactors",std::move(ratios));
          n.Set("layout",std::move(layout));
          base::ListValue source_children;
          if(const auto* children=source.FindList("childrenIds")) for(const auto& child:*children)
            if(const auto* child_key=child.GetIfString();child_key && child_key->size()<=1024 && source_children.size()<4) {
              source_children.Append(*child_key);p.field_bytes+=child_key->size();
            }
          n.Set("source_children",std::move(source_children));
        }
        if(const auto* children=source.FindList("childrenIds")) {
          for(const auto& child:*children) {
            if(const auto* s=child.GetIfString()) walk(*s,id,space_id,category,depth+1);
            else p.Issue(key,"invalid-child");
          }
        }
        // A pinned pair of pages stays a split view (ImportedPinnedSplits), inside a folder too. Chromium makes only two-pane split views, so a pinned split of more
        // pages (Arc has up to four) keeps its first two openable pages as a split view and the others become ordinary pins right after it, in the same folder; the review says
        // so. Only a split with fewer than two openable pages is a folder of what opens, and the review says that.
        if(split && category!="today") {
          size_t panes=0,openable=0;
          for(const auto& value:p.nodes) {
            const auto& n=value.GetDict();
            if(Text(n,"parent_id")!=id) continue;
            ++panes;
            if(Text(n,"kind")=="tab" && n.FindBool("openable").value_or(false)) ++openable;
          }
          if(category=="saved" && panes==2 && openable==2) {}
          else if(category=="saved" && panes>2 && openable>=2) p.Issue(key,"split-view-first-two-kept");
          else p.Issue(key,"split-view-imported-as-folder");
        }
      }
      visiting.erase(key);
    };
    // Children of a root container go to the top level of their section.
    auto walk_root=[&](const std::string& root_key,const std::string& space_id,const std::string& category) {
      const auto it=items.find(root_key);
      if(it==items.end()) { p.Issue(root_key,"missing-root"); return; }
      if(const auto* children=it->second->FindList("childrenIds"))
        for(const auto& child:*children) if(const auto* s=child.GetIfString()) walk(*s,"",space_id,category,0);
    };
    std::string first_space;
    for(const auto& sk:space_order) {
      const auto* space=spaces.at(sk);
      const auto owner=ArcOwner(space->FindDict("profile"));
      if(owner!=profile) {
        if(owner.empty() || !known_profiles.contains(owner)) {
          // Report once, on the default Profile, instead of losing it silently.
          if(profile=="Default") p.Issue(sk,"arc-space-profile-missing");
        }
        continue;
      }
      std::string icon,color,color2;
      base::DictValue look;
      ArcSpaceLook(space->FindDict("customInfo"),icon,color,color2,look);
      const auto sid=p.Space(sk,Text(*space,"title"));
      {
        auto& record=p.spaces.back().GetDict();
        if(!icon.empty()) record.Set("icon",icon);
        if(!color.empty()) record.Set("color",color);
        if(!color2.empty()) record.Set("color2",color2);
        if(!look.empty()) {
          record.Set("look",std::move(look));
          // Its numbers mean what they mean now, but all of them are written out, as a version 1 look's were: the browser (BuildImportedOrganization) lets
          // go of each that is Afterglow's own, so that the Space follows the theme there.
          record.Set(kImportOldDefaultsKey,kCalmerDefaultsVersion);
        }
      }
      if(first_space.empty()) first_space=sid;
      // The current object-kind list is authoritative; the legacy string list
      // can keep stale roots, so it is read only when the current one is absent.
      std::set<std::string> seen_roots;
      const auto* current_roots=space->FindList("newContainerIDs");
      const bool legacy=!current_roots || current_roots->empty();
      for(const char* field:{"newContainerIDs","containerIDs"}) {
        if(std::string_view(field)=="containerIDs" && !legacy) continue;
        const auto* roots=space->FindList(field);
        if(!roots) continue;
        if(roots->size()%2) { p.Issue(sk,"invalid-space-roots"); continue; }
        for(size_t ri=0;ri<roots->size();ri+=2) {
          const auto kind=ArcRootKind((*roots)[ri]);
          const auto* key=(*roots)[ri+1].GetIfString();
          if(kind.empty() || !key) { p.Issue(sk,"invalid-root"); continue; }
          if(!seen_roots.insert(*key).second) continue;
          walk_root(*key,sid,kind=="unpinned" ? "today" : "saved");
        }
      }
    }
    // Favorites belong to the Arc Profile, shown in every Space; they are
    // attached to the Profile's first Space only for storage.
    if(const auto* favorites=container->FindList("topAppsContainerIDs");favorites && favorites->size()%2==0) {
      for(size_t fi=0;fi<favorites->size();fi+=2) {
        const auto owner=ArcOwner((*favorites)[fi].GetIfDict());
        const auto* favorite_root=(*favorites)[fi+1].GetIfString();
        if(owner!=profile || !favorite_root) continue;
        const auto sid=first_space.empty() ? p.Space("favorites","Home") : first_space;
        if(first_space.empty()) first_space=sid;
        walk_root(*favorite_root,sid,"favorite");
      }
    }
  }
}
// Chromium saves a tab's title in its session file only when it rewrites the
// whole file, so a tab opened since then has none there; a bookmark of the
// same page names it instead of its host. Nothing beyond the bookmarks
// already read is used.
std::string UrlKey(const std::string& url) {
  const GURL parsed(url);
  return parsed.is_valid() ? parsed.spec() : url;
}
// The first named bookmark of each address, from a Profile's bookmarks and
// those it keeps for the person's account. Walked only when an untitled tab
// asks.
class BookmarkTitles {
 public:
  explicit BookmarkTitles(std::initializer_list<const base::DictValue*> files) : files_(files.begin(), files.end()) {}
  const std::string* Find(const std::string& url) {
    if(!titles_) Collect();
    const auto it=titles_->find(UrlKey(url));
    return it==titles_->end() ? nullptr : &it->second;
  }
 private:
  void Collect() {
    titles_.emplace();
    size_t seen=0;
    std::function<void(const base::DictValue&,size_t)> walk=[&](const base::DictValue& node,size_t depth) {
      if(depth>kImportMaxDepth || ++seen>kImportMaxNodes) return;
      if(Text(node,"type")=="url") {
        const auto title=Text(node,"name"),url=Text(node,"url");
        if(!title.empty() && !url.empty() && url.size()<=65536) titles_->emplace(UrlKey(url),title);
        return;
      }
      if(const auto* children=node.FindList("children"))
        for(const auto& child:*children) if(child.is_dict()) walk(child.GetDict(),depth+1);
      // Opera keeps more roots in one dictionary.
      for(const auto [key,value]:node)
        if(key!="children" && key!="meta_info" && key!="trash" && value.is_dict()) walk(value.GetDict(),depth+1);
    };
    for(const base::DictValue* bookmarks:files_) {
      const auto* roots=bookmarks ? bookmarks->FindDict("roots") : nullptr;
      if(roots) for(const auto [key,root]:*roots) if(root.is_dict() && key!="trash") walk(root.GetDict(),0);
    }
  }
  std::vector<raw_ptr<const base::DictValue>> files_;
  std::optional<std::map<std::string,std::string>> titles_;
};
void ChromiumSession(const base::DictValue& session,Parser& p,BookmarkTitles& bookmark_titles) {
  if(const auto* error=session.FindString("error")) {p.Issue("sessions",*error);return;}
  if(session.FindBool("truncated_tail").value_or(false)) p.Issue("sessions","session-truncated-tail");
  // Another browser's own commands (its features, not tabs) or ones Chromium
  // couldn't read were left out; say so rather than drop them quietly.
  if(session.FindInt("skipped_commands").value_or(0)>0) p.Issue("sessions","session-commands-skipped");
  const auto* windows=session.FindList("windows");if(!windows) return;
  for(const auto& value:*windows) {
    const auto* window=value.GetIfDict();if(!window) continue;
    const auto window_key=Text(*window,"id");
    // Chrome and Dia have no Spaces: every window's tabs go to one Home Space.
    static constexpr char kHome[]="home";
    std::string space;
    for(const auto& existing:p.spaces) if(Text(existing.GetDict(),"source_key")==kHome) space=Text(existing.GetDict(),"id");
    if(space.empty()) space=p.Space(kHome,"Home");
    const auto* tabs=window->FindList("tabs");if(!tabs) continue;
    std::map<std::string,const base::DictValue*> groups,splits;
    if(const auto* list=window->FindList("groups")) for(const auto& g:*list)
      if(g.is_dict()) groups.emplace(Text(g.GetDict(),"id"),&g.GetDict());
    if(const auto* list=window->FindList("splits")) for(const auto& g:*list)
      if(g.is_dict()) splits.emplace(Text(g.GetDict(),"id"),&g.GetDict());
    std::map<std::string,std::string> parents,split_nodes;
    for(const auto& tab_value:*tabs) {
      const auto* tab=tab_value.GetIfDict();if(!tab) continue;
      const auto group=Text(*tab,"group"),split=Text(*tab,"split");
      std::string parent;
      if(!group.empty()) {
        if(!parents.contains(group)) {
          const auto it=groups.find(group);
          // An unnamed tab group (common in Chrome) is still a tab group.
          const auto group_title=it==groups.end()?std::string():Text(*it->second,"title");
          const auto id=p.Add("session/"+window_key+"/group/"+group,"",space,"folder",
              group_title.empty()?"Tab group":group_title);
          parents.emplace(group,id);
          if(!id.empty() && it!=groups.end()) p.nodes.back().GetDict().Set("collapsed",it->second->FindBool("collapsed").value_or(false));
        }
        parent=parents[group];
      }
      if(!split.empty()) {
        if(!split_nodes.contains(split)) {
          const auto id=p.Add("session/"+window_key+"/split/"+split,parent,space,"split","Split view");
          split_nodes.emplace(split,id);
          if(!id.empty()) {
            base::DictValue layout;
            if(const auto it=splits.find(split);it!=splits.end()) {
              layout.Set("layoutOrientation",Text(*it->second,"orientation"));
              layout.Set("ratio",it->second->FindDouble("ratio").value_or(0.5));
            }
            p.nodes.back().GetDict().Set("layout",std::move(layout));
          }
        }
        parent=split_nodes[split];
      }
      // Pinned tabs and tabs in a group are kept as pinned pages (a group
      // becomes a folder); other open tabs are Today tabs.
      const bool keep=tab->FindBool("pinned").value_or(false) || !group.empty();
      auto title=Text(*tab,"title");
      if(title.empty())
        if(const auto* named=bookmark_titles.Find(Text(*tab,"url"))) title=*named;
      p.Add("session/"+window_key+"/tab/"+Text(*tab,"id"),parent,space,"tab",title,Text(*tab,"url"),
          keep?"saved":"today");
    }
  }
}
void Gecko(const base::DictValue& session,Parser& p) {
  for(const char* category:{"groups","splitViewData"})
    if(const auto* records=session.FindList(category);records && !records->empty())
      p.Issue(category,"gecko-layout-adapter-required");
  std::map<std::string,std::string> spaces,folders;
  std::set<std::string> container_spaces;
  if(const auto* source_spaces=session.FindList("spaces")) for(const auto& value:*source_spaces) {
    const auto* space=value.GetIfDict(); if(!space) continue;
    const auto key=Text(*space,"uuid");
    if(!key.empty()) {
      spaces.emplace(key,p.Space(key,Text(*space,"name")));
      auto& record=p.spaces.back().GetDict();
      // Zen: an emoji icon (icon paths are skipped) and the first theme colour.
      const auto icon=Text(*space,"icon");
      if(!icon.empty() && icon.size()<=32 && icon.find(':')==std::string::npos && icon.find('/')==std::string::npos)
        record.Set("icon",icon);
      if(const auto* stops=space->FindListByDottedPath("theme.gradientColors");stops && !stops->empty()) {
        if(const auto* first=(*stops)[0].GetIfDict()) if(const auto* c=first->FindList("c");c && c->size()==3) {
          base::DictValue rgb;
          // Zen stores channels as numbers that may be fractional.
          const auto channel=[&](size_t i){const auto v=(*c)[i].GetIfDouble();
            return v && std::isfinite(*v)?std::clamp(*v,0.0,255.0)/255.0:0.0;};
          rgb.Set("red",channel(0));rgb.Set("green",channel(1));rgb.Set("blue",channel(2));
          const auto color=ArcColor(&rgb);
          if(!color.empty()) record.Set("color",color);
        }
      }
      if(space->FindInt("containerTabId").value_or(0)!=0) container_spaces.insert(key);
    }
  }
  if(spaces.empty()) spaces.emplace("",p.Space("home","Home"));
  const auto home=spaces.begin()->second;
  auto space_for=[&](const base::DictValue& d,std::string_view field) {
    const auto it=spaces.find(Text(d,field)); return it==spaces.end()?home:it->second;
  };
  if(const auto* source_folders=session.FindList("folders")) {
    for(const auto& value:*source_folders) {
      const auto* f=value.GetIfDict(); if(!f) continue;
      const auto key=Text(*f,"id"); if(key.empty()) {p.Issue("folder","missing-identity");continue;}
      const auto parent=Text(*f,"parentId");
      const auto id=p.Add("folder/"+key,parent.empty()?"":ImportUUID(p.prefix+"/node/folder/"+parent),
          space_for(*f,"workspaceId"),"folder",Text(*f,"name"));
      if(!id.empty()) folders.emplace(key,id);
    }
  }
  auto tabs=[&](const base::ListValue& source_tabs,std::string scope) {
    for(size_t i=0;i<source_tabs.size();++i) {
      const auto* tab=source_tabs[i].GetIfDict(); if(!tab || tab->FindBool("isPrivate").value_or(false)) continue;
      const auto* entries=tab->FindList("entries");
      const int index=tab->FindInt("index").value_or(1);
      if(!entries || index<1 || static_cast<size_t>(index)>entries->size() || !(*entries)[index-1].is_dict()) {p.Issue(scope,"invalid-session-tab");continue;}
      const auto& entry=(*entries)[index-1].GetDict();
      const auto key=Text(*tab,"zenSyncId",Text(*tab,"zenPinnedId",scope+"/"+base::NumberToString(i)));
      const auto parent=folders.find(Text(*tab,"groupId"));
      const auto url=Text(entry,"url"); auto saved=url;
      if(const auto* initial=tab->FindDict("_zenPinnedInitialState"))
        if(const auto* e=initial->FindDict("entry")) saved=Text(*e,"url",url);
      const bool pinned=tab->FindBool("pinned").value_or(false);
      const auto id=p.Add("tab/"+key,parent==folders.end()?"":parent->second,space_for(*tab,"zenWorkspace"),"tab",
          Text(*tab,"zenStaticLabel",Text(entry,"title")),saved,
          tab->FindBool("zenEssential").value_or(false)?"favorite":pinned?"saved":"today");
      if(!id.empty()) {
        auto& n=p.nodes.back().GetDict(); n.Set("current_url",url);
        const int container=tab->FindInt("userContextId").value_or(0);
        if(container!=0 || container_spaces.contains(Text(*tab,"zenWorkspace"))) {
          n.Set("openable",false);n.Set("source_container",container);
          p.Issue(key,"container-isolation-choice-required");
        }
      }
    }
  };
  if(const auto* source_tabs=session.FindList("tabs")) tabs(*source_tabs,"sidebar");
  if(const auto* windows=session.FindList("windows")) for(size_t i=0;i<windows->size();++i) {
    const auto* w=(*windows)[i].GetIfDict();
    if(w && !w->FindBool("isPrivate").value_or(false))
      if(const auto* source_tabs=w->FindList("tabs")) tabs(*source_tabs,"window/"+base::NumberToString(i));
  }
}

// Crescent's own export (Settings › Advanced › Export Data, crescent-local-
// export v1 or v2): the Profile's Spaces with their icons, colours and looks,
// its sidebar folders in their places among the pins, pinned pages (names,
// emoji, Favorites), open tabs and split views, as one library.
// - Node keys don't depend on window or tab order: a page's own id (v2), else
//   what it is (Space, folder, address, name) and which copy of it in its
//   window, so a newer export pairs with the pages an earlier import made.
// - A pin every window shows is imported once.
// - Folders sit where they did among their list's pins ("before_pin", "slot").
// The Profile's theme and settings travel beside the library
// ("crescent_profile"), checked here and again when they are applied.
struct CrescentExportReader {
  struct Page {
    raw_ptr<const base::DictValue> tab;
    std::string key, space, folder, split;  // export ids; split is per window
    size_t window = 0;
    bool pinned = false, favorite = false;
  };
  raw_ref<Parser> p;
  std::map<std::string,std::string> spaces;          // export Space id -> library id
  std::vector<std::string> space_order;              // export Space ids
  std::map<std::string,const base::DictValue*> folder_records;
  std::vector<std::string> folder_order;             // export folder ids, as recorded
  std::map<std::string,std::string> folders;         // export folder id -> node id
  std::set<std::string> folders_started;
  std::map<std::pair<std::string,std::string>,std::vector<size_t>> pins;  // (Space, folder) -> pages
  std::map<std::pair<std::string,std::string>,std::vector<std::string>> children;  // (Space, parent) -> folders
  std::vector<Page> pages;
  std::set<size_t> emitted;
  std::map<std::pair<size_t,std::string>,std::string> splits;  // (window, split) -> node id

  static std::string Limited(const base::DictValue& d,const char* key,size_t limit) {
    const auto* text=d.FindString(key);
    return text && text->size()<=limit ? *text : std::string();
  }
  // The folder's export Space (only folders of the export's Spaces are kept).
  std::optional<std::string> FolderSpace(const std::string& id) const {
    const auto it=folder_records.find(id);
    if(it==folder_records.end()) return std::nullopt;
    return Text(*it->second,"space_id");
  }
  // A split view's node, made before its first pane.
  std::string SplitNode(const Page& page,const std::string& parent,const std::string& space_node,const char* category) {
    if(page.split.empty()) return parent;
    const auto at=splits.find({page.window,page.split});
    if(at!=splits.end()) return at->second.empty() ? parent : at->second;
    const auto node=p->Add("split/"+page.key,parent,space_node,"split","Split view",{},category);
    splits[{page.window,page.split}]=node;
    if(node.empty()) return parent;
    base::DictValue layout;
    layout.Set("layoutOrientation",page.tab->FindInt("splitLayout").value_or(0)==1?"vertical":"horizontal");
    const double ratio=page.tab->FindDouble("splitRatio").value_or(0.5);
    layout.Set("ratio",std::isfinite(ratio)?std::clamp(ratio,0.1,0.9):0.5);
    p->nodes.back().GetDict().Set("layout",std::move(layout));
    return node;
  }
  void AddPage(size_t index,const std::string& parent,const std::string& space_node,const char* category) {
    if(!emitted.insert(index).second) return;
    const Page& page=pages[index];
    const auto owner=SplitNode(page,parent,space_node,category);
    if(p->Add(page.key,owner,space_node,"tab",Text(*page.tab,"title"),Text(*page.tab,"url"),category).empty()) return;
    auto& node=p->nodes.back().GetDict();
    if(const auto name=Limited(*page.tab,"pinName",4096);!name.empty()) node.Set("custom_name",name);
    if(const auto emoji=Limited(*page.tab,"pinEmoji",32);!emoji.empty()) node.Set("emoji",emoji);
  }
  // A list of pinned pages and folders, in the order the sidebar showed it
  // (sidebar_outline.h): a folder sits before the pin "before_pin" names, at
  // the end when that is "", else at row "slot" (a split view is one row),
  // else where Crescent shows a folder with neither: at the top of a Space's
  // list, after a folder's own pins.
  void List(const std::string& space,const std::string& folder,const std::string& parent,size_t depth) {
    if(depth>kImportMaxDepth || p->exhausted) return;
    const auto space_node=spaces[space];
    const auto& list=pins[{space,folder}];
    std::vector<size_t> rows, row_of(list.size());  // each row's first pane; each pane's row start
    std::map<std::string,size_t> at_key;
    for(size_t i=0;i<list.size();++i) {
      const auto& page=pages[list[i]];
      at_key.emplace(page.key,i);
      const bool second_pane=i>0 && !page.split.empty() && pages[list[i-1]].split==page.split &&
                             pages[list[i-1]].window==page.window;
      if(!second_pane) rows.push_back(i);
      row_of[i]=rows.back();
    }
    const size_t unplaced=folder.empty()?0:list.size();
    std::vector<std::pair<size_t,std::string>> placed;  // (pane index it precedes, folder id)
    for(const auto& id:children[{space,folder}]) {
      if(folders_started.contains(id)) continue;
      const auto& record=*folder_records[id];
      const auto* before=record.FindString("before_pin");
      const auto slot=record.FindInt("slot");
      size_t at=unplaced;
      if(before && before->empty()) {
        at=list.size();
      } else if(const auto it=before?at_key.find("pin/"+*before):at_key.end();it!=at_key.end()) {
        at=row_of[it->second];
      } else if(slot) {
        const auto row=static_cast<size_t>(std::max(*slot,0));
        at=row<rows.size()?rows[row]:list.size();
      }
      placed.emplace_back(at,id);
    }
    std::stable_sort(placed.begin(),placed.end(),[](const auto& a,const auto& b){ return a.first<b.first; });
    size_t next=0;
    for(size_t i=0;i<=list.size();++i) {
      while(next<placed.size() && placed[next].first==i) Folder(placed[next++].second,parent,depth);
      if(i<list.size()) AddPage(list[i],parent,space_node,"saved");
    }
  }
  void Folder(const std::string& id,const std::string& parent,size_t depth) {
    if(!folders_started.insert(id).second) return;
    const auto& record=*folder_records[id];
    const auto space=FolderSpace(id).value_or(std::string());
    const auto node=p->Add("folder/"+id,parent,spaces[space],"folder",Text(record,"name"));
    if(node.empty()) return;  // Its pins sit at their Space (Read).
    auto& folder=p->nodes.back().GetDict();
    folder.Set("keep",true);  // A sidebar folder: made even when it holds no pins.
    // A folder with no "collapsed" in an export is open: the build that wrote it showed it open. (The sidebar now reads a missing key as shut, folder_registry.h; its own folders write the key.)
    folder.Set("collapsed",record.FindBool("collapsed").value_or(false));
    folders[id]=node;
    List(space,id,node,depth+1);
  }

  void Read(const base::DictValue& data,base::DictValue& profile) {
    const auto schema=Text(data,"schema");
    if(schema!="crescent-local-export/v1" && schema!="crescent-local-export/v2") {
      p->Issue("export","unsupported-crescent-export-schema"); return;
    }
    const auto* organization=data.FindDict("organization");
    const base::ListValue* space_list=nullptr;
    const base::ListValue* folder_list=nullptr;
    if(organization) {
      if(const auto* registry=organization->FindDict("crescent.workspace_registry")) space_list=registry->FindList("spaces");
      if(const auto* registry=organization->FindDict("crescent.sidebar_folders")) folder_list=registry->FindList("folders");
    }
    // An older export: its Spaces' looks are brought up (MigrateStoredLook) in the browser (BuildImportedOrganization), which knows the person's
    // themes; this parser's process does not. Each look is marked with the version it is of.
    const auto* exported_look=data.FindDict("appearance");
    const int defaults_version=exported_look?exported_look->FindInt(kExportDefaultsVersionKey).value_or(0):0;
    if(space_list) for(const auto& value:*space_list) {
      const auto* record=value.GetIfDict();if(!record) continue;
      const auto id=Text(*record,"id");
      if(id.empty() || id.size()>1024 || record->FindBool("draft").value_or(false) || spaces.contains(id)) continue;
      if(spaces.size()>=1024) { p->Issue("space/"+id,"capacity-exceeded"); break; }
      spaces.emplace(id,p->Space("space/"+id,Text(*record,"name")));
      space_order.push_back(id);
      auto& out=p->spaces.back().GetDict();
      for(const char* key:{"icon","color","color2"})
        if(const auto text=Limited(*record,key,64);!text.empty()) out.Set(key,text);
      // Kept only as a valid look, in the look's own form.
      if(const auto* look=record->FindDict("look")) {
        base::DictValue holder;
        holder.Set("look",look->Clone());
        if(const auto settings=SpaceLookSettings(holder,AppearanceMode::kSpectrum)) {
          out.Set("look",SpaceLookDict(*settings));
          if(defaults_version<kThemeDefaultsVersion) out.Set(kImportOldDefaultsKey,std::max(defaults_version,0));
        }
      }
    }
    if(space_order.empty()) {
      spaces.emplace("",p->Space("home","Home"));
      space_order.push_back("");
    }
    const auto first_space=space_order.front();
    if(folder_list) for(const auto& value:*folder_list) {
      const auto* record=value.GetIfDict();if(!record) continue;
      const auto id=Text(*record,"id");
      if(id.empty() || id.size()>1024 || folder_records.size()>=kImportMaxNodes || folder_records.contains(id)) continue;
      if(!spaces.contains(Text(*record,"space_id"))) { p->Issue("folder/"+id,"folder-without-space"); continue; }
      folder_records.emplace(id,record);
      folder_order.push_back(id);
    }
    // Each list's folders, in record order. A parent that isn't a folder of
    // the same Space makes the folder one of its Space's.
    for(const auto& id:folder_order) {
      const auto space=*FolderSpace(id);
      auto parent_id=Text(*folder_records[id],"parent_id");
      if(FolderSpace(parent_id)!=space) parent_id.clear();
      children[{space,parent_id}].push_back(id);
    }

    // Pages, keyed by what they are rather than where they were.
    const auto* windows=data.FindList("windows");
    if(windows && windows->size()>1024) { p->Issue("windows","capacity-exceeded"); windows=nullptr; }
    std::set<std::string> keys;
    std::map<std::string,size_t> today_copies;
    std::vector<size_t> favorites,today;
    if(windows) for(size_t w=0;w<windows->size();++w) {
      const auto* window=(*windows)[w].GetIfDict();
      const auto* tabs=window?window->FindList("tabs"):nullptr;
      if(!tabs) continue;
      std::map<std::string,size_t> copies;  // copies of a pin in this window
      for(const auto& value:*tabs) {
        const auto* tab=value.GetIfDict();if(!tab) continue;
        if(pages.size()>=kImportMaxNodes) { p->Issue("tabs","capacity-exceeded"); break; }
        Page page{.tab=tab,.window=w};
        page.pinned=tab->FindBool("pinned").value_or(false);
        page.favorite=page.pinned && tab->FindBool("favorite").value_or(false);
        page.space=Text(*tab,"space");
        if(!spaces.contains(page.space)) page.space=first_space;
        page.folder=page.pinned && !page.favorite ? Text(*tab,"folder") : std::string();
        if(!page.folder.empty() && FolderSpace(page.folder)!=page.space) page.folder.clear();
        page.split=Limited(*tab,"split",1024);
        const auto id=Limited(*tab,"id",128);
        // Without an id (v1): what the page is, hashed (an address can be long).
        const auto what=base::HexEncode(base::as_byte_span(base::SHA1HashString(
            page.space+"\n"+page.folder+"\n"+(page.favorite?"*":"")+Text(*tab,"url")+"\n"+Text(*tab,"pinName"))));
        if(page.pinned) {
          page.key=!id.empty() ? "pin/"+id : "pin/v1/"+what+"#"+base::NumberToString(copies[what]++);
          if(!keys.insert(page.key).second) continue;  // The same pin in another window.
        } else {
          page.key=!id.empty() ? "tab/"+id : "tab/v1/"+what+"#"+base::NumberToString(today_copies[what]++);
          while(!keys.insert(page.key).second) page.key+="+";  // A second tab with one id.
        }
        pages.push_back(page);
        const size_t index=pages.size()-1;
        if(page.favorite) favorites.push_back(index);
        else if(page.pinned) pins[{page.space,page.folder}].push_back(index);
        else today.push_back(index);
      }
    }
    for(size_t index:favorites) AddPage(index,"",spaces[first_space],"favorite");
    for(const auto& space:space_order) List(space,"","",0);
    // Folders a cycle left out sit at their Space.
    for(const auto& id:folder_order) if(!folders_started.contains(id)) Folder(id,"",0);
    // Pins whose folder couldn't be made (too deep, a name too long) too.
    for(const auto& [list,indexes]:pins)
      for(size_t index:indexes) AddPage(index,"",spaces[pages[index].space],"saved");
    for(size_t index:today) AddPage(index,"",spaces[pages[index].space],"today");

    // The Profile's look and Crescent's settings, read again when applied.
    if(const auto* appearance=data.FindDict("appearance")) {
      base::DictValue clean;
      const auto* theme=appearance->FindString("theme");
      const auto* given=appearance->FindDict("options");
      // A theme of the exporter's own says what it was (rules or name), so it can be remembered where it is missing.
      if(theme && ThemeChoiceKnown(*theme,given?given->FindDict(*theme):nullptr)) {
        clean.Set("theme",*theme);
        base::DictValue options;
        size_t own=0;
        if(given)
          for(const auto [each,value]:*given) {
            const auto* dict=value.GetIfDict();
            if(!dict || !ThemeChoiceKnown(each,dict) || (!ParseTheme(each) && ++own>config::kMaxUserThemes)) continue;
            options.Set(each,ThemeSettingsToDict(ThemeSettingsFromDict(ThemeRefFromStored(each,dict),dict)));
          }
        clean.Set("options",std::move(options));
        // Which defaults the options are of, for when they are applied (ImportAppearance).
        if(const auto version=appearance->FindInt(kExportDefaultsVersionKey)) clean.Set(kExportDefaultsVersionKey,*version);
        if(const auto* mode=appearance->FindString("mode")) clean.Set("mode",AppearanceModeName(ParseAppearanceMode(*mode)));
        profile.Set("appearance",std::move(clean));
      }
    }
    if(organization) {
      base::DictValue settings;
      for(const auto [key,value]:*organization) {
        // Crescent's own scalar settings only; which ones apply is decided
        // when they are applied (settings_features.h).
        if(!key.starts_with("crescent.") || key.size()>64 || settings.size()>=64) continue;
        if(value.is_bool() || value.is_int() || (value.is_string() && value.GetString().size()<=64)) settings.Set(key,value.Clone());
      }
      if(!settings.empty()) profile.Set("settings",std::move(settings));
    }
    // The Archive: closed pages, each in its Space as this import made it (a
    // Space the export doesn't list goes to the first, as a page does).
    if(const auto* archive=data.FindList("archive")) {
      auto records=ParseArchiveList(archive);
      for(auto& record:records) {
        const auto space=spaces.find(record.space);
        record.space=space!=spaces.end() ? space->second : spaces[first_space];
      }
      if(!records.empty()) profile.Set("archive",ArchiveListToValue(records));
    }
  }
};
}  // namespace

BrowserImportResult NormalizeBrowserImport(const base::DictValue& snapshot,
                                           const std::string& instance) {
  BrowserImportResult out;
  const auto browser=Text(snapshot,"browser"); const auto* profiles=snapshot.FindList("profiles");
  const auto* source_info=FindImportSource(browser);
  if(instance.empty() || !profiles || profiles->size()>256 || !source_info) {
    out.error="Unsupported source or Profile inventory"; return out;
  }
  auto inventory=profiles->Clone();
  std::set<std::string> inventory_keys;
  for(const auto& p:inventory) if(p.is_dict()) inventory_keys.insert(Text(p.GetDict(),"key"));
  if(const auto* state=snapshot.FindDict("local_state")) {
    if(const auto* cache=state->FindDictByDottedPath("profile.info_cache")) for(const auto [key,value]:*cache) {
      if(key=="Guest Profile" || key=="System Profile" || !value.is_dict() || inventory_keys.contains(key)) continue;
      base::DictValue p;p.Set("key",key);p.Set("name",Text(value.GetDict(),"name"));
      inventory.Append(std::move(p));inventory_keys.insert(key);
    }
  }
  if(inventory.empty() || inventory.size()>256) {out.error="Missing or excessive source Profile inventory";return out;}
  base::ListValue results; std::set<std::string> seen;
  size_t total_nodes=0,total_field_bytes=0;
  for(const auto& value:inventory) {
    const auto* source=value.GetIfDict(); if(!source) { out.error="Invalid Profile inventory"; return out; }
    const auto key=Text(*source,"key");
    if(key.empty() || !seen.insert(key).second) { out.error="Duplicate or missing Profile identity"; return out; }
    // A Crescent export names its source Profile, so importing it again (from
    // any folder) updates the Profile it made; an older file names none.
    std::string source_instance=instance;
    const auto* crescent_export=source_info->family==ImportFamily::kCrescent ? snapshot.FindDict("crescent_export") : nullptr;
    if(crescent_export)
      if(const auto export_id=Text(*crescent_export,"exportId");base::Uuid::ParseLowercase(export_id).is_valid())
        source_instance=ImportUUID("crescent-export/"+export_id);
    Parser parser(source_instance+"/"+browser+"/"+key);
    base::DictValue crescent_profile;
    if(!source_info->opaque_tab_store.empty() && source->FindBool("opaque_tab_store").value_or(false))
      parser.Issue("tabs",std::string(source_info->id)+"-native-tab-store-unverified-total-unknown");
    if(source_info->family==ImportFamily::kArc) {
      if(const auto* sidebar=snapshot.FindDict("arc")) Arc(*sidebar,key,parser,inventory_keys);
      // Windows: the running Arc held the file.
      else if(snapshot.FindBool("arc_held").value_or(false)) parser.Issue("sidebar","source-sidebar-locked");
      else parser.Issue("sidebar","missing-arc-sidebar");
    }
    if(source_info->family==ImportFamily::kChromium)
      if(const auto* session=source->FindDict("chromium_session")) {
        BookmarkTitles titles({source->FindDict("bookmarks"),source->FindDict("account_bookmarks")});
        ChromiumSession(*session,parser,titles);
      }
    // What the running browser held open, so it wasn't read (Windows).
    bool session_held=false;
    if(const auto* held=source->FindList("held_files")) for(const auto& file:*held) {
      if(!file.is_string()) continue;
      const auto& name=file.GetString();
      if(name=="session") {session_held=true;parser.Issue("sessions","source-session-locked");}
      else if(name=="bookmarks" || name=="account_bookmarks") parser.Issue(name,"source-bookmarks-locked");
      else if(name=="preferences" || name=="secure_preferences") parser.Issue(name,"source-settings-locked");
    }
    if(snapshot.FindBool("local_state_held").value_or(false)) parser.Issue("profile","source-names-locked");
    if(source_info->family==ImportFamily::kGecko) {
      if(const auto* session=source->FindDict("session")) Gecko(*session,parser);
      else if(!session_held) parser.Issue("session","missing-session");
    }
    if(source_info->family==ImportFamily::kCrescent) {
      if(crescent_export) CrescentExportReader{raw_ref(parser)}.Read(*crescent_export,crescent_profile);
      else parser.Issue("export","missing-crescent-export");
    }
    if(parser.spaces.empty()) parser.Space("home","Home");
    const auto home=*parser.spaces.front().GetDict().FindString("id");
    if(source->FindBool("bookmarks_locked").value_or(false)) parser.Issue("bookmarks","encrypted-bookmarks-locked");
    // Only an encrypted session, where no key can be had: it wasn't opened.
    if(source->FindBool("session_encrypted").value_or(false)) parser.Issue("sessions","encrypted-session-locked");
    // Encrypted copies the key didn't open, where an older plain copy was used.
    if(const auto* older=source->FindList("older_copies")) for(const auto& file:*older) {
      if(!file.is_string()) continue;
      const auto& name=file.GetString();
      if(name=="session") parser.Issue("sessions","encrypted-session-older-copy-used");
      else if(name=="bookmarks" || name=="account_bookmarks") parser.Issue(name,"encrypted-bookmarks-older-copy-used");
    }
    // Deleted bookmarks stay deleted: Vivaldi keeps them in a "trash" root,
    // Opera in custom_root's. Opera's other custom roots (Speed Dials,
    // Unsorted Bookmarks, its own Other Bookmarks, Pinboards) hold the
    // person's pages and come across as folders when they have any.
    // Bookmarks saved to the person's account (Chrome keeps them apart) join
    // the same bar and folders.
    auto bookmark_file=[&](const base::DictValue& bookmarks,const std::string& prefix) {
      auto trash=[&](const base::Value& root,const std::string& key) {
        const auto* list=root.is_dict()?root.GetDict().FindList("children"):nullptr;
        if(list && !list->empty()) parser.Issue("bookmark/"+key,"trash-not-imported");
      };
      const auto* roots=bookmarks.FindDict("roots");
      if(!roots) return;
      for(const auto [rk,root]:*roots) {
        if(!root.is_dict()) continue;
        if(rk=="trash") {trash(root,prefix+rk);continue;}
        if(rk=="custom_root") {
          for(const auto [ck,custom]:root.GetDict()) {
            if(!custom.is_dict()) continue;
            if(ck=="trash") {trash(custom,prefix+rk+"."+ck);continue;}
            const auto* children=custom.GetDict().FindList("children");
            if(children && !children->empty()) parser.Bookmarks(custom.GetDict(),"",home,prefix+rk+"."+ck,0);
          }
          continue;
        }
        parser.Bookmarks(root.GetDict(),"",home,prefix+rk,0);
      }
    };
    if(const auto* bookmarks=source->FindDict("bookmarks")) bookmark_file(*bookmarks,"");
    if(const auto* bookmarks=source->FindDict("account_bookmarks")) bookmark_file(*bookmarks,"account.");
    total_field_bytes+=parser.field_bytes;
    if(total_field_bytes>64*1024*1024) {out.error="Selected Profiles exceed the normalized text budget";return out;}
    auto library=parser.Finish();
    library.Set("source_profile",key); library.Set("source_browser",browser);
    std::string display_name=Text(*source,"name");
    if(crescent_export) display_name=std::string(base::TruncateUTF8ToByteSize(Text(*crescent_export,"profileName"),256));
    if(!crescent_profile.empty()) library.Set("crescent_profile",std::move(crescent_profile));
    if(display_name.empty()) {
      if(const auto* state=snapshot.FindDict("local_state")) {
        if(const auto* cache=state->FindDictByDottedPath("profile.info_cache"))
          if(const auto* entry=cache->FindDict(key)) display_name=Text(*entry,"name");
      }
    }
    library.Set("name",display_name.empty() ? browser+" "+key : display_name);
    // Extension metadata is projected explicitly; no source secrets/state copy.
    auto extension_issue=[&](std::string id,const char* reason) {
      auto* issues=library.FindList("issues"); if(issues->size()>=4096) return;
      base::DictValue issue;issue.Set("source_key",id.substr(0,1024));issue.Set("reason",reason);
      issues->Append(std::move(issue));
    };
    base::ListValue extensions;
    base::DictValue settings;
    // Opera keeps its records under "opsettings". A record can be split
    // across both files, so the parts are merged.
    for(const char* file:{"preferences","secure_preferences"}) for(const char* path:{"extensions.settings","extensions.opsettings"}) {
      const auto* prefs=source->FindDict(file); if(!prefs) continue;
      const auto* entries=prefs->FindDictByDottedPath(path); if(!entries) continue;
      if(entries->size()>4096) {extension_issue("extensions","extension-inventory-exceeds-budget");continue;}
      for(const auto [id,record]:*entries) {
        auto* existing=settings.FindDict(id);
        if(existing && record.is_dict()) existing->Merge(record.GetDict().Clone());
        else settings.Set(id,record.Clone());
      }
    }
    for(const auto [id,record]:settings) {
      if(id.size()!=32 || !std::ranges::all_of(id,[](char c){return c>='a'&&c<='p';}) || !record.is_dict()) {
        extension_issue(id,"invalid-extension-record");continue;
      }
      const auto& d=record.GetDict(); const auto location=d.FindInt("location").value_or(0);
      if(location==5 || location==10) continue;
      // Not the person's: placeholders with nothing installed (Edge keeps
      // these for extensions it may add), and extensions the browser itself
      // installed (Opera's own, Google Docs Offline).
      if(!d.FindInt("location") && !d.FindDict("manifest")) continue;
      if(d.FindBool("was_installed_by_default").value_or(false)) continue;
      base::DictValue e; e.Set("id",id); e.Set("status","pending");
      e.Set("from_webstore",d.FindBool("from_webstore").value_or(false));
      if(const auto* manifest=d.FindDict("manifest")) {
        e.Set("name",Text(*manifest,"name",id));
        e.Set("manifest_version",manifest->FindInt("manifest_version").value_or(0));
      }
      bool disabled=true;  // Unknown state is never enabled automatically.
      if(const auto* reasons=d.FindList("disable_reasons")) disabled=!reasons->empty();
      else if(const auto reason_bits=d.FindInt("disable_reasons")) disabled=*reason_bits!=0;
      else if(const auto state=d.FindInt("state")) disabled=*state!=1;
      // The source browser's blocklist verdict (Chromium's three records of it; anything but "not listed") leaves it
      // off whatever else the record says: it may have no disable reason.
      for(const char* record_key:{"blacklist_state","omaha_blocklist_state","extension_telemetry_service_blocklist_state"}) {
        const auto* verdict=d.Find(record_key);
        if(verdict && (!verdict->is_int() || verdict->GetInt()!=0)) {disabled=true;e.Set("blocklisted",true);}
      }
      if(location!=1) e.Set("from_webstore",false);
      e.Set("disabled",disabled);
      extensions.Append(std::move(e));
    }
    library.Set("extensions",std::move(extensions));
    std::string normalized;
    if(!base::JSONWriter::Write(library,&normalized)) {out.error="Snapshot digest serialization failed";return out;}
    library.Set("snapshot_digest",base::ToLowerASCII(base::HexEncode(crypto::hash::Sha256(normalized))));
    if(!IsValidImportedLibrary(library)) { out.error="Normalized graph failed validation"; return out; }
    total_nodes+=library.FindList("nodes")->size();
    if(total_nodes>kImportMaxNodes) {out.error="Selected Profiles exceed the total import budget";return out;}
    results.Append(std::move(library));
  }
  out.document.Set("version",1); out.document.Set("browser",browser);
  out.document.Set("profiles",std::move(results)); return out;
}

bool IsValidImportedLibrary(const base::DictValue& library) {
  if(library.empty()) return true;
  const auto* spaces=library.FindList("spaces"); const auto* nodes=library.FindList("nodes");
  if(library.FindInt("version")!=1 || !spaces || spaces->empty() || spaces->size()>1024 || !nodes || nodes->size()>kImportMaxNodes) return false;
  if(const auto* value=library.Find("issues")) {
    const auto* issues=value->GetIfList();if(!issues || issues->size()>4096) return false;
    for(const auto& issue:*issues) {
      const auto* d=issue.GetIfDict();
      if(!d || !d->FindString("source_key") || !d->FindString("reason")) return false;
    }
  }
  if(const auto* value=library.Find("extensions")) {
    const auto* entries=value->GetIfList();
    if(!entries || entries->size()>8192) return false;
    std::set<std::string> ids;
    for(const auto& item:*entries) {
      const auto* e=item.GetIfDict();if(!e) return false;
      const auto id=Text(*e,"id"),status=Text(*e,"status");
      if(id.size()!=32 || !std::ranges::all_of(id,[](char c){return c>='a'&&c<='p';}) ||
          !ids.insert(id).second || !e->FindBool("disabled").has_value() ||
          !e->FindBool("from_webstore").has_value() ||
          (status!="pending" && status!="installing" && status!="installed" && status!="already_present")) return false;
    }
  }
  std::set<std::string> space_ids; std::map<std::string,const base::DictValue*> index;
  for(const auto& value:*spaces) {
    const auto* s=value.GetIfDict(); if(!s) return false;
    const auto id=Text(*s,"id");
    if(!base::Uuid::ParseLowercase(id).is_valid() || !space_ids.insert(id).second || !s->FindString("name")) return false;
  }
  for(const auto& value:*nodes) {
    const auto* n=value.GetIfDict(); if(!n) return false;
    const auto id=Text(*n,"id"), kind=Text(*n,"kind");
    if(!base::Uuid::ParseLowercase(id).is_valid() || !index.emplace(id,n).second ||
        !space_ids.contains(Text(*n,"space_id")) || !n->FindString("parent_id") || !n->FindString("title") ||
        !n->FindString("category") || !n->FindString("source_key") ||
        (Text(*n,"category")!="saved" && Text(*n,"category")!="favorite" && Text(*n,"category")!="today" && Text(*n,"category")!="bookmark") ||
        (kind!="tab"&&kind!="folder"&&kind!="split")) return false;
    if(kind=="tab" && (!n->FindString("url") || !n->FindBool("openable").has_value() ||
        (*n->FindBool("openable") && !SafeURL(Text(*n,"url"))))) return false;
  }
  for(const auto& [id,n]:index) {
    std::string parent=Text(*n,"parent_id"); std::set<std::string> chain{id};
    while(!parent.empty()) {
      const auto it=index.find(parent);
      if(chain.size()>kImportMaxDepth+1 || it==index.end() || !chain.insert(parent).second ||
          Text(*it->second,"space_id")!=Text(*n,"space_id") || Text(*it->second,"kind")=="tab") return false;
      parent=Text(*it->second,"parent_id");
    }
  }
  return true;
}
bool QuarantineImportedExtension(const base::DictValue& library,const std::string& id) {
  if(const auto* entries=library.FindList("extensions")) for(const auto& value:*entries) {
    const auto* e=value.GetIfDict();
    if(e && Text(*e,"id")==id) {
      const auto state=Text(*e,"status");
      return state=="pending" || state=="installing";
    }
  }
  return false;
}
size_t ReconcileImportedExtensions(base::DictValue& library,const std::set<std::string>& installed_ids) {
  size_t count=0;
  if(auto* entries=library.FindList("extensions")) for(auto& item:*entries) {
    auto* e=item.GetIfDict();if(!e || !e->FindBool("from_webstore").value_or(false)) continue;
    const auto* id=e->FindString("id");const auto* status=e->FindString("status");
    if(id && status && installed_ids.contains(*id) && (*status=="pending" || *status=="installing")) {
      e->Set("status","already_present");++count;
    }
  }
  return count;
}
bool ArmImportedExtensionInstall(base::DictValue& library,const std::string& id) {
  if(!IsValidImportedLibrary(library)) return false;
  if(auto* entries=library.FindList("extensions")) for(auto& item:*entries) {
    auto& e=item.GetDict();
    if(Text(e,"id")==id && e.FindBool("from_webstore").value_or(false)) {
      e.Set("status","installing");return true;
    }
  }
  return false;
}
}  // namespace crescent
