#include "native/bootstrap/simple_app.h"
#include "native/bootstrap/simple_handler.h"
#include "native/core/arc_import.h"
#include "include/cef_command_line.h"
#include "include/cef_parser.h"
#include "include/base/cef_callback.h"
#include "include/wrapper/cef_closure_task.h"
#include <fstream>
#include <iostream>
void SimpleApp::OnContextInitialized(){
 auto cmd=CefCommandLine::GetGlobalCommandLine();
 if(cmd->HasSwitch("crescent-import-test")){
  std::ifstream file(cmd->GetSwitchValue("crescent-import-test").ToString());std::string text((std::istreambuf_iterator<char>(file)),{});auto v=CefParseJSON(text,JSON_PARSER_RFC);auto result=crescent::ImportArc(v&&v->GetType()==VTYPE_DICTIONARY?v->GetDictionary():nullptr);
  bool good=result.error.empty()&&result.model.Validate().empty()&&result.model.items.size()==6;
  for(auto& i:result.model.items)if(i.kind=="split")good=good&&i.ratios==std::vector<double>({0.3,0.7})&&i.children.size()==2&&i.focused_child==i.children[1];
  auto invalid=v->Copy()->GetDictionary();invalid->GetDictionary("sidebar")->GetList("containers")->GetDictionary(1)->GetList("items")->SetString(0,"wrong-id");auto bad=crescent::ImportArc(invalid);good=good&&!bad.error.empty();
  std::cout<<(good?"IMPORT_TEST_PASS":"IMPORT_TEST_FAIL")<<" profiles="<<result.model.profiles.size()<<" spaces="<<result.model.spaces.size()<<" items="<<result.model.items.size()<<" error="<<result.error<<std::endl;
  CefPostTask(TID_UI,base::BindOnce(&CefQuitMessageLoop));return;
 }
 CreateCrescentWindow();
}
