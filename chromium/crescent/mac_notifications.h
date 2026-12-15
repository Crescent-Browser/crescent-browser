// Copyright 2026 Crescent Authors. MIT License.
#pragma once
#include <cstddef>
namespace crescent {
// macOS only. Starts the Notification Center services of the existing
// notification dispatchers so macOS asks for authorization now (the service
// is otherwise not started at launch). Returns the number started; zero means
// system notifications are unavailable in this session. Implemented in
// chrome/browser/notifications/mac/notification_dispatcher_mojo.cc.
size_t RequestMacNotificationAuthorization();
}  // namespace crescent
