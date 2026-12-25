// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/shared_files_dialog.h"

#include <unistd.h>

#include <algorithm>
#include <cstddef>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "base/command_line.h"
#include "base/files/file_path.h"
#include "base/files/file_util.h"
#include "base/functional/bind.h"
#include "base/functional/callback.h"
#include "base/functional/callback_helpers.h"
#include "base/location.h"
#include "base/memory/raw_ptr.h"
#include "base/memory/raw_ref.h"
#include "base/memory/ref_counted.h"
#include "base/memory/scoped_refptr.h"
#include "base/memory/weak_ptr.h"
#include "base/no_destructor.h"
#include "base/path_service.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/utf_string_conversions.h"
#include "base/task/sequenced_task_runner.h"
#include "base/task/sequenced_task_runner_helpers.h"
#include "base/task/task_traits.h"
#include "base/task/thread_pool.h"
#include "chrome/browser/browser_process.h"
#include "chrome/browser/download/download_prefs.h"
#include "chrome/browser/lifetime/browser_shutdown.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/profiles/profile_attributes_entry.h"
#include "chrome/browser/profiles/profile_attributes_storage.h"
#include "chrome/browser/profiles/profile_manager.h"
#include "chrome/browser/search_engines/template_url_service_factory.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/browser_window/public/desktop_browser_window_capabilities.h"
#include "chrome/browser/ui/select_file_policy/chrome_select_file_policy.h"
#include "chrome/browser/ui/tabs/tab_strip_model.h"
#include "chrome/common/chrome_constants.h"
#include "chrome/common/chrome_paths.h"
#include "chrome/common/pref_names.h"
#include "components/constrained_window/constrained_window_views.h"
#include "components/os_crypt/async/common/encryptor.h"
#include "components/prefs/pref_service.h"
#include "components/search_engines/template_url.h"
#include "components/search_engines/template_url_service.h"
#include "crescent/code_trust_prompt.h"
#include "crescent/config_service.h"
#include "crescent/keychain_retry.h"
#include "crescent/safe_mode.h"
#include "crescent/shared_files.h"
#include "crescent/subtle_scroll.h"
#include "native/core/config/bundle.h"
#include "native/core/config/bundle_disk.h"
#include "native/core/config/code_item.h"
#include "native/core/config/code_trust.h"
#include "ui/base/interaction/element_identifier.h"
#include "ui/base/metadata/metadata_header_macros.h"
#include "ui/base/metadata/metadata_impl_macros.h"
#include "ui/base/models/dialog_model.h"
#include "ui/color/color_id.h"
#include "ui/color/color_variant.h"
#include "ui/gfx/font.h"
#include "ui/gfx/font_list.h"
#include "ui/gfx/geometry/insets.h"
#include "ui/gfx/geometry/size.h"
#include "ui/gfx/text_constants.h"
#include "ui/shell_dialogs/select_file_dialog.h"
#include "ui/shell_dialogs/selected_file_info.h"
#include "ui/views/accessibility/view_accessibility.h"
#include "ui/views/bubble/bubble_dialog_model_host.h"
#include "ui/views/controls/button/button.h"
#include "ui/views/controls/button/checkbox.h"
#include "ui/views/controls/button/md_text_button.h"
#include "ui/views/controls/focus_ring.h"
#include "ui/views/controls/label.h"
#include "ui/views/controls/scroll_view.h"
#include "ui/views/layout/box_layout.h"
#include "ui/views/view.h"
#include "ui/views/widget/widget.h"

namespace crescent {

namespace {

static_assert(std::string_view(kExtensionKeysPref) == prefs::kExtensionCommands);

constexpr int kDialogWidth = 640;
constexpr int kListHeight = 360;
constexpr int kBelowHeight = 72;
constexpr int kBoxInset = 8;
constexpr int kTextWidth = kDialogWidth - 2 * kBoxInset - 16;  // and the scroll bar
constexpr int kItemIndent = 32;                                // the tick box

// A window holds only so many labels. An item with more in it than what is left is shown without a tick box and says so: what cannot be shown whole cannot be agreed to.
constexpr size_t kMostLabels = 6000;
constexpr size_t kMostRows = 1000;  // of things that are here, when saving

constexpr char16_t kFileName[] = u"My Crescent setup";

DEFINE_LOCAL_ELEMENT_IDENTIFIER_VALUE(kSharedFileField);

// What one dialog shows and works on, read on the file sequence and not changed afterwards.
struct Shown {
  Shown();
  Shown(const Shown&) = delete;
  Shown& operator=(const Shown&) = delete;
  ~Shown();
  std::string problem;  // a sentence: nothing can be shown
  std::vector<std::string> notes;  // sentences for the top: what an earlier run left and nobody but the person can judge
  // To save.
  config::BundleHere here;
  config::BundleShareList list;
  // To open.
  std::string file_name;
  config::BundlePlan plan;
  std::vector<config::BundleName> look_for;
};
Shown::Shown() = default;
Shown::~Shown() = default;
using ShownRef = scoped_refptr<base::RefCountedData<Shown>>;
using Made = base::RefCountedData<config::MadeBundle>;
using Writes = base::RefCountedData<config::BundleWrites>;

// What came of an Add.
struct Added {
  Added();
  Added(Added&&);
  Added& operator=(Added&&);
  ~Added();
  std::vector<std::pair<size_t, std::string>> items;  // a place in BundlePlan::items(), and why it was not written, in words that follow the id; empty: it was
  std::vector<std::string> notes;
};
Added::Added() = default;
Added::Added(Added&&) = default;
Added& Added::operator=(Added&&) = default;
Added::~Added() = default;
using AddedCallback = base::OnceCallback<void(Added)>;

// A window that a dialog was asked for in, and the widget it opens over.
struct Place {
  Place(base::WeakPtr<BrowserWindowInterface> browser_window, base::WeakPtr<views::Widget> over);
  Place(const Place&);
  Place& operator=(const Place&);
  ~Place();
  base::WeakPtr<BrowserWindowInterface> browser;
  base::WeakPtr<views::Widget> parent;
};
Place::Place(base::WeakPtr<BrowserWindowInterface> browser_window, base::WeakPtr<views::Widget> over) : browser(std::move(browser_window)), parent(std::move(over)) {}
Place::Place(const Place&) = default;
Place& Place::operator=(const Place&) = default;
Place::~Place() = default;

bool Quitting() { return browser_shutdown::HasShutdownStarted() || browser_shutdown::IsTryingToQuit(); }

// Not in a window that is closing, also while its pages are still asked or its widget is still there, and in none once the browser quits. As the crash note's.
bool CanShow(const Place& place) {
  const auto& browser = place.browser;
  return !Quitting() && browser && !browser->IsDeleteScheduled() && !browser->capabilities()->IsAttemptingToCloseBrowser() && !browser->GetTabStripModel()->closing_all() &&
         place.parent && !place.parent->IsClosed();
}

// ---- What this thread knows ----

SharedFileFacts FactsNow() {
  SharedFileFacts facts;
  AddLocalState(g_browser_process->local_state(), facts);
  const ConfigService* const service = ConfigService::Get();
  facts.homes = HomeFolders(service ? service->home_folder() : base::FilePath());
  ProfileManager* const manager = g_browser_process->profile_manager();
  if (!manager) return facts;
  std::set<base::FilePath> loaded;
  std::vector<std::string> words;
  bool words_known = true;
  for (Profile* const profile : manager->GetLoadedProfiles()) {
    if (!profile || !profile->IsRegularProfile()) continue;
    loaded.insert(profile->GetPath());
    AddProfile(profile->GetPrefs(), facts);
    TemplateURLService* const engines = TemplateURLServiceFactory::GetForProfile(profile);
    if (!engines || !engines->loaded()) {
      if (engines) engines->Load();  // known the next time
      words_known = false;
      continue;
    }
    for (const TemplateURL* const engine : engines->GetTemplateURLs()) words.push_back(base::UTF16ToUTF8(engine->keyword()));
  }
  for (const ProfileAttributesEntry* const entry : manager->GetProfileAttributesStorage().GetAllProfilesAttributes()) {
    const base::FilePath folder = entry->GetPath();
    if (loaded.contains(folder)) continue;
    facts.profile_files.push_back(folder.Append(chrome::kPreferencesFilename));
    words_known = false;  // its search engines are in a database that only the Profile opens
  }
  facts.profiles_known = true;
  if (words_known) facts.search_keywords = std::move(words);
  return facts;
}

// Whether this run leaves the person's own config folder alone: it may not change it, or it only borrows it, told by which folder it is.
bool FolderIsNotOurs(const ConfigService& service) { return !service.may_change_files() || service.persons_folder_elsewhere(); }

config::BundlePlaces PlacesOf(const ConfigService& service) {
  config::BundlePlaces places;
  places.config_folder = service.config_folder().AsUTF8Unsafe();
  places.home_folder = service.home_folder().AsUTF8Unsafe();
  places.defaults_folder = service.defaults_folder().AsUTF8Unsafe();
  base::FilePath data;
  if (base::PathService::Get(chrome::DIR_USER_DATA, &data)) places.data_folder = data.AsUTF8Unsafe();
  places.persons_folder = service.persons_folder().AsUTF8Unsafe();  // the core looks which folder it is, each time it opens one
  places.may_write = !FolderIsNotOurs(service) && !service.safe_mode_on() && !places.data_folder.empty();
  return places;
}

// ---- On the file sequence ----

ShownRef ReadForSharing(const config::BundlePlaces& places, SharedFileFacts facts) {
  auto shown = base::MakeRefCounted<base::RefCountedData<Shown>>();
  shown->data.notes = config::RemoveBundleLeftovers(places);
  shown->data.here = config::LookForBundle(places, FactsForSharedFiles(std::move(facts), base::FilePath::FromUTF8Unsafe(places.defaults_folder)), std::nullopt);
  shown->data.problem = shown->data.here.problem;
  if (shown->data.problem.empty() && shown->data.here.homes.empty()) {
    shown->data.problem = "Nothing can be shared now: Crescent could not find out where your home folder is, so it cannot look for its path in your files.";
  }
  if (!shown->data.problem.empty()) return shown;
  shown->data.list = config::ListShareable(shown->data.here);
  return shown;
}

ShownRef ReadForAdding(config::Bundle bundle, const std::string& file_name, const config::BundlePlaces& places, SharedFileFacts facts) {
  auto shown = base::MakeRefCounted<base::RefCountedData<Shown>>();
  shown->data.notes = config::RemoveBundleLeftovers(places);
  shown->data.problem = config::BundleCannotWrite(places);
  if (!shown->data.problem.empty()) return shown;
  shown->data.file_name = file_name;
  shown->data.look_for = bundle.FoldersToRead();
  shown->data.plan = config::PlanBundle(
      std::move(bundle), config::LookForBundle(places, FactsForSharedFiles(std::move(facts), base::FilePath::FromUTF8Unsafe(places.defaults_folder)), shown->data.look_for));
  return shown;
}

scoped_refptr<Writes> ChooseOnDisk(ShownRef shown, const std::set<size_t>& ticked, const config::BundlePlaces& places, SharedFileFacts facts) {
  return base::MakeRefCounted<Writes>(shown->data.plan.Choose(
      ticked, config::LookForBundle(places, FactsForSharedFiles(std::move(facts), base::FilePath::FromUTF8Unsafe(places.defaults_folder)), shown->data.look_for)));
}

config::BundleWritten WriteOnDisk(ShownRef shown, scoped_refptr<Writes> writes, size_t number, const config::BundlePlaces& places, SharedFileFacts facts,
                                  scoped_refptr<const os_crypt_async::Encryptor> encryptor) {
  return config::WriteOfBundle(places, FactsForSharedFiles(std::move(facts), base::FilePath::FromUTF8Unsafe(places.defaults_folder)), shown->data.look_for, writes->data, number,
                               SharedFileHands(base::FilePath::FromUTF8Unsafe(places.config_folder), base::FilePath::FromUTF8Unsafe(places.data_folder), shown->data.file_name,
                                               std::move(encryptor)));
}

// ---- The system's panels ----

// The path a test gives in place of a panel, which cannot open in a headless browser. Only in a build that is no release, and there only with the switch that lets a program press
// every button of the browser's own windows anyway: whoever can start the browser with these two needs neither. A press in Settings still comes first, and the dialog still shows
// everything and waits for its own button.
std::optional<base::FilePath> TestPath([[maybe_unused]] ui::SelectFileDialog::Type type) {
#if !defined(OFFICIAL_BUILD)
  const base::CommandLine& line = *base::CommandLine::ForCurrentProcess();
  if (line.HasSwitch("enable-ui-devtools")) {
    const base::FilePath path = line.GetSwitchValuePath(type == ui::SelectFileDialog::SELECT_SAVEAS_FILE ? "crescent-test-share-to" : "crescent-test-open-from");
    if (!path.empty()) return path;
  }
#endif
  return std::nullopt;
}

constexpr char16_t kPanelsOff[] = u"Opening and saving files is turned off here.";
// Whether both policies for the system's panels, the browser's and the Profile's, let one open.
bool MayAskForFiles(const PrefService* profile_prefs) {
  if (!ChromeSelectFilePolicy::FileSelectDialogsAllowed()) return false;
  const PrefService::Preference* const allowed = profile_prefs ? profile_prefs->FindPreference(prefs::kAllowFileSelectionDialogs) : nullptr;
  return !allowed || !allowed->GetValue()->is_bool() || allowed->GetValue()->GetBool();
}

// One Open or Save panel. It owns itself until the panel has an answer, so whoever asked may be gone by then.
class PathPanel final : public ui::SelectFileDialog::Listener {
 public:
  using Done = base::OnceCallback<void(std::optional<base::FilePath>)>;  // none: no path was chosen

  // False, and nothing opens and `done` is not run: a policy of the Profile or of the browser turns panels off. It is asked each time, and before a test's way in.
  static bool Start(const PrefService* profile_prefs, ui::SelectFileDialog::Type type, const std::u16string& title, const base::FilePath& at, gfx::NativeWindow parent, Done done) {
    if (!MayAskForFiles(profile_prefs)) return false;
    if (std::optional<base::FilePath> path = TestPath(type)) {
      base::SequencedTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE, base::BindOnce(std::move(done), std::move(path)));
      return true;
    }
    auto* const panel = new PathPanel(std::move(done));
    if (!panel->dialog_) {
      panel->Finish(std::nullopt);
      return true;
    }
    ui::SelectFileDialog::FileTypeInfo types;
    types.extensions = {{FILE_PATH_LITERAL("crescent-bundle")}};
    types.extension_description_overrides = {u"Shared Crescent setup"};
    types.include_all_files = type == ui::SelectFileDialog::SELECT_OPEN_FILE;  // it is read strictly, whatever it is called
    panel->dialog_->SelectFile(type, title, at, &types, 1, FILE_PATH_LITERAL("crescent-bundle"), parent);
    return true;
  }

  PathPanel(const PathPanel&) = delete;
  PathPanel& operator=(const PathPanel&) = delete;

  // ui::SelectFileDialog::Listener:
  void FileSelected(const ui::SelectedFileInfo& file, int) override { Finish(file.file_path); }
  void FileSelectionCanceled() override { Finish(std::nullopt); }

 private:
  friend class base::DeleteHelper<PathPanel>;
  explicit PathPanel(Done done);
  ~PathPanel() override;

  void Finish(std::optional<base::FilePath> path) {
    std::move(done_).Run(std::move(path));
    // Not here: the panel can be the caller, and on Linux (GTK) it uses itself after this.
    base::SequencedTaskRunner::GetCurrentDefault()->DeleteSoon(FROM_HERE, this);
  }

  Done done_;
  scoped_refptr<ui::SelectFileDialog> dialog_;
};
// The policy is given no page: a page can go away while the panel is open.
PathPanel::PathPanel(Done done) : done_(std::move(done)), dialog_(ui::SelectFileDialog::Create(this, std::make_unique<ChromeSelectFilePolicy>(nullptr))) {}
PathPanel::~PathPanel() {
  if (dialog_) dialog_->ListenerDestroyed();
}

base::FilePath FolderForFiles(Profile* profile) {
  const DownloadPrefs* const downloads = DownloadPrefs::FromBrowserContext(profile);
  return downloads ? downloads->SaveFilePath() : base::GetHomeDir();
}

// How a save ended. None: no path was chosen.
using SaveAnswer = base::OnceCallback<void(std::optional<config::BundleSaved>)>;

// Writes exactly the text that was made for what was ticked when Save… was pressed. A quit does not wait for it: the folder can be on a server that does not answer. The file has another
// name until it is whole, so a quit in the middle leaves the old file or the new one, and at worst a file called .crescent-tmp-…. (Only a new file on a disk that cannot rename without
// replacing is written under its own name, and can then be cut short.)
void SaveMade(scoped_refptr<Made> made, SaveAnswer done, std::optional<base::FilePath> path) {
  if (!path) {
    std::move(done).Run(std::nullopt);
    return;
  }
  base::ThreadPool::PostTaskAndReplyWithResult(
      FROM_HERE, {base::MayBlock(), base::TaskPriority::USER_BLOCKING, base::TaskShutdownBehavior::CONTINUE_ON_SHUTDOWN},
      base::BindOnce([](scoped_refptr<Made> bundle, base::FilePath to) { return std::optional<config::BundleSaved>(config::SaveBundleFile(to.value(), bundle->data.text)); },
                     std::move(made), *std::move(path)),
      std::move(done));
}

// ---- Texts ----

const gfx::FontList& FixedFont() {
  static const base::NoDestructor<gfx::FontList> font(std::vector<std::string>{"Menlo", "Consolas", "DejaVu Sans Mono", "monospace"}, gfx::Font::NORMAL, 12, gfx::Font::Weight::NORMAL);
  return *font;
}

enum class Look { kPlain, kHeading, kFixed };

// Plain text, left to right, that wraps and is never elided or cut: no markup, no links and no mnemonics.
void AddOneLabel(views::View* parent, const std::string& text, int width, Look look) {
  auto* const label = parent->AddChildView(std::make_unique<views::Label>(base::UTF8ToUTF16(text)));
  label->SetMultiLine(true);
  label->SetMaxLines(0);
  label->SetElideBehavior(gfx::NO_ELIDE);
  label->SetAllowCharacterBreak(true);  // a path or a long line has no spaces
  label->SetDirectionalityMode(gfx::DirectionalityMode::DIRECTIONALITY_FORCE_LTR);
  label->SetHorizontalAlignment(gfx::ALIGN_LEFT);
  label->SetMaximumWidth(width);
  label->SetSelectable(true);
  if (look == Look::kFixed) label->SetFontList(FixedFont());
  if (look == Look::kHeading) label->SetFontList(label->font_list().DeriveWithWeight(gfx::Font::Weight::SEMIBOLD));
}

// One label for each piece, as the approval prompt does: Chromium lays out no more than 10,000 characters of a label and shows the rest as nothing.
void AddText(views::View* parent, const std::string& text, int width, Look look = Look::kPlain) {
  if (text.empty()) return;
  for (const config::DisplayChunk& chunk : config::ChunkForDisplay(text, config::kMaxDisplayChunkBytes)) {
    std::string piece = chunk.text;
    if (!piece.empty() && piece.back() == '\n') piece.pop_back();  // the next label's own line makes it again
    if (!piece.empty() && piece.back() == '\r') piece.pop_back();
    AddOneLabel(parent, piece, width, look);
    if (chunk.continues) AddOneLabel(parent, "(this line goes on)", width, Look::kPlain);
  }
}
size_t LabelsOf(const std::string& text) { return 1 + 2 * (text.size() / config::kMaxDisplayChunkBytes); }

std::unique_ptr<views::View> Column(int gap, const gfx::Insets& inset = gfx::Insets()) {
  auto view = std::make_unique<views::View>();
  view->SetLayoutManager(std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kVertical, inset, gap));
  return view;
}

// ---- One file of an item ----

// Its name and its note, always, and its text after a press on Show.
class SharedFileRow : public views::View {
  METADATA_HEADER(SharedFileRow, views::View)

 public:
  SharedFileRow(ShownRef keep, const config::BundleShownFile& file, int width);
  SharedFileRow(const SharedFileRow&) = delete;
  SharedFileRow& operator=(const SharedFileRow&) = delete;
  ~SharedFileRow() override;

 private:
  void Toggle();

  const ShownRef keep_;  // what `file_` is in
  const raw_ref<const config::BundleShownFile> file_;
  const int width_;
  raw_ptr<views::MdTextButton> button_ = nullptr;
  raw_ptr<views::View> text_ = nullptr;
};
SharedFileRow::SharedFileRow(ShownRef keep, const config::BundleShownFile& file, int width) : keep_(std::move(keep)), file_(file), width_(width) {
  SetLayoutManager(std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kVertical, gfx::Insets(), 2));
  AddText(this, file_->path, width_, Look::kFixed);
  AddText(this, file_->note, width_);
  if (file_->text.empty()) return;
  auto* const row = AddChildView(std::make_unique<views::View>());
  row->SetLayoutManager(std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kHorizontal));
  button_ = row->AddChildView(std::make_unique<views::MdTextButton>(base::BindRepeating(&SharedFileRow::Toggle, base::Unretained(this)), u"Show"));
  button_->GetViewAccessibility().SetName(u"Show " + base::UTF8ToUTF16(file_->path));
  text_ = AddChildView(Column(0, gfx::Insets::VH(4, 0)));
  text_->SetVisible(false);
}
SharedFileRow::~SharedFileRow() = default;

void SharedFileRow::Toggle() {
  const bool show = !text_->GetVisible();
  if (show) AddText(text_, file_->text, width_, Look::kFixed);
  else text_->RemoveAllChildViews();
  text_->SetVisible(show);
  button_->SetText(show ? u"Hide" : u"Show");
  button_->GetViewAccessibility().SetName((show ? u"Hide " : u"Show ") + base::UTF8ToUTF16(file_->path));
}

BEGIN_METADATA(SharedFileRow)
END_METADATA

// ---- One item ----

struct ItemText {
  ItemText();
  ~ItemText();
  std::string title;                // "A theme: Harbor"
  std::string id;
  std::string reason;               // why there is no tick box, in words that follow the id
  std::vector<std::string> before;  // warnings and what it needs: above the rest
};
ItemText::ItemText() = default;
ItemText::~ItemText() = default;

size_t LabelsOf(const ItemText& text, const config::BundleView& view) {
  size_t labels = 4 + LabelsOf(text.title) + LabelsOf(text.id) + LabelsOf(text.reason);
  const std::vector<std::string>* const lists[] = {&text.before, &view.facts, &view.sites, &view.addresses};
  for (const std::vector<std::string>* const list : lists) {
    for (const std::string& line : *list) labels += LabelsOf(line);
  }
  for (const config::BundleShownFile& file : view.files) labels += 4 + LabelsOf(file.path) + LabelsOf(file.note);  // with its button and what holds them
  return labels;
}

class SharedItemRow : public views::View {
  METADATA_HEADER(SharedItemRow, views::View)

 public:
  // `labels` is how many the window has already. `ticked` empty: no tick box.
  SharedItemRow(ShownRef keep, const ItemText& text, const config::BundleView& view, base::RepeatingClosure ticked, size_t* labels);
  SharedItemRow(const SharedItemRow&) = delete;
  SharedItemRow& operator=(const SharedItemRow&) = delete;
  ~SharedItemRow() override;

  bool ticked() const { return box_ && box_->GetChecked(); }
  void Freeze() {
    if (box_) box_->SetEnabled(false);
  }

 private:
  raw_ptr<views::Checkbox> box_ = nullptr;
};
SharedItemRow::SharedItemRow(ShownRef keep, const ItemText& text, const config::BundleView& view, base::RepeatingClosure ticked, size_t* labels) {
  auto* const layout = SetLayoutManager(std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kHorizontal, gfx::Insets::VH(6, 0)));
  layout->set_cross_axis_alignment(views::BoxLayout::CrossAxisAlignment::kStart);
  const size_t more = LabelsOf(text, view);
  const bool room = *labels + more <= kMostLabels;
  auto* const left = AddChildView(std::make_unique<views::View>());
  left->SetLayoutManager(std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kVertical))->set_minimum_cross_axis_size(kItemIndent);
  if (ticked && room) {
    box_ = left->AddChildView(std::make_unique<views::Checkbox>(std::u16string(), std::move(ticked)));
    box_->GetViewAccessibility().SetName(base::UTF8ToUTF16(text.title + ", " + text.id));
  }
  auto* const right = AddChildView(Column(2));
  const int width = kTextWidth - kItemIndent;
  AddText(right, text.title, width, Look::kHeading);
  AddText(right, text.id, width, Look::kFixed);
  if (!room) {
    *labels += 5;
    AddText(right, text.reason.empty() ? "There is more in it than this window can show, so it cannot be ticked." : text.reason, width);
    return;
  }
  *labels += more;
  AddText(right, text.reason, width);
  for (const std::string& line : text.before) AddText(right, line, width);
  for (const std::string& line : view.facts) AddText(right, line, width);
  if (!view.sites.empty()) AddText(right, "Its sites:", width);
  for (const std::string& line : view.sites) AddText(right, line, width, Look::kFixed);
  if (!view.addresses.empty()) AddText(right, "It opens:", width);
  for (const std::string& line : view.addresses) AddText(right, line, width, Look::kFixed);
  for (const config::BundleShownFile& file : view.files) right->AddChildView(std::make_unique<SharedFileRow>(keep, file, width));
}
SharedItemRow::~SharedItemRow() = default;

BEGIN_METADATA(SharedItemRow)
END_METADATA

std::string Title(const config::BundleView& view, std::string_view kind) {
  if (view.kind.empty()) return std::string(kind);
  return view.name.empty() ? view.kind : view.kind + ": " + view.name;
}
std::string NameOf(const config::BundleName& name) { return std::string(config::BundleKindName(name.kind)) + " " + config::PrintableCodeText(name.id); }
std::string NameOf(const config::BundlePlanItem& item) { return item.kind + " " + item.id; }

// The box that both dialogs have: a list that scrolls, and lines below it.
views::ScrollView* AddBox(views::View* parent, std::unique_ptr<views::View> inside, int height, const std::u16string& name) {
  auto* const scroll = parent->AddChildView(std::make_unique<views::ScrollView>());
  UseSubtleScrollBars(scroll, ui::ColorVariant(ui::kColorLabelForeground));
  scroll->SetHorizontalScrollBarMode(views::ScrollView::ScrollBarMode::kDisabled);
  scroll->SetContents(std::move(inside));
  scroll->SetPreferredSize(gfx::Size(kDialogWidth, height));
  scroll->ClipHeightTo(height, height);  // a bounded box gives its contents a new size when a text is opened or closed
  scroll->SetFocusBehavior(views::View::FocusBehavior::ALWAYS);
  views::FocusRing::Install(scroll);
  scroll->GetViewAccessibility().SetName(name);
  return scroll;
}
std::unique_ptr<views::View> BoxInside() { return Column(4, gfx::Insets(kBoxInset)); }

// ---- Share my setup… ----

class ShareSetupView : public views::View {
  METADATA_HEADER(ShareSetupView, views::View)

 public:
  ShareSetupView(base::WeakPtr<BrowserWindowInterface> browser, ShownRef shown);
  ShareSetupView(const ShareSetupView&) = delete;
  ShareSetupView& operator=(const ShareSetupView&) = delete;
  ~ShareSetupView() override;

  views::View* box() { return box_; }

 private:
  void Ticked();
  void Make();
  void MadeOne(int of, scoped_refptr<Made> made);
  void ShowBelow(const std::string& first = std::string());
  void Save();
  void Saved(std::optional<config::BundleSaved> saved);
  void UpdateSave();
  void Say(const std::u16string& text);

  base::WeakPtr<BrowserWindowInterface> browser_;
  const ShownRef shown_;
  std::vector<std::pair<raw_ptr<SharedItemRow>, config::BundleName>> rows_;
  raw_ptr<views::View> box_ = nullptr;
  raw_ptr<views::View> below_ = nullptr;
  raw_ptr<views::MdTextButton> save_ = nullptr;
  raw_ptr<views::Label> said_ = nullptr;
  int ticks_ = 0;                 // counts the changes of the ticks
  bool making_ = false;           // a file is being made: one at a time
  bool saving_ = false;           // a panel is open, or the file is being written
  scoped_refptr<Made> made_;      // for the ticks as they are; none while it is being made
  base::WeakPtrFactory<ShareSetupView> weak_{this};
};

ShareSetupView::ShareSetupView(base::WeakPtr<BrowserWindowInterface> browser, ShownRef shown) : browser_(std::move(browser)), shown_(std::move(shown)) {
  SetLayoutManager(std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kVertical, gfx::Insets(), 10));
  auto inside = BoxInside();
  views::View* const list = inside.get();
  const std::vector<config::BundleShareRow>& all = shown_->data.list.rows;
  for (const std::string& note : shown_->data.notes) AddText(list, note, kTextWidth);
  size_t labels = 0, rows = 0, stay = 0;
  bool has_key = false;
  for (const config::BundleShareRow& row : all) {
    if (row.name.kind == config::BundleKind::kKey) has_key = true;
    if (!row.left_out.empty()) ++stay;
    if (!row.left_out.empty() || ++rows > kMostRows) continue;
    ItemText text;
    text.title = Title(row.view, config::BundleKindName(row.name.kind));
    text.id = config::PrintableCodeText(row.name.id);
    for (const std::string& warning : row.warnings) text.before.push_back("Look at this: " + warning);
    for (const config::BundleName& need : row.needs) text.before.push_back("Tick this too: " + NameOf(need));
    auto* const view = list->AddChildView(std::make_unique<SharedItemRow>(shown_, text, row.view, base::BindRepeating(&ShareSetupView::Ticked, base::Unretained(this)), &labels));
    rows_.emplace_back(view, row.name);
  }
  if (rows_.empty()) AddText(list, "There is nothing here that can be shared.", kTextWidth);
  if (stay > 0) AddText(list, "These stay here", kTextWidth, Look::kHeading);
  for (const config::BundleShareRow& row : all) {
    if (row.left_out.empty() || ++rows > kMostRows) continue;
    AddText(list, NameOf(row.name) + " " + row.left_out, kTextWidth);
  }
  if (rows > kMostRows) {
    AddText(list, "There are " + base::NumberToString(rows) + " things here, and this window shows " + base::NumberToString(kMostRows) + ". The others cannot be ticked and are not in the file.",
            kTextWidth);
  }
  if (!has_key && shown_->data.list.keys_of_one_system > 0) {
    AddText(list, "Your keys under [macos], [linux] and [windows] in keybindings.toml stay here. Only keys under [all] can be shared, as they work on every system.", kTextWidth);
  }
  AddText(list, "settings.toml and everything in local/ never leave this computer this way.", kTextWidth);
  box_ = AddBox(this, std::move(inside), kListHeight, u"What can be shared");

  auto lines = BoxInside();
  below_ = lines.get();
  AddBox(this, std::move(lines), kBelowHeight, u"What will be in the file");

  auto* const row = AddChildView(std::make_unique<views::View>());
  row->SetLayoutManager(std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kHorizontal, gfx::Insets(), 8));
  save_ = row->AddChildView(std::make_unique<views::MdTextButton>(base::BindRepeating(&ShareSetupView::Save, base::Unretained(this)), u"Save…"));
  said_ = AddChildView(std::make_unique<views::Label>(std::u16string()));
  said_->SetHorizontalAlignment(gfx::ALIGN_LEFT);
  ShowBelow();
  UpdateSave();
}
ShareSetupView::~ShareSetupView() = default;

void ShareSetupView::Say(const std::u16string& text) {
  said_->SetText(text);
  if (!text.empty()) GetViewAccessibility().AnnouncePolitely(text);
}

void ShareSetupView::UpdateSave() { save_->SetEnabled(made_ && made_->data.ok && !saving_); }

void ShareSetupView::Ticked() {
  ++ticks_;
  made_ = nullptr;
  Say(std::u16string());
  UpdateSave();
  if (!making_) Make();
}

// The file is made each time the ticks change, so that what is left out is known before Save… can be pressed.
void ShareSetupView::Make() {
  ConfigService* const service = ConfigService::Get();
  const scoped_refptr<base::SequencedTaskRunner> runner = service ? service->file_runner() : nullptr;
  if (!runner) return;
  std::vector<config::BundleName> names;
  for (const auto& [row, name] : rows_) {
    if (row->ticked()) names.push_back(name);
  }
  making_ = true;
  runner->PostTaskAndReplyWithResult(
      FROM_HERE,
      base::BindOnce([](ShownRef shown, std::vector<config::BundleName> ticked) { return base::MakeRefCounted<Made>(config::MakeBundle(shown->data.here, ticked)); }, shown_,
                     std::move(names)),
      base::BindOnce(&ShareSetupView::MadeOne, weak_.GetWeakPtr(), ticks_));
}

void ShareSetupView::MadeOne(int of, scoped_refptr<Made> made) {
  making_ = false;
  if (of != ticks_) {
    Make();
    return;
  }
  made_ = std::move(made);
  ShowBelow();
  UpdateSave();
}

void ShareSetupView::ShowBelow(const std::string& first) {
  below_->RemoveAllChildViews();
  AddText(below_, first, kTextWidth);
  if (made_) {
    for (const config::BundleLeftOut& one : made_->data.left_out) AddText(below_, "Not in the file: " + NameOf(one.name) + " " + one.reason, kTextWidth);
  }
  if (!made_ || !made_->data.ok) {
    if (!made_ || made_->data.left_out.empty()) AddText(below_, "Nothing is ticked. Tick what you want to share, and look at it first.", kTextWidth);
    return;
  }
  AddText(below_, "In the file: " + base::NumberToString(made_->data.items.size()) + (made_->data.items.size() == 1 ? " thing, " : " things, ") + config::FileSizeText(made_->data.text.size()) + ".",
          kTextWidth);
}

void ShareSetupView::Save() {
  if (saving_ || !made_ || !made_->data.ok || !browser_ || !GetWidget()) return;
  Say(std::u16string());
  saving_ = true;  // one panel at a time
  UpdateSave();
  const base::FilePath file = FolderForFiles(browser_->GetProfile()).Append(base::FilePath::FromUTF16Unsafe(kFileName)).AddExtensionASCII(std::string_view(config::kBundleFileSuffix).substr(1));
  if (PathPanel::Start(browser_->GetProfile()->GetPrefs(), ui::SelectFileDialog::SELECT_SAVEAS_FILE, u"Save Shared File", file, GetWidget()->GetNativeWindow(),
                       base::BindOnce(&SaveMade, made_, base::BindOnce(&ShareSetupView::Saved, weak_.GetWeakPtr())))) {
    return;
  }
  saving_ = false;
  UpdateSave();
  Say(kPanelsOff);
}

void ShareSetupView::Saved(std::optional<config::BundleSaved> saved) {
  saving_ = false;
  UpdateSave();
  if (!saved) return;
  ShowBelow(saved->saved ? saved->note : saved->problem);  // it can be longer than the line has room for
  Say(saved->saved ? u"Saved. Crescent sent it to nobody." : u"It was not saved. The box above says why.");
}

BEGIN_METADATA(ShareSetupView)
END_METADATA

// ---- Open a shared file… ----

class OpenSharedFileView : public views::View {
  METADATA_HEADER(OpenSharedFileView, views::View)

 public:
  OpenSharedFileView(ShownRef shown, SharedFilesSaid said);
  OpenSharedFileView(const OpenSharedFileView&) = delete;
  OpenSharedFileView& operator=(const OpenSharedFileView&) = delete;
  ~OpenSharedFileView() override;

  views::View* box() { return box_; }

 private:
  void Ticked();
  void Add();
  void ShowAdded(const std::vector<std::string>& lines);
  // The answer, also when the dialog has gone: then the page says it in short.
  static void Answer(base::WeakPtr<OpenSharedFileView> view, ShownRef shown, SharedFilesSaid said, Added added);
  void Say(const std::u16string& text);

  const ShownRef shown_;
  const SharedFilesSaid page_said_;
  std::vector<std::pair<raw_ptr<SharedItemRow>, size_t>> rows_;  // with a tick box, and the place in items()
  raw_ptr<views::View> box_ = nullptr;
  raw_ptr<views::View> list_ = nullptr;
  raw_ptr<views::MdTextButton> add_ = nullptr;
  raw_ptr<views::Label> said_ = nullptr;
  bool added_ = false;  // Add was pressed: once in the life of a dialog
  base::WeakPtrFactory<OpenSharedFileView> weak_{this};
};

const char* HeadingOf(config::BundleVerdict verdict) {
  switch (verdict) {
    case config::BundleVerdict::kWillBeAdded: return "Will be added";
    case config::BundleVerdict::kGoesToReview: return "Code: waits for your review and does not run before it";
    case config::BundleVerdict::kAlreadyHere:
    case config::BundleVerdict::kNotAdded: return "Not added";
  }
}

OpenSharedFileView::OpenSharedFileView(ShownRef shown, SharedFilesSaid said) : shown_(std::move(shown)), page_said_(std::move(said)) {
  SetLayoutManager(std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kVertical, gfx::Insets(), 10));
  auto inside = BoxInside();
  list_ = inside.get();
  AddText(list_, "From " + shown_->data.file_name, kTextWidth);
  for (const std::string& note : shown_->data.notes) AddText(list_, note, kTextWidth);
  size_t labels = 0;
  std::string_view heading;
  const std::vector<config::BundlePlanItem>& items = shown_->data.plan.items();
  for (size_t i = 0; i < items.size(); ++i) {
    const config::BundlePlanItem& item = items[i];
    if (const std::string_view of = HeadingOf(item.verdict); of != heading) {
      heading = of;
      AddText(list_, std::string(heading), kTextWidth, Look::kHeading);
    }
    ItemText text;
    text.title = Title(item.view, item.kind);
    text.id = item.id;
    const bool may = item.verdict == config::BundleVerdict::kWillBeAdded || item.verdict == config::BundleVerdict::kGoesToReview;
    if (item.verdict == config::BundleVerdict::kAlreadyHere) text.reason = "is here already";
    if (item.verdict == config::BundleVerdict::kNotAdded) text.reason = item.reason;
    auto* const view = list_->AddChildView(std::make_unique<SharedItemRow>(
        shown_, text, item.view, may ? base::BindRepeating(&OpenSharedFileView::Ticked, base::Unretained(this)) : base::RepeatingClosure(), &labels));
    if (may) rows_.emplace_back(view, i);
  }
  box_ = AddBox(this, std::move(inside), kListHeight, u"What is in the file");

  auto* const row = AddChildView(std::make_unique<views::View>());
  row->SetLayoutManager(std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kHorizontal, gfx::Insets(), 8));
  add_ = row->AddChildView(std::make_unique<views::MdTextButton>(base::BindRepeating(&OpenSharedFileView::Add, base::Unretained(this)), u"Add"));
  add_->SetEnabled(false);  // until something is ticked
  said_ = AddChildView(std::make_unique<views::Label>(std::u16string()));
  said_->SetHorizontalAlignment(gfx::ALIGN_LEFT);
}
OpenSharedFileView::~OpenSharedFileView() = default;

void OpenSharedFileView::Say(const std::u16string& text) {
  said_->SetText(text);
  if (!text.empty()) GetViewAccessibility().AnnouncePolitely(text);
}

void OpenSharedFileView::Ticked() {
  add_->SetEnabled(!added_ && std::any_of(rows_.begin(), rows_.end(), [](const auto& row) { return row.first->ticked(); }));
}

void OpenSharedFileView::ShowAdded(const std::vector<std::string>& lines) {
  rows_.clear();
  list_->RemoveAllChildViews();
  for (const std::string& line : lines) AddText(list_, line, kTextWidth);
  Say(u"Done. The list above says what was added.");
}

BEGIN_METADATA(OpenSharedFileView)
END_METADATA

// ---- From a press to the dialog, and the writes ----

// One in the browser, for as long as it runs, so its callbacks need no owner. It does one thing at a time: `reading_` from a press to the dialog (a panel, the shared file, the
// disk), and `adding_` from Add to the last answer. A press meanwhile starts nothing. So a disk that does not answer holds one task, and never this thread.
class SharedFiles {
 public:
  SharedFiles();
  SharedFiles(const SharedFiles&) = delete;
  SharedFiles& operator=(const SharedFiles&) = delete;
  ~SharedFiles();

  static SharedFiles& Get() {
    static base::NoDestructor<SharedFiles> files;
    return *files;
  }

  void Share(Place place, SharedFilesSaid said) {
    if (!MayStart(place, said)) return;
    reading_ = true;
    said.Run(u"Reading your setup…");
    // Not on the config service's sequence, for the same reason as in Picked: the system's list of users may be on a server.
    base::ThreadPool::PostTaskAndReplyWithResult(FROM_HERE, {base::MayBlock(), base::TaskPriority::USER_BLOCKING, base::TaskShutdownBehavior::CONTINUE_ON_SHUTDOWN},
                                                 base::BindOnce(&AccountHome, geteuid()),
                                                 base::BindOnce(&SharedFiles::HaveHome, base::Unretained(this), std::move(place), std::move(said)));
  }

  void Open(Place place, SharedFilesSaid said) {
    if (!MayStart(place, said)) return;
    reading_ = true;
    said.Run(std::u16string());
    // Only for what it starts: the search engines of a Profile are read when somebody asks for them, and are known by the time a file is chosen.
    FactsNow();
    Profile* const profile = place.browser->GetProfile();
    const gfx::NativeWindow parent = place.parent->GetNativeWindow();
    if (PathPanel::Start(profile->GetPrefs(), ui::SelectFileDialog::SELECT_OPEN_FILE, u"Open Shared File", FolderForFiles(profile), parent,
                         base::BindOnce(&SharedFiles::Picked, base::Unretained(this), std::move(place), said))) {
      return;
    }
    reading_ = false;
    said.Run(kPanelsOff);
  }

  // Adds what is ticked. False: something is being added already.
  bool Add(ShownRef shown, std::set<size_t> ticked, AddedCallback done) {
    if (adding_) return false;
    adding_ = true;
    auto job = base::MakeRefCounted<Job>();
    job->shown = std::move(shown);
    job->done = std::move(done);
    ConfigService* const service = ConfigService::Get();
    if (!service || !service->file_runner() || Quitting()) {
      for (const size_t item : ticked) job->added.items.emplace_back(item, "was not written: Crescent was closing");
      Finish(job);
      return true;
    }
    service->file_runner()->PostTaskAndReplyWithResult(FROM_HERE, base::BindOnce(&ChooseOnDisk, job->shown, std::move(ticked), PlacesOf(*service), FactsNow()),
                                                       base::BindOnce(&SharedFiles::Chosen, base::Unretained(this), job));
    return true;
  }

 private:
  // One Add, from the press to its answer.
  struct Job : public base::RefCounted<Job> {
    Job();
    ShownRef shown;
    AddedCallback done;
    scoped_refptr<Writes> writes;
    size_t next = 0;
    bool asked = false;  // for the key that opens the approvals
    scoped_refptr<const os_crypt_async::Encryptor> encryptor;
    Added added;

   private:
    friend class base::RefCounted<Job>;
    ~Job();
  };

  bool MayStart(const Place& place, const SharedFilesSaid& said) {
    if (!CanShow(place)) return false;
    if (views::Widget* const open = dialog_.get(); open && !open->IsClosed()) {
      open->Activate();
      return false;
    }
    Profile* const profile = place.browser->GetProfile();
    if (profile->IsOffTheRecord() || !profile->IsRegularProfile()) return false;
    const ConfigService* const service = ConfigService::Get();
    std::u16string why = SharedFilesOff();
    if (why.empty() && (!service || !service->file_runner())) why = u"The config folder is not ready yet.";
    if (why.empty() && adding_) why = u"Crescent is still adding what you ticked before.";
    if (why.empty() && reading_) why = u"Crescent is still reading, or a panel is open.";
    if (why.empty() && !MayAskForFiles(profile->GetPrefs())) why = kPanelsOff;
    if (why.empty()) return true;
    said.Run(why);
    return false;
  }

  // `home`: none when it is not known. Then the core lets nothing leave.
  void HaveHome(Place place, SharedFilesSaid said, std::optional<std::string> home) {
    ConfigService* const service = ConfigService::Get();
    if (!service || !service->file_runner() || !CanShow(place)) {  // the window closed meanwhile, or the browser quits
      reading_ = false;
      return;
    }
    SharedFileFacts facts = FactsNow();
    facts.account_home = std::move(home);
    service->file_runner()->PostTaskAndReplyWithResult(FROM_HERE, base::BindOnce(&ReadForSharing, PlacesOf(*service), std::move(facts)),
                                                       base::BindOnce(&SharedFiles::ShowShare, base::Unretained(this), std::move(place), std::move(said)));
  }

  void Picked(Place place, SharedFilesSaid said, std::optional<base::FilePath> path) {
    if (!path || Quitting()) {
      reading_ = false;
      return;
    }
    said.Run(u"Reading the file…");
    // Not on the config service's sequence: the file may be on a server that does not answer, and that sequence writes the person's settings and is waited for at a quit.
    const std::string name = config::PrintableCodeText(path->BaseName().AsUTF8Unsafe());
    base::ThreadPool::PostTaskAndReplyWithResult(FROM_HERE, {base::MayBlock(), base::TaskPriority::USER_BLOCKING, base::TaskShutdownBehavior::CONTINUE_ON_SHUTDOWN},
                                                 base::BindOnce(&config::ReadBundleFile, path->AsUTF8Unsafe()),
                                                 base::BindOnce(&SharedFiles::FileRead, base::Unretained(this), std::move(place), std::move(said), name));
  }

  void FileRead(Place place, SharedFilesSaid said, const std::string& name, config::BundleRead read) {
    ConfigService* const service = ConfigService::Get();
    if (!read.bundle || !service || !service->file_runner() || Quitting()) {
      reading_ = false;
      if (!read.bundle) said.Run(base::UTF8ToUTF16(name + " cannot be used. " + read.problem + "."));
      return;
    }
    service->file_runner()->PostTaskAndReplyWithResult(FROM_HERE, base::BindOnce(&ReadForAdding, *std::move(read.bundle), name, PlacesOf(*service), FactsNow()),
                                                       base::BindOnce(&SharedFiles::ShowOpen, base::Unretained(this), std::move(place), std::move(said)));
  }

  void ShowShare(Place place, SharedFilesSaid said, ShownRef shown) {
    if (!MayShow(place, said, *shown)) return;
    auto view = std::make_unique<ShareSetupView>(place.browser, std::move(shown));
    views::View* const box = view->box();
    Show(place, u"Share my setup", u"Tick what goes into the file and look at it before you save. Crescent sends nothing: you give the file to whomever you like.", std::move(view), box);
  }
  void ShowOpen(Place place, SharedFilesSaid said, ShownRef shown) {
    if (!MayShow(place, said, *shown)) return;
    auto view = std::make_unique<OpenSharedFileView>(std::move(shown), std::move(said));
    views::View* const box = view->box();
    Show(place, u"Add from a shared file", u"Somebody else may have made this file. Look at what you tick. Nothing is added before you press Add, and nothing of yours is replaced.",
         std::move(view), box);
  }

  bool MayShow(const Place& place, const SharedFilesSaid& said, const base::RefCountedData<Shown>& shown) {
    reading_ = false;
    said.Run(base::UTF8ToUTF16(shown.data.problem));
    return shown.data.problem.empty() && CanShow(place);
  }

  void Show(const Place& place, const std::u16string& title, const std::u16string& about, std::unique_ptr<views::View> view, views::View* box) {
    auto model = ui::DialogModel::Builder()
                     .SetTitle(title)
                     .AddParagraph(ui::DialogModelLabel(about))
                     .AddCustomField(std::make_unique<views::BubbleDialogModelHost::CustomView>(std::move(view), views::BubbleDialogModelHost::FieldType::kControl, box),
                                     kSharedFileField)
                     .SetInitiallyFocusedField(kSharedFileField)
                     .AddOkButton(base::DoNothing(), ui::DialogModel::Button::Params().SetLabel(u"Close"))
                     .Build();
    if (views::Widget* const widget = constrained_window::ShowBrowserModal(std::move(model), place.parent->GetNativeWindow())) dialog_ = widget->GetWeakPtr();
  }

  void Chosen(scoped_refptr<Job> job, scoped_refptr<Writes> writes) {
    job->writes = std::move(writes);
    for (const config::BundleNotWritten& one : job->writes->data.not_written) job->added.items.emplace_back(one.item, one.reason);
    Next(std::move(job));
  }

  // One write after the other, each with what this thread knows right before it. What was not begun when the browser quits is not begun.
  void Next(scoped_refptr<Job> job) {
    const size_t count = config::BundleWriteCount(job->writes->data);
    ConfigService* const service = ConfigService::Get();
    if (job->next < count && (!service || !service->file_runner() || Quitting())) {
      job->added.notes.push_back("Crescent was closing, so the rest was not written.");
      job->next = count;
    }
    if (job->next >= count) {
      Finish(std::move(job));
      return;
    }
    if (config::BundleWriteIsReview(job->writes->data, job->next) && !job->asked) {
      job->asked = true;
      keychain_retry::GetEncryptor(g_browser_process->os_crypt_async(), keychain_retry::Ask::kAgain, base::BindOnce(&SharedFiles::HaveKey, base::Unretained(this), std::move(job)));
      return;
    }
    service->file_runner()->PostTaskAndReplyWithResult(
        FROM_HERE, base::BindOnce(&WriteOnDisk, job->shown, job->writes, job->next, PlacesOf(*service), FactsNow(), job->encryptor),
        base::BindOnce(&SharedFiles::Written, base::Unretained(this), job));
  }
  void HaveKey(scoped_refptr<Job> job, scoped_refptr<os_crypt_async::Encryptor> encryptor) {
    job->encryptor = std::move(encryptor);
    Next(std::move(job));
  }
  void Written(scoped_refptr<Job> job, config::BundleWritten written) {
    for (const size_t item : written.items) job->added.items.emplace_back(item, written.problem);
    if (!written.note.empty()) job->added.notes.push_back(written.note);
    ++job->next;
    Next(std::move(job));
  }
  void Finish(scoped_refptr<Job> job) {
    adding_ = false;
    if (ConfigService* const service = ConfigService::Get(); service && !Quitting()) service->ReloadAll();
    if (job->asked) NotifyQuarantineChanged();
    std::stable_sort(job->added.items.begin(), job->added.items.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    std::move(job->done).Run(std::move(job->added));
  }

  bool reading_ = false;
  bool adding_ = false;
  base::WeakPtr<views::Widget> dialog_;  // the one that is open
};
SharedFiles::SharedFiles() = default;
SharedFiles::~SharedFiles() = default;
SharedFiles::Job::Job() = default;
SharedFiles::Job::~Job() = default;

void OpenSharedFileView::Add() {
  if (added_) return;
  std::set<size_t> ticked;
  for (const auto& [row, item] : rows_) {
    if (row->ticked()) ticked.insert(item);
  }
  if (ticked.empty()) return;
  added_ = true;
  add_->SetEnabled(false);
  for (const auto& [row, item] : rows_) row->Freeze();
  Say(u"Adding…");
  if (!SharedFiles::Get().Add(shown_, std::move(ticked), base::BindOnce(&OpenSharedFileView::Answer, weak_.GetWeakPtr(), shown_, page_said_))) {
    Say(u"Crescent is still adding what you ticked before. Close this and open the file again.");
  }
}

void OpenSharedFileView::Answer(base::WeakPtr<OpenSharedFileView> view, ShownRef shown, SharedFilesSaid said, Added added) {
  const std::vector<config::BundlePlanItem>& items = shown->data.plan.items();
  std::vector<std::string> lines;
  size_t done = 0;
  for (const auto& [place, problem] : added.items) {
    const config::BundlePlanItem& item = items[place];
    if (!problem.empty()) {
      lines.push_back(NameOf(item) + " " + problem + ".");
      continue;
    }
    ++done;
    if (item.verdict == config::BundleVerdict::kGoesToReview) {
      lines.push_back(NameOf(item) + " waits for your review in Settings > Mods > Code from elsewhere. It does not run before you approve it there.");
    } else {
      lines.push_back(NameOf(item) + (item.kind == config::BundleKindName(config::BundleKind::kBoost) ? " was added. It is off." : " was added."));
    }
  }
  lines.insert(lines.end(), added.notes.begin(), added.notes.end());
  if (view) {
    view->ShowAdded(lines);
    return;
  }
  said.Run(base::UTF8ToUTF16("From the shared file, " + base::NumberToString(done) + " of " + base::NumberToString(added.items.size()) +
                             (done == added.items.size() ? " were added." : " were added. Open the file again to see why the others were not.")));
}

}  // namespace

std::optional<std::vector<std::string>> SearchWordsNow() { return FactsNow().search_keywords; }

std::u16string SharedFilesOff() {
  const ConfigService* const service = ConfigService::Get();
  if (SafeModeNow().on || (service && service->safe_mode_on())) return u"Off in safe mode: Crescent does not read your config folder now.";
  if (!service || service->config_folder().empty()) return u"Off: there is no config folder in this window.";
  if (FolderIsNotOurs(*service)) return u"Off: this run has a data folder of its own and does not change your config folder.";
  return std::u16string();
}

void ShareSetup(base::WeakPtr<BrowserWindowInterface> browser, base::WeakPtr<views::Widget> parent, SharedFilesSaid said) {
  SharedFiles::Get().Share(Place(std::move(browser), std::move(parent)), std::move(said));
}

void OpenSharedFile(base::WeakPtr<BrowserWindowInterface> browser, base::WeakPtr<views::Widget> parent, SharedFilesSaid said) {
  SharedFiles::Get().Open(Place(std::move(browser), std::move(parent)), std::move(said));
}

}  // namespace crescent
