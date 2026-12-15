// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/browser_import.h"
#include "crescent/workspace_commands.h"
#include "base/functional/bind.h"
#include "base/strings/utf_string_conversions.h"
#include "base/strings/string_number_conversions.h"
#include "base/task/single_thread_task_runner.h"
#include "chrome/browser/extensions/webstore_standalone_installer.h"
#include "chrome/browser/profiles/keep_alive/scoped_profile_keep_alive.h"
#include "chrome/browser/profiles/keep_alive/profile_keep_alive_types.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/browser_window.h"
#include "chrome/browser/ui/tabs/tab_strip_model.h"
#include "components/constrained_window/constrained_window_views.h"
#include "components/prefs/pref_service.h"
#include "content/public/browser/web_contents.h"
#include "extensions/browser/extension_registrar.h"
#include "extensions/browser/extension_registry.h"
#include "extensions/browser/install_prompt_data.h"
#include "ui/base/metadata/metadata_impl_macros.h"
#include "ui/base/mojom/dialog_button.mojom.h"
#include "ui/views/controls/button/label_button.h"
#include "ui/views/controls/label.h"
#include "ui/views/layout/box_layout.h"
#include "ui/views/window/dialog_delegate.h"
namespace crescent {
namespace {
class ImportedExtensionInstaller : public extensions::WebstoreStandaloneInstaller {
 public:
  ImportedExtensionInstaller(content::WebContents* contents,std::string id,Callback callback)
      : WebstoreStandaloneInstaller(id,Profile::FromBrowserContext(contents->GetBrowserContext()),std::move(callback)),
        contents_(contents->GetWeakPtr()) {}
 protected:
  ~ImportedExtensionInstaller() override=default;
  bool CheckRequestorAlive() const override { return !!contents_; }
  bool ShouldShowPostInstallUI() const override { return false; }
  content::WebContents* GetWebContents() const override { return contents_.get(); }
  std::unique_ptr<extensions::InstallPromptData> CreateInstallPrompt() const override {
    return std::make_unique<extensions::InstallPromptData>(extensions::InstallPromptData::INSTALL_PROMPT);
  }
 private:
  base::WeakPtr<content::WebContents> contents_;
};
class ImportedExtensionsView : public views::View {
  METADATA_HEADER(ImportedExtensionsView,views::View)
 public:
  explicit ImportedExtensionsView(BrowserWindowInterface* browser) : window_(browser->GetWeakPtr()) {
    SetPreferredSize(gfx::Size(520,340));
    SetLayoutManager(std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kVertical,gfx::Insets(20),12));
    auto info=std::make_unique<views::Label>(u"Crescent retrieves current Chrome Web Store packages and shows their permissions. Source-disabled extensions stay disabled. Extension logins and private settings are not copied.");
    info->SetMultiLine(true); AddChildView(std::move(info));
    status_=AddChildView(std::make_unique<views::Label>(u"Ready to restore this Profile’s compatible extensions.")); status_->SetMultiLine(true);
    start_=AddChildView(std::make_unique<views::LabelButton>(base::BindRepeating(&ImportedExtensionsView::Start,weak_.GetWeakPtr()),u"Install compatible extensions"));
  }
 private:
  void Start() {
    if(!window_ || installer_) return;
    queue_.clear();
    auto library=window_->GetProfile()->GetPrefs()->GetDict(kImportedLibraryPref).Clone();
    if(!IsValidImportedLibrary(library)) return;
    std::set<std::string> present;
    if(const auto* entries=library.FindList("extensions")) for(const auto& value:*entries) {
      const auto& e=value.GetDict(); const auto* id=e.FindString("id");
      if(!id || !e.FindBool("from_webstore").value_or(false)) continue;
      if(extensions::ExtensionRegistry::Get(window_->GetProfile())->GetInstalledExtension(*id)) present.insert(*id);
      else queue_.push_back(*id);
    }
    if(ReconcileImportedExtensions(library,present)) window_->GetProfile()->GetPrefs()->SetDict(kImportedLibraryPref,std::move(library));
    index_=0; installed_=0; failed_=0;present_=present.size();
    keep_alive_=ScopedProfileKeepAlive::TryAcquire(window_->GetProfile(),ProfileKeepAliveOrigin::kProfileCreationFlow);
    if(!keep_alive_) return;
    start_->SetEnabled(false); Next();
  }
  void Next() {
    if(!window_) return;
    if(index_>=queue_.size()) {
      status_->SetText(u"Restoration finished: "+base::NumberToString16(installed_)+u" installed, "+base::NumberToString16(present_)+u" already present (current state kept), "+base::NumberToString16(failed_)+u" failed or canceled. Unavailable and non-Store entries remain pending.");
      start_->SetEnabled(true); keep_alive_.reset(); return;
    }
    const auto id=queue_[index_];
    status_->SetText(u"Review extension "+base::NumberToString16(index_+1)+u" of "+base::NumberToString16(queue_.size()));
    auto* contents=window_->GetTabStripModel()->GetActiveWebContents();
    if(!contents) { ++failed_; ++index_; Next(); return; }
    auto* prefs=window_->GetProfile()->GetPrefs();
    auto library=prefs->GetDict(kImportedLibraryPref).Clone();
    // Every attempt needs the pre-registration guard, including reinstalling
    // a package removed after a previously successful migration.
    if(!ArmImportedExtensionInstall(library,id)) {++failed_;++index_;Next();return;}
    prefs->SetDict(kImportedLibraryPref,std::move(library));
    installer_=base::MakeRefCounted<ImportedExtensionInstaller>(contents,id,
        base::BindOnce(&ImportedExtensionsView::Done,weak_.GetWeakPtr(),id));
    installer_->BeginInstall();
  }
  void Done(std::string id,bool success,const std::string& error,extensions::webstore_install::Result) {
    installer_.reset();
    if(!window_) return;
    auto* profile=window_->GetProfile(); auto library=profile->GetPrefs()->GetDict(kImportedLibraryPref).Clone();
    bool disabled=true;
    if(auto* entries=library.FindList("extensions")) for(auto& value:*entries) {
      auto& e=value.GetDict(); const auto* key=e.FindString("id");
      if(key && *key==id) { disabled=e.FindBool("disabled").value_or(true); e.Set("status",success?"installed":"pending"); }
    }
    profile->GetPrefs()->SetDict(kImportedLibraryPref,std::move(library));
    if(success) {
      ++installed_;
      // The verified package and native permissions prompt have completed. The
      // registrar's import guard kept it disabled before first activation.
      if(!disabled) extensions::ExtensionRegistrar::Get(profile)->EnableExtension(id);
    } else { ++failed_; status_->SetText(base::UTF8ToUTF16(error)); }
    ++index_;
    base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE,
        base::BindOnce(&ImportedExtensionsView::Next,weak_.GetWeakPtr()));
  }
  base::WeakPtr<BrowserWindowInterface> window_;
  raw_ptr<views::Label> status_;
  raw_ptr<views::LabelButton> start_;
  std::vector<std::string> queue_;
  size_t index_=0,installed_=0,failed_=0,present_=0;
  scoped_refptr<ImportedExtensionInstaller> installer_;
  std::unique_ptr<ScopedProfileKeepAlive> keep_alive_;
  base::WeakPtrFactory<ImportedExtensionsView> weak_{this};
};
BEGIN_METADATA(ImportedExtensionsView)
END_METADATA
}
void ShowImportedExtensions(BrowserWindowInterface* browser) {
  if(!base::FeatureList::IsEnabled(kBrowserImportPreview) || !browser || !browser->GetProfile()->IsRegularProfile()) return;
  auto dialog=std::make_unique<views::DialogDelegate>(); dialog->SetTitle(u"Restore imported extensions");
  dialog->SetModalType(ui::mojom::ModalType::kWindow);
  dialog->SetButtons(static_cast<int>(ui::mojom::DialogButton::kCancel)); dialog->SetButtonLabel(ui::mojom::DialogButton::kCancel,u"Done");
  dialog->SetContentsView(std::make_unique<ImportedExtensionsView>(browser));
  constrained_window::CreateBrowserModalDialogViews(std::move(dialog),browser->GetWindow()->GetNativeWindow())->Show();
}
}
