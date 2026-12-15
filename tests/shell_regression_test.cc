#include "native/bootstrap/shell_state.h"
#include "native/bootstrap/shell_views.h"
#include <cstdlib>
#include <iostream>
#include <memory>

namespace fs = std::filesystem;
using namespace crescent;
void Check(bool value, const char* message) {
  if (!value) {
    std::cerr << message << '\n';
    std::exit(1);
  }
}
std::string Read(const fs::path& path) {
  std::ifstream input(path);
  return std::string((std::istreambuf_iterator<char>(input)), {});
}
struct Frame {
  std::string url;
  void LoadURL(const std::string& value) { url = value; }
};
struct Browser {
  Frame frame;
  Frame* GetMainFrame() { return &frame; }
};
struct View {
  std::shared_ptr<Browser> browser;
  std::shared_ptr<Browser> GetBrowser() { return browser; }
};

int main() {
  auto directory = fs::temp_directory_path() / ("crescent-state-test-" + Model::Id());
  fs::create_directory(directory);
  // Rejection is supplied by the CEF JSON parser. Regardless of why it rejects,
  // repeated autosave and quit-save attempts must not touch either recovery file.
  for (const auto& rejected : {"{corrupt", "{\"version\":99}", "{\"items\":[]}"}) {
    std::ofstream(directory / "state.json") << rejected;
    std::ofstream(directory / "state.json.backup") << "last good backup";
    ShellState state;
    Check(!state.Load(directory, [](const auto&) { return false; }), "Reject invalid load");
    Check(!state.Save(directory, "autosave"), "Autosave blocked after rejection");
    Check(!state.Save(directory, "quit-save"), "Quit save blocked after rejection");
    Check(Read(directory / "state.json") == rejected, "Rejected original remains intact");
    Check(Read(directory / "state.json.backup") == "last good backup", "Recovery backup remains intact");
    Check(!fs::exists(directory / "state.json.tmp"), "Blocked save creates no temp file");
  }
  std::ofstream(directory / "state.json") << "repaired";
  ShellState restarted;
  Check(restarted.Load(directory, [](const auto& text) { return text == "repaired"; }),
        "Restart accepts repaired state");
  Check(restarted.Save(directory, "updated"), "Valid state can save");
  Check(Read(directory / "state.json") == "updated" &&
        Read(directory / "state.json.backup") == "repaired", "Valid save rotates backup");
  fs::remove(directory / "state.json");
  ShellState fresh;
  Check(fresh.Load(directory, [](const auto&) { return false; }) &&
        fresh.Save(directory, "first save"), "Fresh profile can save");
  fs::remove_all(directory);

  std::shared_ptr<View> view;
  Check(!NavigateReadyView(view, "https://pending.example"), "Pending context does not dereference null view");
  view = std::make_shared<View>();
  Check(!NavigateReadyView(view, "https://pending.example"), "Pending browser defers navigation");
  view->browser = std::make_shared<Browser>();
  Check(NavigateReadyView(view, "https://latest.example") &&
        view->browser->frame.url == "https://latest.example", "Ready browser receives navigation");

  for (bool pinned : {false, true}) {
    auto model = Model::Fresh();
    auto a = model.AddTab("https://a.example");
    auto b = model.AddTab("https://b.example");
    model.active_item = a;
    model.SplitWith(b);
    auto split = model.active_item;
    Item inner, outer;
    inner.id = Model::Id(); inner.space_id = model.active_space;
    inner.kind = "folder"; inner.children = {split};
    outer.id = Model::Id(); outer.space_id = model.active_space;
    outer.kind = "folder"; outer.children = {inner.id}; outer.pinned = pinned;
    inner.parent_id = outer.id;
    model.FindItem(split)->parent_id = inner.id;
    model.items.push_back(inner); model.items.push_back(outer);
    auto unrelated = model.AddTab("https://unrelated.example");
    Check(model.Validate().empty(), "Nested fixture is valid");
    auto closed = SubtreeViewIds(model, outer.id);
    model.Close(outer.id);
    std::set<std::string> live_views{a, b, unrelated};
    for (const auto& id : closed) live_views.erase(id);
    Check(live_views == std::set<std::string>{unrelated}, "Closing nested folder unloads every pane only");
    Check((model.FindItem(a) != nullptr) == pinned, "Pinned model preserved; unpinned descendants removed");
    Check(model.Validate().empty(), "Close keeps valid model");
  }
  std::cout << "Shell recovery, navigation and subtree regressions passed\n";
}
