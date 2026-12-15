// Copyright 2026 Crescent Authors. MIT License.

#include "crescent/first_run_widget_mac.h"

#import <Cocoa/Cocoa.h>

#include <memory>

#include "base/functional/bind.h"
#include "components/remote_cocoa/common/native_widget_ns_window.mojom.h"
#include "ui/base/hit_test.h"
#include "ui/views/widget/native_widget_mac.h"
#include "ui/views/window/frame_view.h"

namespace crescent {
namespace {

// Keep the top 28 points draggable. The welcome page keeps its scrollable
// controls below this area in the standalone Mac window.
constexpr int kDragHeight = 28;

class FirstRunNativeWidgetMac : public views::NativeWidgetMac {
 public:
  explicit FirstRunNativeWidgetMac(
      views::internal::NativeWidgetDelegate* delegate)
      : NativeWidgetMac(delegate) {}

 protected:
  void PopulateCreateWindowParams(
      const views::Widget::InitParams& widget_params,
      remote_cocoa::mojom::CreateWindowParams* params) override {
    NativeWidgetMac::PopulateCreateWindowParams(widget_params, params);
    // Extend the WebUI under the traffic lights while keeping the standard
    // titled window's controls, corners and shadow.
    params->style_mask |= NSWindowStyleMaskFullSizeContentView;
    params->titlebar_appears_transparent = true;
    params->window_title_hidden = true;
  }

  std::unique_ptr<views::FrameView> CreateFrameView() override {
    auto frame = NativeWidgetMac::CreateFrameView();
    frame->set_non_client_hit_test_callback(
        base::BindRepeating([](const gfx::Point& point) -> int {
          return point.y() >= 0 && point.y() < kDragHeight ? HTCAPTION
                                                         : HTNOWHERE;
        }));
    return frame;
  }
};

}  // namespace

views::NativeWidget* CreateFirstRunNativeWidgetMac(
    views::internal::NativeWidgetDelegate* delegate) {
  return new FirstRunNativeWidgetMac(delegate);
}

}  // namespace crescent
