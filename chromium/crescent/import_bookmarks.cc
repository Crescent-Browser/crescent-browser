// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/browser_import.h"
#include "crescent/workspace_commands.h"
#include <map>
#include <set>
#include <string>
#include <vector>
#include "base/functional/bind.h"
#include "base/location.h"
#include "base/uuid.h"
#include "base/memory/ref_counted.h"
#include "base/scoped_observation.h"
#include "base/strings/utf_string_conversions.h"
#include "base/timer/timer.h"
#include "chrome/browser/bookmarks/bookmark_model_factory.h"
#include "chrome/browser/profiles/profile.h"
#include "components/bookmarks/browser/base_bookmark_model_observer.h"
#include "components/bookmarks/browser/bookmark_model.h"
#include "components/prefs/pref_service.h"
namespace crescent {
namespace {
class BookmarkImport : public base::RefCounted<BookmarkImport>,
                       public bookmarks::BaseBookmarkModelObserver {
 public:
  BookmarkImport(Profile* profile,std::set<std::string> only,base::OnceCallback<void(bool)> done)
      :profile_(profile->GetWeakPtr()),only_(std::move(only)),done_(std::move(done)) {}
  void Start() {
    // Loading or a failed serialization must not strand an unpublished Profile.
    timer_.Start(FROM_HERE,base::Seconds(30),base::BindOnce(&BookmarkImport::Finish,base::RetainedRef(this),false));
    model_=BookmarkModelFactory::GetForBrowserContext(profile_.get());
    if(!model_) {Finish(false);return;}
    if(model_->loaded()) {Apply();return;}
    hold_=this;observation_.Observe(model_);
  }
  void BookmarkModelChanged() override {}
  void BookmarkModelLoaded(bool) override {observation_.Reset();Apply();}
  void BookmarkModelBeingDeleted() override {observation_.Reset();Finish(false);}
 private:
  friend class base::RefCounted<BookmarkImport>;
  ~BookmarkImport() override=default;
  void Finish(bool success) {
    scoped_refptr<BookmarkImport> self(this);
    timer_.Stop();
    observation_.Reset();hold_.reset();
    if(done_) std::move(done_).Run(success);
  }
  void Apply() {
    scoped_refptr<BookmarkImport> self(this);
    if(!profile_) {Finish(false);return;}
    const auto library=profile_->GetPrefs()->GetDict(kImportedLibraryPref).Clone();
    if(library.empty()) {Finish(true);return;}
    if(!IsValidImportedLibrary(library)) {Finish(false);return;}
    std::map<std::string,const bookmarks::BookmarkNode*> parents;
    std::map<std::string,const base::DictValue*> dicts;
    std::vector<const base::DictValue*> pending;
    for(const auto& value:*library.FindList("nodes")) {
      const auto& n=value.GetDict();
      dicts.emplace(*n.FindString("id"),&n);
      if(*n.FindString("category")=="bookmark" && !n.FindBool("removed").value_or(false) &&
          (only_.empty() || only_.contains(*n.FindString("id")))) pending.push_back(&n);
    }
    // A Profile's own bar and folders, and the same ones of bookmarks a source
    // keeps for the person's account, are Crescent's own.
    auto root_for=[&](const std::string& key)->const bookmarks::BookmarkNode* {
      if(key=="bookmark/bookmark_bar" || key=="bookmark/account.bookmark_bar") return model_->bookmark_bar_node();
      if(key=="bookmark/other" || key=="bookmark/account.other") return model_->other_node();
      if(key=="bookmark/synced" || key=="bookmark/account.synced") return model_->mobile_node();
      return nullptr;
    };
    // A folder this pass isn't writing (it came earlier): where it is now, or
    // null when the person has since removed it.
    auto resolve=[&](const std::string& id)->const bookmarks::BookmarkNode* {
      const auto found=dicts.find(id);
      if(found==dicts.end()) return nullptr;
      const auto& n=*found->second;
      if(n.FindString("parent_id")->empty()) {
        if(const auto* root=root_for(*n.FindString("source_key"))) return root;
      }
      const auto* existing=model_->GetNodeByUuid(base::Uuid::ParseLowercase(id),bookmarks::BookmarkModel::NodeTypeForUuidLookup::kLocalOrSyncableNodes);
      return existing && existing->is_folder()?existing:nullptr;
    };
    while(!pending.empty()) {
      bool progressed=false;
      for(auto it=pending.begin();it!=pending.end();) {
        const auto& n=**it;const auto id=*n.FindString("id"),parent_id=*n.FindString("parent_id");
        const auto uuid=base::Uuid::ParseLowercase(id);
        const bookmarks::BookmarkNode* parent=model_->other_node();
        if(!parent_id.empty()) {
          const auto found=parents.find(parent_id);
          if(found!=parents.end()) {
            parent=found->second;
          } else if(only_.empty() || only_.contains(parent_id)) {
            ++it;continue;
          } else if(!(parent=resolve(parent_id))) {
            // Its folder was removed in Crescent: what is new in it stays out.
            it=pending.erase(it);progressed=true;continue;
          }
        }
        const auto* existing=model_->GetNodeByUuid(uuid,bookmarks::BookmarkModel::NodeTypeForUuidLookup::kLocalOrSyncableNodes);
        if(existing) {
          std::string owner;
          if(existing->is_folder()!=(*n.FindString("kind")=="folder") ||
              !existing->GetMetaInfo("crescent.import.node",&owner) || owner!=id) {Finish(false);return;}
        }
        const bookmarks::BookmarkNode* target=existing;
        if(!existing) {
          const auto& key=*n.FindString("source_key");
          if(parent_id.empty() && root_for(key)) target=root_for(key);
          else {
            bookmarks::BookmarkNode::MetaInfoMap meta{{"crescent.import.node",id}};
            if(*n.FindString("kind")=="folder")
              target=model_->AddFolder(parent,parent->children().size(),base::UTF8ToUTF16(*n.FindString("title")),&meta,std::nullopt,uuid);
            else if(n.FindBool("openable").value_or(false))
              target=model_->AddURL(parent,parent->children().size(),base::UTF8ToUTF16(*n.FindString("title")),GURL(*n.FindString("url")),&meta,std::nullopt,uuid);
          }
        }
        if(target) parents.emplace(id,target);
        it=pending.erase(it);progressed=true;
      }
      if(!progressed) {Finish(false);return;}
    }
    model_->FlushLocalForImport(base::BindOnce(&BookmarkImport::Finish,self));
  }
  base::WeakPtr<Profile> profile_;
  raw_ptr<bookmarks::BookmarkModel> model_=nullptr;
  // Only these nodes (a re-import's new bookmarks); empty: all of them.
  std::set<std::string> only_;
  base::OnceCallback<void(bool)> done_;
  scoped_refptr<BookmarkImport> hold_;
  base::OneShotTimer timer_;
  base::ScopedObservation<bookmarks::BookmarkModel,bookmarks::BookmarkModelObserver> observation_{this};
};
}
void ApplyImportedBookmarks(Profile* profile,base::OnceCallback<void(bool)> done) {
  base::MakeRefCounted<BookmarkImport>(profile,std::set<std::string>(),std::move(done))->Start();
}
void ApplyImportedBookmarks(Profile* profile,std::set<std::string> only,base::OnceCallback<void(bool)> done) {
  base::MakeRefCounted<BookmarkImport>(profile,std::move(only),std::move(done))->Start();
}
namespace {
// The node an import made for `id` (its uuid is the id, and it carries the import's meta mark), or null: one the person made themselves is never taken for it.
const bookmarks::BookmarkNode* ImportedBookmarkNode(bookmarks::BookmarkModel* model,const std::string& id) {
  const auto uuid=base::Uuid::ParseLowercase(id);
  if(!uuid.is_valid()) return nullptr;
  const auto* node=model->GetNodeByUuid(uuid,bookmarks::BookmarkModel::NodeTypeForUuidLookup::kLocalOrSyncableNodes);
  std::string owner;
  return node && node->GetMetaInfo("crescent.import.node",&owner) && owner==id ? node : nullptr;
}
}
std::set<std::string> PresentImportedBookmarks(Profile* profile,const std::set<std::string>& ids) {
  std::set<std::string> present;
  auto* model=profile?BookmarkModelFactory::GetForBrowserContext(profile):nullptr;
  if(!model || !model->loaded()) return present;
  for(const auto& id:ids) if(ImportedBookmarkNode(model,id)) present.insert(id);
  return present;
}
namespace {
// Whether `node` is one of the nodes an import made (its uuid is the id, and it carries the import's meta mark) among `ids`.
bool IsImportedIn(const bookmarks::BookmarkNode* node,const std::set<std::string>& ids) {
  std::string owner;
  return node->GetMetaInfo("crescent.import.node",&owner) && ids.contains(owner) && owner==node->uuid().AsLowercaseString();
}
// Removing an imported folder removes its whole subtree, so what the person added inside it (a bookmark, a folder, at any depth under imported folders) is moved out first, to the folder's own parent.
void MoveUserNodesOut(bookmarks::BookmarkModel* model,const bookmarks::BookmarkNode* folder,const bookmarks::BookmarkNode* destination,const std::set<std::string>& ids) {
  std::vector<const bookmarks::BookmarkNode*> children;
  for(const auto& child:folder->children()) children.push_back(child.get());
  for(const auto* child:children) {
    if(IsImportedIn(child,ids)) {
      if(child->is_folder()) MoveUserNodesOut(model,child,destination,ids);
    } else {
      model->Move(child,destination,destination->children().size());
    }
  }
}
}
namespace {
// Waits for a Profile's bookmark model to finish loading (it may not have, at a Profile's first start), then tells `done` whether it did. Removal that returned at once on a model that had not loaded left a
// rollback with nothing removed and no receipt kept: the model is waited for, and a model that never loads is a failure the caller keeps its receipt for.
class LoadWaiter : public base::RefCounted<LoadWaiter>, public bookmarks::BaseBookmarkModelObserver {
 public:
  LoadWaiter(Profile* profile,base::OnceCallback<void(bool)> done):profile_(profile->GetWeakPtr()),done_(std::move(done)) {}
  void Start() {
    timer_.Start(FROM_HERE,base::Seconds(30),base::BindOnce(&LoadWaiter::Finish,base::RetainedRef(this),false));
    model_=profile_?BookmarkModelFactory::GetForBrowserContext(profile_.get()):nullptr;
    if(!model_) {Finish(false);return;}
    if(model_->loaded()) {Finish(true);return;}
    hold_=this;observation_.Observe(model_);
  }
  void BookmarkModelChanged() override {}
  void BookmarkModelLoaded(bool) override {Finish(true);}
  void BookmarkModelBeingDeleted() override {Finish(false);}
 private:
  friend class base::RefCounted<LoadWaiter>;
  ~LoadWaiter() override=default;
  void Finish(bool loaded) {
    scoped_refptr<LoadWaiter> self(this);
    timer_.Stop();
    observation_.Reset();hold_.reset();
    if(done_) std::move(done_).Run(loaded);
  }
  base::WeakPtr<Profile> profile_;
  raw_ptr<bookmarks::BookmarkModel> model_=nullptr;
  base::OnceCallback<void(bool)> done_;
  scoped_refptr<LoadWaiter> hold_;
  base::OneShotTimer timer_;
  base::ScopedObservation<bookmarks::BookmarkModel,bookmarks::BookmarkModelObserver> observation_{this};
};
}
void WhenBookmarksLoaded(Profile* profile,base::OnceCallback<void(bool)> done) {
  if(!profile) {std::move(done).Run(false);return;}
  base::MakeRefCounted<LoadWaiter>(profile,std::move(done))->Start();
}
void RemoveImportedBookmarks(Profile* profile,std::set<std::string> ids,base::OnceCallback<void(bool)> done) {
  if(ids.empty()) {std::move(done).Run(true);return;}
  WhenBookmarksLoaded(profile,base::BindOnce(
      [](base::WeakPtr<Profile> profile,std::set<std::string> ids,base::OnceCallback<void(bool)> done,bool loaded) {
        auto* model=loaded&&profile?BookmarkModelFactory::GetForBrowserContext(profile.get()):nullptr;
        if(!model || !model->loaded()) {std::move(done).Run(false);return;}
        for(const auto& id:ids) {
          const auto* node=ImportedBookmarkNode(model,id);
          if(!node) continue;  // (gone already, with an imported folder that held it)
          if(node->is_folder() && node->parent()) MoveUserNodesOut(model,node,node->parent(),ids);
          model->Remove(node,bookmarks::metrics::BookmarkEditSource::kOther,FROM_HERE);
        }
        // The removal counts only when the bookmarks file holds it: the receipt is cleared after this, never before.
        model->FlushLocalForImport(std::move(done));
      },
      profile->GetWeakPtr(),std::move(ids),std::move(done)));
}
}
