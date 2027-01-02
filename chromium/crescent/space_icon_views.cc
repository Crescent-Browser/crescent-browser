// Copyright 2026 Crescent Authors. MIT License.
#include <algorithm>
#include <functional>
#include "base/trace_event/trace_event.h"
#include "crescent/sidebar_refresh_policy.h"
#include <optional>
#include <utility>
#include "crescent/workspace_commands.h"
#include "crescent/workspace_prefs.h"
#include "crescent/saved_profile_icon.h"
#include "crescent/settings_profile_counts.h"
#include "crescent/space_icon_policy.h"
#include "crescent/space_drag_policy.h"
#include "crescent/space_operations.h"
#include "crescent/space_move_row.h"
#include "crescent/space_row.h"
#include "crescent/space_row_shared_policy.h"
#include "crescent/library_controls.h"
#include "crescent/library_profile_observer.h"
#include "crescent/prism_views.h"
#include "crescent/profile_handoff.h"
#include "crescent/keyboard_parity.h"
#include "crescent/shortcut_tooltip.h"
#include "crescent/space_menu.h"
#include "crescent/space_theme_editor.h"
#include "crescent/themes.h"
#include "base/functional/bind.h"
#include "base/files/file_util.h"
#include "base/no_destructor.h"
#include "base/synchronization/lock.h"
#include "base/i18n/rtl.h"
#include "base/json/json_reader.h"
#include "base/task/thread_pool.h"
#include <map>
#include "base/memory/raw_ptr.h"
#include "base/memory/weak_ptr.h"
#include "base/scoped_observation.h"
#include "base/task/single_thread_task_runner.h"
#include "base/time/time.h"
#include "base/timer/timer.h"
#include "cc/paint/paint_flags.h"
#include "chrome/browser/browser_process.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/profiles/profile_manager.h"
#include "chrome/browser/profiles/profile_attributes_storage.h"
#include "chrome/browser/profiles/profile_attributes_entry.h"
#include "chrome/browser/profiles/profile_window.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface_iterator.h"
#include "chrome/browser/ui/views/frame/browser_view.h"
#include "chrome/common/pref_names.h"
#include "components/constrained_window/constrained_window_views.h"
#include "components/prefs/pref_change_registrar.h"
#include "ui/base/metadata/metadata_impl_macros.h"
#include "ui/compositor/layer.h"
#include "ui/compositor/layer_animator.h"
#include "ui/compositor/scoped_layer_animation_settings.h"
#include "ui/gfx/animation/animation.h"
#include "ui/gfx/canvas.h"
#include "ui/gfx/geometry/transform.h"
#include "ui/events/event.h"
#include "ui/events/event_observer.h"
#include "ui/events/keycodes/keyboard_codes.h"
#include "ui/base/mojom/menu_source_type.mojom.h"
#include "ui/views/accessibility/view_accessibility.h"
#include "ui/views/background.h"
#include "ui/views/border.h"
#include "ui/views/bubble/bubble_dialog_delegate_view.h"
#include "ui/views/context_menu_controller.h"
#include "ui/views/controls/focus_ring.h"
#include "ui/views/controls/label.h"
#include "ui/views/controls/scroll_view.h"
#include "ui/views/event_monitor.h"
#include "ui/views/layout/box_layout.h"
#include "ui/views/view_class_properties.h"
#include "ui/views/view_utils.h"
#include "ui/views/widget/widget.h"
#include "ui/views/widget/widget_observer.h"
#include "ui/views/window/dialog_delegate.h"
namespace crescent {
namespace {
using Window = base::WeakPtr<BrowserWindowInterface>;
// The icon of a Profile that is not loaded, from its Preferences file: its own
// emoji, or else its first Space's icon (a Profile that came by sync has no emoji).
// And how many Spaces it has (none: the row shows no icon for it, crescent/space_create_policy.h ProfileHasRowIcon); unknown when the file cannot be read.
struct SavedProfileRead {std::u16string icon;std::optional<size_t> spaces;};
// What was read of a Profile's Preferences file, kept with the file's size and modification time: every window's row asks for it at each invalidation, and a file that has not changed
// is not read and parsed again for each of them.
struct CachedProfileRead {base::Time modified;int64_t size=0;SavedProfileRead read;};
SavedProfileRead ReadSavedProfileIcon(const base::FilePath& path) {
 const base::FilePath file=path.AppendASCII("Preferences");
 static base::NoDestructor<base::Lock> lock;
 static base::NoDestructor<std::map<base::FilePath,CachedProfileRead>> cache;
 base::File::Info info;
 const bool have_info=base::GetFileInfo(file,&info);  // taken before the read: a file that changes meanwhile is read again next time
 if(have_info) {
  base::AutoLock hold(*lock);
  const auto it=cache->find(path);
  if(it!=cache->end() && it->second.modified==info.last_modified && it->second.size==info.size) return it->second.read;
 }
 std::string text;
 if (!base::ReadFileToStringWithMaxSize(file,&text,16*1024*1024)) return {};
 SavedProfileRead read{SavedProfileIconFromPreferences(text),ParseProfileSpaceCount(text)};
 if(have_info) {
  base::AutoLock hold(*lock);
  (*cache)[path]={info.last_modified,info.size,read};
 }
 return read;
}
void ChooseIcon(Window window, std::string id) {
 if (!window || window->GetProfile()->IsOffTheRecord()) return;
 auto dialog = std::make_unique<views::DialogDelegate>();
 dialog->SetTitle(id.empty() ? u"Choose Profile Icon" : u"Choose Space Icon");
 dialog->SetModalType(ui::mojom::ModalType::kWindow);
 dialog->SetButtons(0); dialog->SetShowCloseButton(true);
 auto content = std::make_unique<views::View>();
 content->SetLayoutManager(std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kVertical,gfx::Insets(12),4));
 for (size_t i=0;i<kSpaceIcons.size();i+=6) {
  auto* row=content->AddChildView(std::make_unique<views::View>());
  row->SetLayoutManager(std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kHorizontal,gfx::Insets(),4));
  for (size_t j=i;j<std::min(i+6,kSpaceIcons.size());++j) {
   std::u16string icon(kSpaceIcons[j]);
   auto* button=row->AddChildView(std::make_unique<LibraryTextButton>(base::RepeatingClosure(),icon.empty()?u"●":icon));
   button->SetPreferredSize(gfx::Size(44,44));
   button->SetTextSizeDelta(8);
   button->GetViewAccessibility().SetName(icon.empty()?u"Default dot":u"Choose icon: "+icon);
   button->SetCallback(base::BindRepeating([](Window window,std::string id,std::u16string icon,views::View* button) {
    const auto widget=button->GetWidget()->GetWeakPtr();
    base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE,base::BindOnce([](Window window,std::string id,std::u16string icon,base::WeakPtr<views::Widget> widget) {
     if (!window || window->GetProfile()->IsOffTheRecord()) return;
     auto* prefs=window->GetProfile()->GetPrefs();
     if (id.empty()) {
      const auto* pref=prefs->FindPreference(kProfileEmojiPref);
      if (pref && pref->IsUserModifiable() && IsSpaceIcon(icon)) prefs->SetString(kProfileEmojiPref,base::UTF16ToUTF8(icon));
     } else if (HasWritableWorkspaceRegistry(prefs)) {
      auto registry=prefs->GetDict(kWorkspaceRegistryPref).Clone();
      if (SetSpaceIcon(registry,id,icon)) prefs->SetDict(kWorkspaceRegistryPref,std::move(registry));
     }
     if(widget) widget->Close();
     RefreshSpaces(window.get(),false);
     RefreshLibrarySpaces(window.get());
    },window,id,icon,widget));
   },window,id,icon,base::Unretained(button)));
  }
 }
 dialog->SetContentsView(std::move(content));
 constrained_window::CreateBrowserModalDialogViews(std::move(dialog),BrowserView::GetBrowserViewForBrowser(window.get())->GetWidget()->GetNativeWindow())->Show();
}
// The lifted icon: about 8% larger than its place.
constexpr float kLiftScale = 1.08f;
constexpr int kShadowBlur = 8;
constexpr auto kSiblingSlide = base::Milliseconds(150);

// A soft shadow under the lifted icon, on a layer of its own.
class DragShadow : public views::View {
 METADATA_HEADER(DragShadow, views::View)
 public:
 DragShadow() {
  SetPaintToLayer();
  layer()->SetFillsBoundsOpaquely(false);
  SetCanProcessEventsWithinSubtree(false);
  SetProperty(views::kViewIgnoredByLayoutKey,true);
  GetViewAccessibility().SetIsIgnored(true);
 }
 void OnPaint(gfx::Canvas* canvas) override {
  // Layers of faint black, the widest first: the middle is the darkest.
  const gfx::RectF whole(GetLocalBounds());
  for(int i=0;i<kShadowBlur;++i) {
   cc::PaintFlags flags;flags.setAntiAlias(true);flags.setColor(SkColorSetARGB(9,0,0,0));
   gfx::RectF rect=whole;rect.Inset(float(i));rect.Offset(0,1.5f);
   canvas->DrawRoundRect(rect,rect.width()/2,flags);
  }
 }
};
BEGIN_METADATA(DragShadow)
END_METADATA

}  // namespace
// The drop of a dragged icon (from place `from` to place `to` of the row as it
// showed): the row's order is saved on this computer, and, when the icon passed
// others of its own Profile, that Profile's registry gets the new order too (it
// is synced; nothing else changes). Not when the row is no longer the one the
// drag was over (a sync, another window, a Profile loading): the place chosen
// means nothing then. Everything that reads the row follows.
void SaveSpaceRowOrder(base::WeakPtr<BrowserWindowInterface> window,std::vector<SpaceRowEntry> shown,size_t from,size_t to) {
 const auto done=[&] { if(window) RefreshSpaceSwitcher(window.get()); };
 auto* manager=g_browser_process->profile_manager();
 if(!window || !manager || window->GetType()!=BrowserWindowInterface::TYPE_NORMAL || window->GetProfile()->IsOffTheRecord() || !SpaceRowOrderWritable()) return done();
 std::map<std::string,base::FilePath> paths;
 const auto profiles=SpaceRowProfiles(&paths);
 const auto items=[](const std::vector<SpaceRowEntry>& row) {
  std::vector<SpaceRowItem> out;
  for(const auto& entry:row) out.push_back({SpaceRowProfileName(entry.profile),entry.space});
  return out;
 };
 const auto plan=PlanSpaceRowDrop(profiles,SavedSpaceRowOrder(),items(shown),items(CurrentSpaceRow()),from,to);
 if(!plan) return done();
 Profile* profile=nullptr;base::DictValue registry;
 if(plan->registry) {
  profile=manager->GetProfileByPath(paths.at(plan->registry_profile));
  // Neither is written unless both can be.
  if(!profile || profile->GetPrefs()->ReadOnly() || !HasWritableWorkspaceRegistry(profile->GetPrefs())) return done();
  registry=profile->GetPrefs()->GetDict(kWorkspaceRegistryPref).Clone();
  if(!MoveSpaceTo(registry,plan->registry_space,plan->registry_place)) return done();
 }
 WriteSpaceRowOrder(WithUnsettledPlaces(plan->keys,SavedSpaceRowOrder()));
 if(profile) profile->GetPrefs()->SetDict(kWorkspaceRegistryPref,std::move(registry));
 done();
}
// Whether a pending move (a journal entry in Local State) names this Space: neither copy is lifted (nor a card on the Spaces page).
bool SpaceMovesNow(const std::string& profile,const std::string& space) {
  PrefService* local=g_browser_process?g_browser_process->local_state():nullptr;
  return local && local->FindPreference(kPendingSpaceMovesPref) && SpaceIsMoving(local->GetList(kPendingSpaceMovesPref),profile,space);
}
namespace {
// Another Profile takes over this same window (Arc-style), not a new one.
void SelectSpace(Window window,base::FilePath profile,std::string id) {
 if (!window) return;
 // An open Create a Space panel leaves with the click (Arc). Another Space of this Profile leaves it through the footer's
 // refresh (RefreshSpaceSwitcher); another Profile hands the window over, which refreshes nothing here.
 if (profile!=window->GetProfile()->GetPath()) DismissCreateSpacePanel(window.get(),/*back=*/false);
 SelectSpaceFromIcon(window.get(),profile,id);
}
class SpaceIconButton : public LibraryTextButton, public views::ContextMenuController {
 METADATA_HEADER(SpaceIconButton, LibraryTextButton)
 public:
 SpaceIconButton(Window window,base::FilePath profile,std::string id,std::u16string icon,std::u16string name,std::u16string profile_name,bool selected)
  : LibraryTextButton(base::BindRepeating([](Window w,base::FilePath p,std::string id) {
      base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE,base::BindOnce(&SelectSpace,w,p,id));
    },window,profile,id),icon.empty()?u"●":icon,selected),window_(window),profile_(profile),id_(id),name_(name),profile_name_(profile_name) {
  // Arc's footer: about 12 pt icons on a 28 pt target, 32 pt apart. A Space
  // without an icon shows a small dot.
  SetBorder(views::CreateEmptyBorder(gfx::Insets(1)));
  SetHorizontalAlignment(gfx::ALIGN_CENTER);
  SetPreferredSize(gfx::Size(28,28)); SetMinSize(gfx::Size(28,28));
  label()->SetFontList(label()->font_list().DeriveWithSizeDelta(icon.empty()?-5:-1));
  set_context_menu_controller(this);
  // The row's scroller is as high as the icons: a ring outside them is cut off above and below.
  views::FocusRing::Install(this);
  views::FocusRing::Get(this)->SetOutsetFocusRingDisabled(true);
  GetViewAccessibility().SetName(u"Switch to "+name+u" — "+profile_name);
  // The bubble: the Space, its Profile and its Go to Space key, the Nth icon of
  // the row (crescent/shortcut_tooltip.h).
  SetShortcutTooltip(this,base::BindRepeating(&SpaceIconButton::Tip,base::Unretained(this)));
 }
 const base::FilePath& profile() const { return profile_; }
 const std::string& space_id() const { return id_; }
 // A press and drag moves the icon along the row (SpaceSwitcher); a plain
 // click still switches.
 bool OnMousePressed(const ui::MouseEvent& event) override;
 bool OnMouseDragged(const ui::MouseEvent& event) override;
 void OnMouseReleased(const ui::MouseEvent& event) override;
 void OnMouseCaptureLost() override;
 void ShowContextMenuForViewImpl(views::View*,const gfx::Point& point,ui::mojom::MenuSourceType) override;
 private:
 // Ends the press this icon holds, in its row.
 void EndPress();
 std::optional<ShortcutTip> Tip() const {
  if(!window_) return std::nullopt;
  ShortcutTip tip{.name=name_,.detail=profile_name_,.help=u"Right-click for Space options"};
  if(const int command=GoToSpaceCommandFor(window_.get(),profile_,id_)) tip.shortcut=CurrentShortcut(window_.get(),command);
  return tip;
 }
 Window window_;base::FilePath profile_;std::string id_;std::u16string name_,profile_name_;
 std::optional<gfx::Point> press_;
 bool menu_press_=false;  // the press is a Ctrl-click that opened the Space's menu
};
BEGIN_METADATA(SpaceIconButton)
END_METADATA
class SpaceSwitcher : public views::View, public ui::EventObserver, public views::WidgetObserver {
 METADATA_HEADER(SpaceSwitcher,views::View)
 public:
 explicit SpaceSwitcher(BrowserWindowInterface* browser):window_(browser->GetWeakPtr()) {
  SetID(kSpaceSwitcherViewID);
  auto* layout=SetLayoutManager(std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kHorizontal,gfx::Insets(),4));
  layout->set_main_axis_alignment(views::BoxLayout::MainAxisAlignment::kCenter);
  layout->set_cross_axis_alignment(views::BoxLayout::CrossAxisAlignment::kCenter);
  profiles_=std::make_unique<LibraryProfileObserver>(base::BindRepeating(&SpaceSwitcher::Changed,weak_.GetWeakPtr()));
  Queue();
 }
 // The observer reported a change: what was read from a Profile's file may be stale.
 void Changed() {
  for(auto& [path,saved]:saved_icons_) saved.stale=true;
  Queue();
 }
 // Every window's row rebuilds (the Profiles' shared state changed).
 static void QueueAll() {
  for(auto* browser:GetAllBrowserWindowInterfaces()) {
   if(browser->GetType()!=BrowserWindowInterface::TYPE_NORMAL) continue;
   auto* view=BrowserView::GetBrowserViewForBrowser(browser);
   if(view) if(auto* switcher=FindLibraryControl<SpaceSwitcher>(view)) switcher->Queue();
  }
 }
 void Queue() {
  if(queued_) return;queued_=true;
  base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE,base::BindOnce(&SpaceSwitcher::Rebuild,weak_.GetWeakPtr()));
 }
 // The left button went down on an icon. Until its release, or its capture is
 // lost, the row is not rebuilt under it (the button would be deleted), and the
 // window ceasing to be the active one calls the press off.
 void ScrolledByHand() {reveal_timer_.Stop();}
 void Press() {
  EndPress();
  // The row must not move by itself under the pointer.
  reveal_timer_.Stop();
  pressed_=true;
  if(views::Widget* window=GetWidget()?GetWidget()->GetPrimaryWindowWidget():nullptr) active_window_.Observe(window);
 }
 // The press is over: a drag still under way is called off, and a rebuild that
 // waited is made.
 void EndPress() {
  Finish(/*drop=*/false);
  pressed_=spent_=false;
  active_window_.Reset();
  if(std::exchange(rebuild_owed_,false)) Queue();
 }
 // views::WidgetObserver: another app or window took the front. macOS may keep
 // the mouse capture here, so the release still arrives: it must neither save
 // nor switch.
 void OnWidgetActivationChanged(views::Widget*,bool active) override {
  if(active || !pressed_) return;
  spent_=true;
  Finish(/*drop=*/false);
 }
 void OnWidgetDestroying(views::Widget*) override { active_window_.Reset(); }
 // Out of the window, no release will come.
 void RemovedFromWidget() override { EndPress(); }
 // Hidden, by itself or with an ancestor (the sidebar hidden by its key, the
 // floating card gone): Views gives a hidden view no release, so the press is
 // called off now and a waiting rebuild is made. Should the row show again with
 // the button still down, that release is neither a click nor a drop.
 // Shown again, also with its whole window (another Profile's comes forward): the shown Space's icon comes into view, since a
 // hidden window's row cannot scroll, no frame being drawn.
 void VisibilityChanged(views::View*,bool visible) override {
  if(visible) {RevealSoon(8);return;}
  if(!pressed_) return;
  EndPress();
  spent_=true;
 }
 // Starts a drag of `icon`, pressed at `press`, once the pointer has moved far
 // enough, or moves the one under way: true while a drag has the event. Any icon
 // of the row, once there is another to change places with.
 bool Drag(SpaceIconButton* icon,const gfx::Point& press,const ui::MouseEvent& event) {
  if(spent_) return true;
  if(!drag_) {
   if(!event.IsOnlyLeftMouseButton() || !views::View::ExceededDragThreshold(event.location()-press) || !Lift(icon,press)) return false;
  }
  if(!drag_->canceled) Follow(ScreenPoint(icon,event));
  return true;
 }
 // The button is up: true when there was a drag, or the press was called off, so
 // it is not a click.
 bool Release(SpaceIconButton* icon,const ui::MouseEvent& event) {
  const bool spent=spent_ || drag_;
  if(drag_) {
   if(!drag_->canceled) Follow(ScreenPoint(icon,event));
   Finish(/*drop=*/true);
  }
  EndPress();
  return spent;
 }
 // ui::EventObserver: Esc puts the icon back.
 using views::View::OnEvent;
 void OnEvent(const ui::Event& event) override {
  if(!drag_ || !event.IsKeyEvent() || event.AsKeyEvent()->key_code()!=ui::VKEY_ESCAPE) return;
  // Put back at once; the button's release is then neither a click nor a drop.
  // (Not inside the monitor's own callback: ending the drag deletes the monitor.)
  drag_->canceled=true;spent_=true;scroll_timer_.Stop();
  base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE,base::BindOnce([](base::WeakPtr<SpaceSwitcher> self) {
   if(self) self->Finish(/*drop=*/false);
  },weak_.GetWeakPtr()));
 }
 private:
 struct IconDrag {
  std::vector<SpaceRowEntry> row;  // The whole row as it showed,
  std::vector<gfx::Rect> slots;    // and the places of its icons as they show (mirrored in a right-to-left row),
  std::vector<gfx::Rect> places;   // and as the layout has them (what SetBoundsRect takes).
  std::vector<size_t> aimed;       // The place each icon was last sent to.
  size_t from=0,to=0;
  int grab=0;                      // How far from its left edge the icon was pressed.
  gfx::Point last;                 // The pointer, on screen.
  bool canceled=false;
 };
 static gfx::Point ScreenPoint(views::View* view,const ui::MouseEvent& event) {
  gfx::Point point=event.location();
  views::View::ConvertPointToScreen(view,&point);
  return point;
 }
 // Every icon of the row, in order.
 std::vector<SpaceIconButton*> Icons() {
  std::vector<SpaceIconButton*> icons;
  for(views::View* child:children())
   if(auto* icon=views::AsViewClass<SpaceIconButton>(child)) icons.push_back(icon);
  return icons;
 }
 // Lifts `icon` (pressed at `press`, in its own coordinates): every icon gets a
 // layer, the lifted one on top with a shadow. The layout keeps the places; the
 // layers' transforms show the shuffle.
 bool Lift(SpaceIconButton* icon,const gfx::Point& press) {
  if(!window_ || window_->GetType()!=BrowserWindowInterface::TYPE_NORMAL || window_->GetProfile()->IsOffTheRecord() || !GetWidget()) return false;
  const auto icons=Icons();
  if(icons.size()<2) return false;
  // Neither copy of a Space that is being moved to another Profile: its place is settled when the move ends.
  if(!icon->space_id().empty() && SpaceMovesNow(SpaceRowProfileName(icon->profile()),icon->space_id())) return false;
  IconDrag drag{.grab=press.x()};
  for(size_t i=0;i<icons.size();++i) {
   drag.row.push_back({icons[i]->profile(),icons[i]->space_id()});
   drag.slots.push_back(SpaceDragMirror(icons[i]->bounds(),width(),base::i18n::IsRTL()));
   drag.places.push_back(icons[i]->bounds());
   drag.aimed.push_back(i);
   if(icons[i]==icon) drag.from=drag.to=i;
   icons[i]->SetPaintToLayer();
   icons[i]->layer()->SetFillsBoundsOpaquely(false);
  }
  // Under the lifted icon, over the others.
  auto shadow=std::make_unique<DragShadow>();
  gfx::Rect shade=icon->bounds();
  shade.Inset(-kShadowBlur);
  shadow->SetBoundsRect(shade);
  shadow_=AddChildView(std::move(shadow));
  icon->layer()->parent()->StackAtTop(icon->layer());
  icon->layer()->parent()->StackBelow(shadow_->layer(),icon->layer());
  drag_=std::move(drag);
  keys_=views::EventMonitor::CreateWindowMonitor(this,GetWidget()->GetNativeWindow(),{ui::EventType::kKeyPressed});
  return true;
 }
 views::ScrollView* Scroller() {
  for(views::View* up=parent();up;up=up->parent())
   if(auto* scroll=views::AsViewClass<views::ScrollView>(up)) return scroll;
  return nullptr;
 }
 // The pointer is at `point` (screen): the dragged icon goes with it, the
 // others make room, and off the row they all go back.
 void Follow(const gfx::Point& point) {
  drag_->last=point;
  views::ScrollView* scroll=Scroller();
  // Only what shows of the viewport: the floating sidebar, sliding, hangs partly
  // outside the window, and a release there is off the row.
  views::View* port=this;
  if(scroll) port=scroll;
  gfx::Rect row=port->GetVisibleBounds();
  views::View::ConvertRectToScreen(port,&row);
  const bool inside=SpaceDragInRow(row,point);
  gfx::Point here=point;
  views::View::ConvertPointFromScreen(this,&here);
  int left=drag_->slots[drag_->from].x();
  size_t to=drag_->from;
  if(inside) {
   left=SpaceDragLeft(drag_->slots,here.x(),drag_->grab);
   to=SpaceDragPlace(drag_->slots,left);
  }
  if(to!=drag_->to) {
   drag_->to=to;
   if(window_) PlayInteractionFeedback(window_->GetProfile(),/*reorder=*/true);
  }
  Arrange(left);
  scroll_step_=scroll && inside?SpaceDragScrollStep(row,point.x()):0;
  if(base::i18n::IsRTL()) scroll_step_=-scroll_step_;
  if(!scroll_step_) scroll_timer_.Stop();
  else if(!scroll_timer_.IsRunning()) scroll_timer_.Start(FROM_HERE,base::Milliseconds(16),this,&SpaceSwitcher::ScrollTick);
 }
 // The lifted icon follows the pointer at once; the others slide to the place
 // they have now, but only when it is not the one they were already going to.
 void Arrange(int dragged_left) {
  const auto icons=Icons();
  if(icons.size()!=drag_->slots.size()) return;
  const bool still=gfx::Animation::PrefersReducedMotion();
  for(size_t i=0;i<icons.size();++i) {
   ui::Layer* layer=icons[i]->layer();
   if(!layer) continue;
   if(i==drag_->from) {
    const int dx=dragged_left-drag_->slots[i].x();
    layer->SetTransform(SpaceDragLiftTransform(dx,gfx::SizeF(layer->size()),kLiftScale));
    if(shadow_ && shadow_->layer()) shadow_->layer()->SetTransform(SpaceDragLiftTransform(dx,gfx::SizeF(shadow_->layer()->size()),kLiftScale));
    continue;
   }
   const size_t place=SpaceSlotWhileDragged(i,drag_->from,drag_->to);
   if(drag_->aimed[i]==place) continue;
   drag_->aimed[i]=place;
   gfx::Transform slide;
   slide.Translate(drag_->slots[place].x()-drag_->slots[i].x(),0);
   if(still) {
    layer->GetAnimator()->StopAnimating();
    layer->SetTransform(slide);
    continue;
   }
   ui::ScopedLayerAnimationSettings settings(layer->GetAnimator());
   settings.SetTransitionDuration(kSiblingSlide);
   settings.SetTweenType(gfx::Tween::EASE_OUT);
   layer->SetTransform(slide);
  }
 }
 void ScrollTick() {
  views::ScrollView* scroll=Scroller();
  if(!drag_ || drag_->canceled || !scroll || !scroll->contents() || !scroll_step_) {scroll_timer_.Stop();return;}
  const gfx::PointF offset=scroll->CurrentOffset();
  const float x=SpaceDragScrollTarget(offset.x(),scroll_step_,scroll->contents()->width(),scroll->GetVisibleRect().width());
  if(x==offset.x()) {scroll_timer_.Stop();return;}  // at the end, or the row fits
  scroll->ScrollToOffset(gfx::PointF(x,offset.y()));
  Follow(drag_->last);
 }
 // The drag is over: the layers go, the icons stand where a drop leaves them
 // until the row is rebuilt, and a drop is saved once this event is over.
 void Finish(bool drop) {
  if(!drag_) return;
  const IconDrag drag=*std::exchange(drag_,std::nullopt);
  scroll_timer_.Stop();keys_.reset();
  const bool save=drop && !drag.canceled && drag.to!=drag.from;
  const auto icons=Icons();
  for(size_t i=0;i<icons.size() && i<drag.slots.size();++i) {
   if(icons[i]->layer()) icons[i]->layer()->GetAnimator()->StopAnimating();
   icons[i]->DestroyLayer();
   if(save) icons[i]->SetBoundsRect(drag.places[SpaceSlotWhileDragged(i,drag.from,drag.to)]);
   else icons[i]->SetBoundsRect(drag.places[i]);
  }
  // Hidden, not removed: that would lay the icons out again in the old order
  // before the rebuild. The rebuild removes it.
  if(shadow_) std::exchange(shadow_,nullptr)->layer()->SetVisible(false);
  if(save) base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE,base::BindOnce(&SaveSpaceRowOrder,window_,drag.row,drag.from,drag.to));
  else {force_rebuild_=true;Queue();}
 }
// Reads the Preferences of a Profile that is not loaded when what was read of it may be out of date.
 void ReadIfStale(const base::FilePath& path) {
  SavedIcon& saved=saved_icons_[path];
  if(!saved.stale || saved.reading) return;
  saved.reading=true;saved.stale=false;
  base::ThreadPool::PostTaskAndReplyWithResult(FROM_HERE,{base::MayBlock(),base::TaskPriority::USER_VISIBLE},
   base::BindOnce(&ReadSavedProfileIcon,path),base::BindOnce([](base::WeakPtr<SpaceSwitcher> self,base::FilePath path,SavedProfileRead read) {
    if(!self) return;
    auto& saved=self->saved_icons_[path];
    // What the file says of its Spaces is what every row (and every window's) takes: a Profile with none shows no icon.
    auto& counts=UnloadedSpaceCounts();
    const auto known=counts.find(path);
    const std::optional<size_t> before=known==counts.end()?std::nullopt:std::optional<size_t>(known->second);
    // A count the row already holds (written when the Profile was loaded, space_row.h) is newer than the file the FIRST time the file is read (it may not have been written yet): then the file only
    // tells what is not known. Every later reading that differs from the one before it is a change made on disk (a sync, another process), and any such count (N to 0 too) is taken.
    if(const auto next=SharedSpaceCountAfterRead(before,saved.file_spaces,read.spaces)) counts[path]=*next;
    if(read.spaces) saved.file_spaces=read.spaces;
    const auto after=counts.find(path);
    const std::optional<size_t> now=after==counts.end()?std::nullopt:std::optional<size_t>(after->second);
    const bool changed=saved.icon!=read.icon || before!=now;
    saved.icon=std::move(read.icon);saved.reading=false;
    // The count is shared by every window's row: when it changed, all of them rebuild, so that no window keeps an icon (or lacks one) that the others do not.
    if(before!=now) SpaceSwitcher::QueueAll();
    // Asked again while it was being read: read again.
    if(changed || saved.stale) self->Queue();
   },weak_.GetWeakPtr(),path));
 }
 // One icon of the row: what it shows (the row is made again only when this list changes).
 struct IconSpec {
  base::FilePath profile;std::string id;std::u16string icon,name,description;bool selected=false;
  bool operator==(const IconSpec&) const=default;
 };
 void Rebuild() {
  TRACE_EVENT0("views","Crescent.SpaceSwitcher.Rebuild");
  queued_=false;if(!window_) return;
  // Not under a press or a drag, which holds one of the icons: once it is over.
  if(pressed_) {rebuild_owed_=true;return;}
  auto* manager=g_browser_process->profile_manager();
  if(!manager) {shadow_=nullptr;RemoveAllChildViews();built_=false;return;}
  // The Profiles that are not loaded are read first, hidden ones too: one with no Space shows no icon, and may get one.
  for(auto* entry:manager->GetProfileAttributesStorage().GetAllProfilesAttributes())
   if(!entry->IsOmitted() && !manager->GetProfileByPath(entry->GetPath())) ReadIfStale(entry->GetPath());
  std::vector<IconSpec> specs;
  // The row is the shared one (crescent/space_row.h): the same order Next/Previous
  // Space, Go to Space N and the Spaces page use.
  for(const auto& slot:CurrentSpaceRow()) {
   const auto path=slot.profile;
   auto* entry=manager->GetProfileAttributesStorage().GetProfileAttributesWithPath(path);
   if(!entry) continue;
   auto* profile=manager->GetProfileByPath(path);
   std::u16string profile_name=entry->GetLocalProfileName();
   std::u16string icon;
   if(profile) icon=base::UTF8ToUTF16(profile->GetPrefs()->GetString(kProfileEmojiPref));
   else icon=saved_icons_[path].icon;  // What was read last shows until a newer reading arrives.
   if(!IsSpaceIcon(icon)) icon.clear();
   // Whatever the loaded Profile holds, writable or not (the row lists its Spaces on the same terms, space_row.h): a read-only registry still has its Spaces, and clicking an icon only switches to it.
   const auto* preference=profile?profile->GetPrefs()->FindPreference(kWorkspaceRegistryPref):nullptr;
   const base::Value* effective=preference?preference->GetValue():nullptr;
   if(!slot.space.empty() && effective && effective->is_dict() && IsValidWorkspaceRegistry(effective->GetDict())) {
    const auto& registry=effective->GetDict();
    if(const auto* spaces=registry.FindList("spaces")) {
     for(const auto& value:*spaces) {
      const auto& record=value.GetDict();const auto id=*record.FindString("id");
      if(id!=slot.space) continue;
      auto space_icon=SpaceIcon(record);if(space_icon.empty()) space_icon=icon;
      specs.push_back({path,id,space_icon,base::UTF8ToUTF16(*record.FindString("name")),
         (icon.empty()?u"🙂":icon)+u" "+profile_name,profile==window_->GetProfile() && id==ActiveSpace(window_.get())});
     }
     continue;
    }
   }
   if(slot.space.empty()) specs.push_back({path,"",icon,profile_name,u"Profile",false});
  }
  // Every refresh of the sidebar asks for this row: it is made again only when an icon, a name or the Space shown changed
  // (or a drag left the icons out of place).
  if(!SpaceRowRebuilds(force_rebuild_,built_,specs==specs_)) return;
  force_rebuild_=false;built_=true;specs_=specs;
  const gfx::Size before=GetPreferredSize({});
  shadow_=nullptr;
  RemoveAllChildViews();
  for(const auto& spec:specs) AddChildView(std::make_unique<SpaceIconButton>(window_,spec.profile,spec.id,spec.icon,spec.name,spec.description,spec.selected));
  // When the row overflows, keep the shown Space's icon in view once the row
  // has been laid out at its new size.
  reveal_selected_=true;
  // And again when the compositor has the row's new size: until its next frames it stops at the old end, one icon short of a new Space's.
  RevealSoon(8);
  if(GetPreferredSize({})!=before) PreferredSizeChanged();
  InvalidateLayout();
  // New buttons have empty hit bounds until layout. This row is laid out now, before another click can target it, even between
  // compositor frames: it alone, not the window (a layout of the whole window costs tens of milliseconds with many tabs).
  if(IsDrawn()) DeprecatedLayoutImmediately();
 }
 // Looks `times` whether the icon shows whole, each time after twice the wait, and reveals it when not. All of them, also once it
 // shows: a browser that is still starting takes seconds to its first frames, and lays this row out before the sidebar has its
 // width. The person's own scroll, or the keyboard in the row, ends it.
 void RevealSoon(int times) {
  reveal_timer_.Start(FROM_HERE,base::Milliseconds(32<<(8-std::clamp(times,1,8))),base::BindOnce([](SpaceSwitcher* self,int left) {
   if(self->pressed_ || self->drag_) return;
   const auto* focus=self->GetFocusManager();
   if(focus && focus->GetFocusedView() && self->Contains(focus->GetFocusedView())) return;  // the keyboard is on another icon
   for(views::View* child:self->children()) if(auto* button=views::AsViewClass<SpaceIconButton>(child); button && button->is_selected()) {
    if(!self->queued_ && (button->size().IsEmpty() || button->GetVisibleBounds()!=button->GetLocalBounds())) self->RevealSelected();
    break;
   }
   if(left>1) self->RevealSoon(left-1);
  },base::Unretained(this),times));
 }
 // Brings the shown Space's icon into view when the row overflows.
 void RevealSelected() {
  for(views::View* child:children()) if(auto* button=views::AsViewClass<SpaceIconButton>(child); button && button->is_selected()) {
   button->ScrollViewToVisible();break;
  }
 }
 void Layout(PassKey) override {
  LayoutSuperclass<views::View>(this);
  // The layout put every icon back in the saved order: show the drag again.
  if(drag_ && !drag_->canceled) {
   const auto icons=Icons();
   for(size_t i=0;i<icons.size() && i<drag_->slots.size();++i) {
    drag_->places[i]=icons[i]->bounds();
    drag_->slots[i]=SpaceDragMirror(icons[i]->bounds(),width(),base::i18n::IsRTL());
   }
   Follow(drag_->last);
  }
  // Not before the row has a size and its scroll area is shown: the request stays
  // until a layout that has them (a window just made lays the row out empty first).
  views::ScrollView* scroll=Scroller();
  // A viewport that changed width (the sidebar resized) shows the selected icon again, and once more when the compositor has the new size.
  if(scroll && scroll->width()!=viewport_width_) {viewport_width_=scroll->width();reveal_selected_=true;RevealSoon(8);}
  if(!reveal_selected_ || !scroll || width()<=0 || scroll->width()<=0) return;
  reveal_selected_=false;
  RevealSelected();
 }
 Window window_;std::unique_ptr<LibraryProfileObserver> profiles_;bool queued_=false;bool reveal_selected_=false;
 // Profiles not loaded: the icon last read from their Preferences file, and whether
 // it may be out of date (a sync can write the file; the observer says when).
 struct SavedIcon {std::u16string icon;bool stale=true;bool reading=false;std::optional<size_t> file_spaces;};
 std::map<base::FilePath,SavedIcon> saved_icons_;
 int viewport_width_=0;
 std::vector<IconSpec> specs_;bool built_=false;bool force_rebuild_=false;
 std::optional<IconDrag> drag_;raw_ptr<DragShadow> shadow_=nullptr;bool pressed_=false;bool spent_=false;bool rebuild_owed_=false;int scroll_step_=0;
 base::ScopedObservation<views::Widget,views::WidgetObserver> active_window_{this};
 base::OneShotTimer reveal_timer_;base::RepeatingTimer scroll_timer_;std::unique_ptr<views::EventMonitor> keys_;
 base::WeakPtrFactory<SpaceSwitcher> weak_{this};
};
BEGIN_METADATA(SpaceSwitcher)
END_METADATA
bool SpaceIconButton::OnMousePressed(const ui::MouseEvent& event) {
 // Ctrl-click is a right-click on a Mac (Arc's footer icons answer to both): the Space's menu, for this Space, and no click on the icon. (Where the
 // platform already makes it a right-click, the view's own context menu handling answers and this is not reached.)
 menu_press_=event.IsLeftMouseButton() && !event.IsRightMouseButton() && event.IsControlDown();
 if(menu_press_) {
  gfx::Point at=event.location();
  views::View::ConvertPointToScreen(this,&at);
  ShowContextMenuForViewImpl(this,at,ui::mojom::MenuSourceType::kMouse);
  return true;
 }
 press_=event.IsOnlyLeftMouseButton()?std::optional(event.location()):std::nullopt;
 if(auto* row=views::AsViewClass<SpaceSwitcher>(parent())) {
  if(press_) row->Press();
  else row->EndPress();
 }
 return LibraryTextButton::OnMousePressed(event);
}
void SpaceIconButton::EndPress() {
 press_.reset();
 if(auto* row=views::AsViewClass<SpaceSwitcher>(parent())) row->EndPress();
}
void SpaceIconButton::ShowContextMenuForViewImpl(views::View*,const gfx::Point& point,ui::mojom::MenuSourceType) {
 // The menu takes the press over: no release may follow it.
 EndPress();
 if(!window_) return;
 // A Space of a loaded Profile: Arc's Space menu (also for another Profile's
 // Space; its actions hand the window over first when needed).
 if(!id_.empty()) {ShowSpaceMenu(window_.get(),profile_,id_,this,point,true);return;}
 if(window_->GetProfile()->GetPath()==profile_) ChooseIcon(window_,id_);
 else {
  HandOffToProfile(window_.get(),profile_,id_,base::BindOnce([](std::string id,BrowserWindowInterface* w){if(w) ChooseIcon(w->GetWeakPtr(),id);},id_));
 }
}
bool SpaceIconButton::OnMouseDragged(const ui::MouseEvent& event) {
 if(auto* row=views::AsViewClass<SpaceSwitcher>(parent()); row && press_ && row->Drag(this,*press_,event)) return true;
 return LibraryTextButton::OnMouseDragged(event);
}
void SpaceIconButton::OnMouseReleased(const ui::MouseEvent& event) {
 press_.reset();
 // The release of a Ctrl-click that opened the menu is no click on the icon.
 if(std::exchange(menu_press_,false)) {SetState(STATE_NORMAL);return;}
 if(auto* row=views::AsViewClass<SpaceSwitcher>(parent()); row && row->Release(this,event)) {SetState(STATE_NORMAL);return;}
 LibraryTextButton::OnMouseReleased(event);
}
void SpaceIconButton::OnMouseCaptureLost() {
 EndPress();
 LibraryTextButton::OnMouseCaptureLost();
}
}
std::unique_ptr<views::View> CreateSpaceSwitcher(BrowserWindowInterface* browser) {return std::make_unique<SpaceSwitcher>(browser);}
void SpaceRowScrolledByHand(views::View* row) {if(auto* switcher=views::AsViewClass<SpaceSwitcher>(row)) switcher->ScrolledByHand();}
void RefreshSpaceSwitcher(BrowserWindowInterface* browser) {
  TRACE_EVENT0("views", "Crescent.RefreshSpaceSwitcher");
 auto* view=BrowserView::GetBrowserViewForBrowser(browser);
 if(view) if(auto* switcher=FindLibraryControl<SpaceSwitcher>(view)) switcher->Queue();
 // The Space the window shows may have changed: a Create a Space panel for another Space leaves.
 CreateSpacePanelFollowsActiveSpace(browser);
 // And a draft that no panel holds goes (once this event is over: a draft and its panel are made in one go).
 if(browser) SweepOrphanDraftsSoon(browser->GetProfile()->GetPath());
}
void ShowSpaceIconPicker(BrowserWindowInterface* browser,std::string id) {if(browser) ChooseIcon(browser->GetWeakPtr(),id);}
void ShowProfileIconPicker(BrowserWindowInterface* browser) {if(browser) ChooseIcon(browser->GetWeakPtr(),"");}

std::vector<SidebarDropZone> SpaceDropZones(views::View* root, BrowserWindowInterface* browser) {
 std::vector<SidebarDropZone> zones;
 views::View* row=root?root->GetViewByID(kSpaceSwitcherViewID):nullptr;
 if(!row || !browser || !row->IsDrawn()) return zones;
 const std::string active=ActiveSpace(browser);
 gfx::Rect shown=row->GetBoundsInScreen();
 if(views::View* scroll=root->GetViewByID(kSpaceRowScrollViewID)) shown.Intersect(scroll->GetBoundsInScreen());
 std::function<void(views::View*)> visit=[&](views::View* view){
  for(views::View* child:view->children()) {
   if(auto* icon=views::AsViewClass<SpaceIconButton>(child)) {
    if(icon->IsDrawn() && icon->profile()==browser->GetProfile()->GetPath() && !icon->space_id().empty() &&
       icon->space_id()!=active) {
     gfx::Rect rect=icon->GetBoundsInScreen();
     rect.Intersect(shown);
     if(!rect.IsEmpty()) zones.push_back({SidebarDropKind::kSpace,rect,0,0,icon->space_id()});
    }
    continue;
   }
   visit(child);
  }
 };
 visit(row);
 return zones;
}
}
