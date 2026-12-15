#include "native/bootstrap/simple_handler.h"
#include "native/core/model.h"
#include "native/bootstrap/shell_state.h"
#include "native/bootstrap/shell_views.h"
#include "native/core/arc_import.h"
#include "include/cef_app.h"
#include "include/base/cef_callback.h"
#include "include/cef_command_line.h"
#include "include/cef_parser.h"
#include "include/cef_request_context.h"
#include "include/cef_request_context_handler.h"
#include <set>
#include "include/views/cef_browser_view.h"
#include "include/views/cef_box_layout.h"
#include "include/views/cef_browser_view_delegate.h"
#include "include/views/cef_window.h"
#include "include/views/cef_window_delegate.h"
#include "include/wrapper/cef_closure_task.h"
#include "include/wrapper/cef_helpers.h"
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <sstream>
using crescent::Model;
namespace fs=std::filesystem;
namespace {
class Shell;
Shell* shell=nullptr;
void ContextReady(std::string id);
void ImportPath(std::string path);
class ImportDialog:public CefRunFileDialogCallback { public:void OnFileDialogDismissed(const std::vector<CefString>& paths) override {if(!paths.empty())ImportPath(paths[0]);} private:IMPLEMENT_REFCOUNTING(ImportDialog);};
class ContextHandler:public CefRequestContextHandler { public: explicit ContextHandler(std::string id):id_(std::move(id)){} void OnRequestContextInitialized(CefRefPtr<CefRequestContext>) override {ContextReady(id_);} private:std::string id_;IMPLEMENT_REFCOUNTING(ContextHandler);};
std::list<CefRefPtr<CefBrowser>> browsers;
CefRefPtr<SimpleHandler> primary_client;
std::string DataURL(const std::string& html){return "data:text/html;base64,"+CefBase64Encode(html.data(),html.size()).ToString();}
std::string Str(CefRefPtr<CefDictionaryValue> d,const std::string& k){return d->GetString(k);}
class ViewDelegate:public CefBrowserViewDelegate {
 public:
 explicit ViewDelegate(bool sidebar=false):sidebar_(sidebar){}
 CefSize GetPreferredSize(CefRefPtr<CefView>) override{return CefSize(sidebar_?276:900,760);}
 cef_runtime_style_t GetBrowserRuntimeStyle() override{return CEF_RUNTIME_STYLE_ALLOY;}
 private:bool sidebar_;IMPLEMENT_REFCOUNTING(ViewDelegate);
};
class Shell:public CefWindowDelegate {
 public:
 Model model=Model::Fresh();
 crescent::ShellState state;
 std::map<std::string,std::string> pending_navigation;
 fs::path data;
 CefRefPtr<CefWindow> window;
 CefRefPtr<CefBrowserView> sidebar;
 CefRefPtr<CefPanel> content;
 std::map<std::string,CefRefPtr<CefBrowserView>> views;
 std::map<std::string,CefRefPtr<CefRequestContext>> contexts;
 std::set<std::string> ready_contexts;
 bool closing=false,loading=false;
 std::string message="Development build · local only";
 Shell(){
  shell=this;
  auto cmd=CefCommandLine::GetGlobalCommandLine();
  data=cmd->GetSwitchValue("crescent-data-dir").ToString();if(data.empty())data=fs::current_path()/".data";data=fs::absolute(data);
  fs::create_directories(data);Load();
  if(cmd->HasSwitch("url")){model.AddTab(crescent::NavigationURL(cmd->GetSwitchValue("url")));}
 }
 void Load(){
  bool loaded=state.Load(data,[&](const std::string& text){
  auto value=CefParseJSON(text,JSON_PARSER_RFC);if(!value||value->GetType()!=VTYPE_DICTIONARY){message="State unreadable; source preserved. Restore state.json.backup manually.";return false;}
  auto d=value->GetDictionary();if(d->GetInt("version")!=1){message="Unsupported state version; source preserved.";return false;}
  Model next;
  auto profiles=d->GetList("profiles"),spaces=d->GetList("spaces"),items=d->GetList("items");if(!profiles||!spaces||!items)return false;
  for(size_t i=0;i<profiles->GetSize();i++){auto p=profiles->GetDictionary(i);if(!p)return false;next.profiles.push_back({Str(p,"id"),Str(p,"name")});}
  for(size_t i=0;i<spaces->GetSize();i++){auto s=spaces->GetDictionary(i);if(!s)return false;next.spaces.push_back({Str(s,"id"),Str(s,"profileId"),Str(s,"name")});}
  for(size_t i=0;i<items->GetSize();i++){auto x=items->GetDictionary(i);if(!x)return false;crescent::Item t;t.id=Str(x,"id");t.space_id=Str(x,"spaceId");t.parent_id=Str(x,"parentId");t.kind=Str(x,"kind");t.title=Str(x,"title");t.url=Str(x,"url");t.saved_url=Str(x,"savedUrl");t.pinned=x->GetBool("pinned");t.orientation=Str(x,"orientation");t.focused_child=Str(x,"focusedChild");auto cs=x->GetList("children"),rs=x->GetList("ratios");if(cs)for(size_t j=0;j<cs->GetSize();j++)t.children.push_back(cs->GetString(j));if(rs)for(size_t j=0;j<rs->GetSize();j++)t.ratios.push_back(rs->GetDouble(j));next.items.push_back(t);}
  next.active_space=Str(d,"activeSpace");next.active_item=Str(d,"activeItem");if(next.profiles.empty()||next.spaces.empty()||!next.Validate().empty()){message="Invalid state tree rejected; original file preserved.";return false;}model=next;return true;
  });
  if(!loaded)message="State rejected; saving is disabled for this session. Original and backup preserved. Repair state.json, then restart.";
 }

 void Save(){
  if(!state.writable()){message="Saving disabled: repair state.json and restart. Original and backup preserved.";return;}
  if(!model.Validate().empty()){message="State validation failed; changes were not written.";return;}
  auto d=CefDictionaryValue::Create();d->SetInt("version",1);d->SetString("activeSpace",model.active_space);d->SetString("activeItem",model.active_item);
  auto ps=CefListValue::Create(),ss=CefListValue::Create(),ts=CefListValue::Create();
  for(auto& p:model.profiles){auto x=CefDictionaryValue::Create();x->SetString("id",p.id);x->SetString("name",p.name);ps->SetDictionary(ps->GetSize(),x);}
  for(auto& s:model.spaces){auto x=CefDictionaryValue::Create();x->SetString("id",s.id);x->SetString("profileId",s.profile_id);x->SetString("name",s.name);ss->SetDictionary(ss->GetSize(),x);}
  for(auto& t:model.items){auto x=CefDictionaryValue::Create();x->SetString("id",t.id);x->SetString("spaceId",t.space_id);x->SetString("parentId",t.parent_id);x->SetString("title",t.title);x->SetString("url",t.url);x->SetString("savedUrl",t.saved_url);x->SetString("kind",t.kind);x->SetString("orientation",t.orientation);x->SetString("focusedChild",t.focused_child);x->SetBool("pinned",t.pinned);auto cs=CefListValue::Create(),rs=CefListValue::Create();for(auto& c:t.children)cs->SetString(cs->GetSize(),c);for(auto r:t.ratios)rs->SetDouble(rs->GetSize(),r);x->SetList("children",cs);x->SetList("ratios",rs);ts->SetDictionary(ts->GetSize(),x);}
  d->SetList("profiles",ps);d->SetList("spaces",ss);d->SetList("items",ts);auto v=CefValue::Create();v->SetDictionary(d);auto json=CefWriteJSON(v,JSON_WRITER_PRETTY_PRINT).ToString();
  try{state.Save(data,json);}catch(const std::exception& e){message=std::string("Could not save: ")+e.what();}
 }
 CefRefPtr<CefRequestContext> Context(const std::string& space){
  auto* s=model.FindSpace(space);if(!s)return nullptr;auto id=s->profile_id;
  if(!model.profiles.empty()&&id==model.profiles.front().id)return CefRequestContext::GetGlobalContext();
  if(!contexts.count(id)){CefRequestContextSettings st;auto dir=data/id;fs::create_directories(dir);CefString(&st.cache_path)=dir.string();contexts[id]=CefRequestContext::CreateContext(st,new ContextHandler(id));}
  return ready_contexts.count(id)?contexts[id]:nullptr;
 }
 std::string SidebarHTML(){
  std::string html=R"HTML(<!doctype html><meta charset="utf-8"><meta name="color-scheme" content="dark light"><style>
  *{box-sizing:border-box}body{margin:0;padding:18px 13px;font:13px -apple-system,BlinkMacSystemFont,sans-serif;background:#191d2d;color:#e8eaf5}h1{font-size:22px;font-weight:600;margin:8px 0 20px;letter-spacing:-.7px}h1 span{color:#c8b7ff}h3{font-size:10px;letter-spacing:1.3px;color:#9c9db2;text-transform:uppercase;margin:22px 6px 7px}button,input,select{font:inherit;color:inherit;background:#292e43;border:0;border-radius:7px;padding:9px;width:100%;text-align:left}button{cursor:pointer;margin:2px 0}button:hover{background:#3a405a}input{outline:1px solid #41455f;margin:3px 0 9px}select{margin:3px 0}.row{display:flex;gap:5px;align-items:center}.row button:first-child{flex:1;overflow:hidden;text-overflow:ellipsis;white-space:nowrap}.row button:last-child{width:28px;padding:8px}.selected{background:#414563}.tools{display:grid;grid-template-columns:1fr 1fr;gap:5px;margin-top:8px}.muted{color:#9c9db2;font-size:11px;line-height:1.5}.leaf{padding-left:15px}footer{margin-top:25px}.badge{font-size:10px;color:#bdb2ed}a{color:inherit}</style>
  <h1><span>☾</span> Crescent <span class="badge">DEV</span></h1>
  <form onsubmit="go(pending,document.getElementById('address').value);return false"><input id="address" placeholder="Search or enter URL" aria-label="Address"></form>
  <div class="row"><button onclick="go('back')">← Back</button><button style="width:auto" onclick="go('reload')">↻</button></div>
  <h3>Profile / Space</h3><select aria-label="Switch Space" onchange="go('space',this.value)">)HTML";
  for(auto& s:model.spaces){auto* p=model.FindProfile(s.profile_id);html+="<option value='"+s.id+"'"+(s.id==model.active_space?" selected":"")+">"+crescent::EscapeHTML((p?p->name:"")+" / "+s.name)+"</option>";}
  html+="</select><div class='tools'><button onclick=\"ask('profile','New Profile name')\">+ Profile</button><button onclick=\"ask('newspace','New Space name')\">+ Space</button></div>";
  for(bool pinned:{true,false}){html+=pinned?"<h3>Pinned · ⌘D to toggle</h3>":"<h3>Today</h3>";bool any=false;for(auto& t:model.items){if(t.space_id!=model.active_space||!t.parent_id.empty()||t.pinned!=pinned)continue;any=true;std::string cls=t.id==model.active_item?"selected":"";std::string icon=t.kind=="split"?"◫ ":t.kind=="folder"?"▾ ":"◦ ";html+="<div class='row'><button class='"+cls+"' onclick=\"go('select','"+t.id+"')\">"+icon+crescent::EscapeHTML(t.title)+"</button><button aria-label='Close tab' onclick=\"go('close','"+t.id+"')\">×</button></div>";if(t.kind=="folder")for(auto& id:t.children)if(auto* c=model.FindItem(id))html+="<button class='leaf' onclick=\"go('select','"+id+"')\">"+crescent::EscapeHTML(c->title)+"</button>";}if(!any)html+="<p class='muted'>"+std::string(pinned?"Pin a page to keep it here.":"Open a page to get started.")+"</p>";}
  html+=R"HTML(<button onclick="go('new')">+ New tab <span class="muted">⌘T</span></button><div class="tools"><button onclick="go('pin')">Pin / unpin</button><button onclick="go('split')">Split next tab</button><button onclick="go('extensions')">Extensions</button><button onclick="go('import')">Import Arc…</button></div><footer><p class="muted">)HTML"+crescent::EscapeHTML(message)+R"HTML(</p></footer><script>
  function go(c,a=''){location.href='crescent://action/'+c+'?'+encodeURIComponent(a)}
  let pending='navigate';function ask(c,t){pending=c;let input=document.getElementById('address');input.placeholder=t;input.value='';input.focus()}
  document.addEventListener('keydown',e=>{if((e.metaKey||e.ctrlKey)&&e.key==='d'){e.preventDefault();go('pin')}})
  </script>)HTML";return html;
 }
 void RenderSidebar(){if(sidebar&&sidebar->GetBrowser())sidebar->GetBrowser()->GetMainFrame()->LoadURL(DataURL(SidebarHTML()));}
 CefRefPtr<CefBrowserView> View(const std::string& id){
  if(views.count(id))return views[id];auto* t=model.FindItem(id);if(!t)return nullptr;
  auto context=Context(t->space_id);if(!context)return nullptr;CefBrowserSettings bs;auto view=CefBrowserView::CreateBrowserView(new SimpleHandler(id),t->url.empty()?"about:blank":t->url,bs,nullptr,context,new ViewDelegate());if(view)views[id]=view;return view;
 }
 void ShowActive(){
  if(!content)return;content->RemoveAllChildViews();auto* t=model.FindItem(model.active_item);
  CefBoxLayoutSettings bs;bs.horizontal=true;bs.cross_axis_alignment=CEF_AXIS_ALIGNMENT_STRETCH;
  if(t&&t->kind=="split")bs.horizontal=t->orientation!="vertical";
  auto layout=content->SetToBoxLayout(bs);
  if(t&&t->kind=="tab"){auto view=View(t->id);if(view){content->AddChildView(view);layout->SetFlexForView(view,1);}}
  else if(t&&t->kind=="split"){for(size_t i=0;i<t->children.size();i++){auto view=View(t->children[i]);if(view){content->AddChildView(view);layout->SetFlexForView(view,std::max(1,static_cast<int>(t->ratios[i]*1000)));}}}
  content->Layout();if(window)window->Layout();RenderSidebar();
 }
 void Action(const std::string& cmd,const std::string& arg){
  if(closing)return;
  if(cmd=="navigate"){auto url=crescent::NavigationURL(arg);auto* t=model.FindItem(model.active_item);if(!t||t->kind!="tab"){model.AddTab(url);ShowActive();}else{t->url=url;pending_navigation[t->id]=url;auto v=View(t->id);if(crescent::NavigateReadyView(v,url))pending_navigation.erase(t->id);}}
  else if(cmd=="new"){model.AddTab("about:blank");ShowActive();FocusAddress();}
  else if(cmd=="pin")model.TogglePin();
  else if(cmd=="select"){if(auto* t=model.FindItem(arg)){model.active_space=t->space_id;model.active_item=arg;ShowActive();}}
  else if(cmd=="space"){if(model.FindSpace(arg)){model.active_space=arg;model.active_item.clear();ShowActive();}}
  else if(cmd=="profile"&&!arg.empty()&&arg.size()<100){auto p=Model::Id(),s=Model::Id();model.profiles.push_back({p,arg});model.spaces.push_back({s,p,"Home"});model.active_space=s;model.active_item.clear();ShowActive();}
  else if(cmd=="newspace"&&!arg.empty()&&arg.size()<100){auto* old=model.FindSpace(model.active_space);if(old){auto s=Model::Id();model.spaces.push_back({s,old->profile_id,arg});model.active_space=s;model.active_item.clear();ShowActive();}}
  else if(cmd=="close"){
   auto ids=crescent::SubtreeViewIds(model,arg);
   model.Close(arg);
   for(const auto& id:ids){
    pending_navigation.erase(id);
    auto it=views.find(id);
    if(it==views.end())continue;
    auto view=it->second;
    views.erase(it);
    if(auto b=view->GetBrowser())b->GetHost()->CloseBrowser(true);
   }
   ShowActive();
  }
  else if(cmd=="split"){auto current=model.active_item;for(auto& t:model.items){if(t.id!=current&&t.space_id==model.active_space&&t.kind=="tab"&&t.parent_id.empty()){auto id=t.id;model.SplitWith(id);break;}}ShowActive();}
  else if(cmd=="back"||cmd=="reload"){auto* t=model.FindItem(model.active_item);if(t&&views.count(t->id))if(auto b=views[t->id]->GetBrowser()){if(cmd=="back")b->GoBack();else b->Reload();}}
  else if(cmd=="extensions"){model.AddTab("chrome://extensions","Extensions");ShowActive();}
  else if(cmd=="sidebar"){model.sidebar_visible=!model.sidebar_visible;sidebar->SetVisible(model.sidebar_visible);window->Layout();}
  else if(cmd=="address"){FocusAddress();return;}
  else if(cmd=="import"){if(sidebar&&sidebar->GetBrowser())sidebar->GetBrowser()->GetHost()->RunFileDialog(FILE_DIALOG_OPEN,"Choose an Arc StorableSidebar.json copy","",{".json"},new ImportDialog());}
  Save();RenderSidebar();
 }
 void FocusAddress(){if(sidebar&&sidebar->GetBrowser()){sidebar->RequestFocus();sidebar->GetBrowser()->GetMainFrame()->ExecuteJavaScript("document.getElementById('address').focus()","crescent-ui",0);}}
 void OnWindowCreated(CefRefPtr<CefWindow> w) override {
  window=w;w->SetTitle("Crescent Browser · Development");CefBoxLayoutSettings bs;bs.horizontal=true;bs.cross_axis_alignment=CEF_AXIS_ALIGNMENT_STRETCH;auto layout=w->SetToBoxLayout(bs);
  CefBrowserSettings settings;sidebar=CefBrowserView::CreateBrowserView(primary_client,DataURL(SidebarHTML()),settings,nullptr,nullptr,new ViewDelegate(true));
  w->AddChildView(sidebar);content=CefPanel::CreatePanel(nullptr);w->AddChildView(content);layout->SetFlexForView(content,1);w->SetSize(CefSize(1240,820));w->Show();ShowActive();std::cerr<<"WINDOW_SIZE "<<w->GetBounds().width<<"x"<<w->GetBounds().height<<" CONTENT "<<content->GetBounds().width<<"x"<<content->GetBounds().height<<std::endl;
 }
 CefSize GetPreferredSize(CefRefPtr<CefView>) override{return CefSize(1240,820);}
 bool CanClose(CefRefPtr<CefWindow>) override{if(closing)return true;primary_client->CloseAllBrowsers(false);return false;}
 void OnWindowDestroyed(CefRefPtr<CefWindow>) override{window=nullptr;}
 cef_runtime_style_t GetWindowRuntimeStyle() override{return CEF_RUNTIME_STYLE_ALLOY;}
 IMPLEMENT_REFCOUNTING(Shell);
};
void ImportPath(std::string path){if(!shell)return;std::error_code ec;auto size=fs::file_size(path,ec);if(ec||size>32*1024*1024){shell->message="Import rejected: unreadable or over 32 MB.";shell->RenderSidebar();return;}std::ifstream in(path);std::string text((std::istreambuf_iterator<char>(in)),{});auto val=CefParseJSON(text,JSON_PARSER_RFC);auto result=crescent::ImportArc(val&&val->GetType()==VTYPE_DICTIONARY?val->GetDictionary():nullptr);if(!result.error.empty()){shell->message="Import rejected: "+result.error;}else{auto& m=shell->model;m.profiles.insert(m.profiles.end(),result.model.profiles.begin(),result.model.profiles.end());m.spaces.insert(m.spaces.end(),result.model.spaces.begin(),result.model.spaces.end());m.items.insert(m.items.end(),result.model.items.begin(),result.model.items.end());m.active_space=result.model.active_space;m.active_item.clear();shell->message="Imported "+std::to_string(result.model.items.size())+" sidebar records. "+result.warnings.back();shell->Save();shell->ShowActive();}shell->RenderSidebar();}
void ContextReady(std::string id){std::cerr<<"PROFILE_READY "<<id<<std::endl;if(!shell)return;shell->ready_contexts.insert(id);CefPostTask(TID_UI,base::BindOnce(+[]{if(shell&&!shell->closing)shell->ShowActive();}));}
}
SimpleHandler::SimpleHandler(std::string id):id_(std::move(id)){}
SimpleHandler* SimpleHandler::GetInstance(){return primary_client.get();}
class RuntimeProbeDelegate:public CefWindowDelegate,public CefBrowserViewDelegate { public:
 CefRefPtr<CefBrowserView> view;
 void OnWindowCreated(CefRefPtr<CefWindow> w) override {CefBrowserSettings st;view=CefBrowserView::CreateBrowserView(new SimpleHandler("runtime-probe"),CefCommandLine::GetGlobalCommandLine()->GetSwitchValue("url"),st,nullptr,nullptr,this);w->AddChildView(view);w->SetSize(CefSize(900,700));w->Show();}
 cef_runtime_style_t GetWindowRuntimeStyle() override{return CEF_RUNTIME_STYLE_CHROME;}
 cef_runtime_style_t GetBrowserRuntimeStyle() override{return CEF_RUNTIME_STYLE_CHROME;}
 void OnWindowDestroyed(CefRefPtr<CefWindow>) override{view=nullptr;}
 IMPLEMENT_REFCOUNTING(RuntimeProbeDelegate);
};
void CreateCrescentWindow(){std::cerr<<"CRESCENT_WINDOW_INIT"<<std::endl;primary_client=new SimpleHandler();if(CefCommandLine::GetGlobalCommandLine()->HasSwitch("crescent-runtime-probe")){CefWindow::CreateTopLevelWindow(new RuntimeProbeDelegate());}else CefWindow::CreateTopLevelWindow(new Shell());}
void SimpleHandler::OnAfterCreated(CefRefPtr<CefBrowser> b){
 std::cerr<<"BROWSER_CREATED "<<id_<<std::endl;browsers.push_back(b);
 if(!shell||id_.empty())return;
 // Creation can finish after its tab was closed or the app began quitting.
 if(shell->closing||!shell->model.FindItem(id_)||!shell->views.count(id_)){
  b->GetHost()->CloseBrowser(true);return;
 }
 auto pending=shell->pending_navigation.find(id_);
 if(pending!=shell->pending_navigation.end()){
  auto url=pending->second;shell->pending_navigation.erase(pending);
  b->GetMainFrame()->LoadURL(url);
 }
}
void SimpleHandler::OnBeforeClose(CefRefPtr<CefBrowser> b){std::cerr<<"BROWSER_CLOSED "<<id_<<std::endl;browsers.remove_if([&](auto& x){return x->IsSame(b);});if(browsers.empty()){if(shell&&shell->window)shell->window->Close();CefQuitMessageLoop();}}
void SimpleHandler::OnTitleChange(CefRefPtr<CefBrowser>,const CefString& title){if(id_.empty())return;if(shell)if(auto* t=shell->model.FindItem(id_)){t->title=title.ToString().empty()?"Untitled":title.ToString();shell->Save();shell->RenderSidebar();}if(title=="Crescent Extension Test Passed"){std::cout<<"EXTENSION_SMOKE_PASS"<<std::endl;if(CefCommandLine::GetGlobalCommandLine()->HasSwitch("crescent-smoke-test"))CloseAllBrowsers(true);}}
void SimpleHandler::OnAddressChange(CefRefPtr<CefBrowser>,CefRefPtr<CefFrame> f,const CefString& url){if(!shell||id_.empty()||!f->IsMain())return;if(auto* t=shell->model.FindItem(id_)){t->url=url;shell->Save();}}
bool SimpleHandler::OnBeforeBrowse(CefRefPtr<CefBrowser>,CefRefPtr<CefFrame> frame,CefRefPtr<CefRequest> request,bool,bool){
 if(!id_.empty())return false;auto u=request->GetURL().ToString();if(u.starts_with("crescent://action/")&&frame->IsMain()){
 auto q=u.find('?');auto cmd=u.substr(18,q==std::string::npos?std::string::npos:q-18);auto arg=q==std::string::npos?"":CefURIDecode(u.substr(q+1),false,static_cast<cef_uri_unescape_rule_t>(UU_SPACES|UU_PATH_SEPARATORS|UU_URL_SPECIAL_CHARS_EXCEPT_PATH_SEPARATORS)).ToString();
 CefPostTask(TID_UI,base::BindOnce(+[](std::string c,std::string a){if(shell)shell->Action(c,a);},cmd,arg));return true;}
 return !u.starts_with("data:text/html;base64,");
}
bool SimpleHandler::OnPreKeyEvent(CefRefPtr<CefBrowser>,const CefKeyEvent& e,CefEventHandle,bool*){
 if(e.type!=KEYEVENT_RAWKEYDOWN)return false;
#if defined(OS_MAC)
 bool modifier=(e.modifiers&EVENTFLAG_COMMAND_DOWN)!=0;
#else
 bool modifier=(e.modifiers&EVENTFLAG_CONTROL_DOWN)!=0;
#endif
 if(!modifier||(e.modifiers&EVENTFLAG_ALT_DOWN))return false;
 std::string cmd;switch(e.windows_key_code){case 'D':cmd="pin";break;case 'T':cmd="new";break;case 'L':cmd="address";break;case 'S':cmd="sidebar";break;case 'W':if(shell)cmd="close";break;default:return false;}
 std::string arg=cmd=="close"&&shell?shell->model.active_item:"";CefPostTask(TID_UI,base::BindOnce(+[](std::string c,std::string a){if(shell)shell->Action(c,a);},cmd,arg));return true;
}
bool SimpleHandler::OnBeforeDownload(CefRefPtr<CefBrowser>,CefRefPtr<CefDownloadItem>,const CefString& suggested,CefRefPtr<CefBeforeDownloadCallback> cb){auto name=crescent::SafeFilename(suggested);cb->Continue(name,true);return true;}
void SimpleHandler::OnLoadError(CefRefPtr<CefBrowser>,CefRefPtr<CefFrame>,ErrorCode code,const CefString& text,const CefString&){std::cerr<<"LOAD_ERROR "<<code<<" "<<text.ToString()<<std::endl;}
void SimpleHandler::OnLoadEnd(CefRefPtr<CefBrowser>,CefRefPtr<CefFrame> frame,int status){if(frame->IsMain())std::cerr<<"PAGE_LOADED "<<id_<<" "<<status<<std::endl;}
void SimpleHandler::ShowMainWindow(){if(shell&&shell->window){shell->window->Show();shell->window->Activate();}}
void SimpleHandler::CloseAllBrowsers(bool force){if(shell){shell->closing=true;shell->Save();}auto copy=browsers;for(auto& b:copy)b->GetHost()->CloseBrowser(force);}
bool SimpleHandler::IsClosing()const{return shell&&shell->closing;}
#if !defined(OS_MAC)
void SimpleHandler::PlatformTitleChange(CefRefPtr<CefBrowser>,const CefString&){}
void SimpleHandler::PlatformShowWindow(CefRefPtr<CefBrowser>){}
#endif
