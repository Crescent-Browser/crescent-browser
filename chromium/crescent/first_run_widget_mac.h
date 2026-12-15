// Copyright 2026 Crescent Authors. MIT License.

#ifndef CRESCENT_FIRST_RUN_WIDGET_MAC_H_
#define CRESCENT_FIRST_RUN_WIDGET_MAC_H_

namespace views {
class NativeWidget;

namespace internal {
class NativeWidgetDelegate;
}  // namespace internal
}  // namespace views

namespace crescent {

views::NativeWidget* CreateFirstRunNativeWidgetMac(
    views::internal::NativeWidgetDelegate* delegate);

}  // namespace crescent

#endif  // CRESCENT_FIRST_RUN_WIDGET_MAC_H_
