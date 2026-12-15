// Copyright 2026 Crescent Authors. MIT License.
// The floating sidebar in a window (floating_sidebar_policy.h has the rules).
// VerticalTabStripRegionView owns one; the browser layout asks it where the
// card goes. The sidebar view never moves to another widget: while it is
// hidden (⌘S) and revealed, it is laid out as a card over the page. Defined in
// floating_sidebar.cc, compiled into //chrome/browser/ui/views/frame:browser_view.
#pragma once
#include <memory>

#include "ui/gfx/geometry/rect.h"

class BrowserView;
namespace views {
class View;
}

namespace crescent {

// What the sidebar itself knows: the hover locks Chromium's expand-on-hover
// already takes for its menus and drags.
class FloatingSidebarHost {
 public:
  // A menu, drag or resize the sidebar started is in progress.
  virtual bool IsFloatingSidebarInUse() const = 0;
  // The address field's suggestions are open.
  virtual bool IsAddressPopupOpen() const = 0;

 protected:
  virtual ~FloatingSidebarHost() = default;
};

class FloatingSidebar {
 public:
  // `sidebar` is the vertical tab strip region, a child of `browser_view`.
  static std::unique_ptr<FloatingSidebar> Create(BrowserView* browser_view, views::View* sidebar,
                                                 FloatingSidebarHost* host);
  virtual ~FloatingSidebar() = default;

  // 0 when off the page, 1 in place; in between while it slides.
  virtual double shown() const = 0;
  // Where the card goes over `page` right now; `width` is the docked width.
  virtual gfx::Rect Bounds(const gfx::Rect& page, int width) const = 0;
  virtual int corner_radius() const = 0;
  // Something the card depends on changed: a lock, focus or activation.
  virtual void Update() = 0;
  // ⌘S showed or hid the sidebar: the card goes away at once.
  virtual void Reset() = 0;
};

}  // namespace crescent
