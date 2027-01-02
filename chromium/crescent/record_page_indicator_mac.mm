// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/record_page_indicator.h"

#import <Cocoa/Cocoa.h>

#include <optional>
#include <string>

#include "base/functional/bind.h"
#include "base/strings/sys_string_conversions.h"
#include "crescent/record_page.h"
#include "crescent/sidebar_commands.h"
#import "ui/menus/cocoa/menu_controller.h"
#include "ui/menus/simple_menu_model.h"

@interface CrescentRecordingItem : NSObject
@property(nonatomic, copy) void (^whenPressed)(void);
- (void)pressed:(id)sender;
@end
@implementation CrescentRecordingItem
@synthesize whenPressed = _whenPressed;
- (void)pressed:(id)sender {
  if (_whenPressed) _whenPressed();
}
@end

namespace crescent {
namespace {

class MacIndicator : public RecordPageIndicator {
 public:
  MacIndicator() = default;
  ~MacIndicator() override { Hide(); }

  void Refresh() override {
    // The command in the File menu says what it will do.
    for (NSMenuItem* top in NSApp.mainMenu.itemArray) {
      [top.submenu itemWithTag:kRecordPageCommand].title = base::SysUTF16ToNSString(RecordPageCommandName());
    }
    const std::optional<RecordPageState> state = GetRecordPageState();
    if (!state || state->saved) return Hide();
    if (!item_) {
      item_ = [NSStatusBar.systemStatusBar statusItemWithLength:NSVariableStatusItemLength];
      target_ = [[CrescentRecordingItem alloc] init];
      target_.whenPressed = ^{
        this->OpenMenu();
      };
      item_.button.target = target_;
      item_.button.action = @selector(pressed:);
      item_.button.imagePosition = NSImageLeading;
      item_.button.font = [NSFont monospacedDigitSystemFontOfSize:NSFont.systemFontSize weight:NSFontWeightRegular];
    }
    const std::u16string words = RecordPageWords(*state);
    NSImage* image = [NSImage imageWithSystemSymbolName:state->making ? @"film" : state->paused ? @"pause.circle.fill" : @"record.circle.fill"
                               accessibilityDescription:nil];
    if (!state->making && !state->paused) {
      image = [image imageWithSymbolConfiguration:[NSImageSymbolConfiguration configurationWithPaletteColors:@[ NSColor.systemRedColor ]]];
    }
    item_.button.image = image;
    // The time alone: a menu bar is short of room. Who reads it aloud hears all of it.
    const size_t last = words.rfind(u' ');
    item_.button.title = base::SysUTF16ToNSString(words.substr(last + 1));
    item_.button.toolTip = base::SysUTF16ToNSString(words);
    item_.button.accessibilityLabel = base::SysUTF16ToNSString(words);
  }

 private:
  void Hide() {
    if (!item_) return;
    [menu_ cancel];
    [NSStatusBar.systemStatusBar removeStatusItem:item_];
    target_.whenPressed = nil;
    item_ = nil;
    target_ = nil;
  }

  void OpenMenu() {
    menu_ = nil;  // before the model it shows
    model_ = CreateRecordPageMenu();
    if (!model_) return;
    menu_ = [[MenuControllerCocoa alloc] initWithModel:model_.get() isContextMenu:NO delegate:nil];
    // With a menu of its own the item opens it where the system wants it.
    NSStatusItem* const item = item_;
    item.menu = menu_.menu;
    [item.button performClick:nil];  // returns once the menu has closed; the recording may have ended by then
    item.menu = nil;
  }

  NSStatusItem* __strong item_ = nil;
  CrescentRecordingItem* __strong target_ = nil;
  std::unique_ptr<ui::SimpleMenuModel> model_;
  MenuControllerCocoa* __strong menu_ = nil;
};

}  // namespace

std::unique_ptr<RecordPageIndicator> RecordPageIndicator::Create() { return std::make_unique<MacIndicator>(); }

}  // namespace crescent
