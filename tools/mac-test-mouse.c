// Copyright 2026 Crescent Authors. MIT License.
// For QA runs of the macOS browser: plays the left mouse button as a person does, through the system's event stream, so
// a window sees a real press, drag and release. Usage: mac-test-mouse <step>... where a step is down:X,Y, drag:X,Y,
// up:X,Y, move:X,Y or wait:MS (points in global display coordinates, the top-left of the main display at 0,0). A drag
// step goes there in small moves, as a hand does. It needs a terminal that may control the computer (Accessibility).
#include <ApplicationServices/ApplicationServices.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static CGPoint where;

static void post(CGEventType type, CGPoint point) {
  CGEventRef event = CGEventCreateMouseEvent(NULL, type, point, kCGMouseButtonLeft);
  if (!event) {
    fprintf(stderr, "could not make a mouse event\n");
    exit(1);
  }
  CGEventPost(kCGHIDEventTap, event);
  CFRelease(event);
  where = point;
}

int main(int argc, char** argv) {
  CGEventRef now = CGEventCreate(NULL);
  where = CGEventGetLocation(now);
  CFRelease(now);
  for (int i = 1; i < argc; ++i) {
    char name[8] = {0};
    double x = 0, y = 0;
    if (sscanf(argv[i], "wait:%lf", &x) == 1) {
      usleep((useconds_t)(x * 1000));
      continue;
    }
    if (sscanf(argv[i], "%7[a-z]:%lf,%lf", name, &x, &y) != 3) {
      fprintf(stderr, "unknown step: %s\n", argv[i]);
      return 2;
    }
    const CGPoint to = CGPointMake(x, y);
    if (!strcmp(name, "down")) {
      post(kCGEventLeftMouseDown, to);
    } else if (!strcmp(name, "up")) {
      post(kCGEventLeftMouseUp, to);
    } else if (!strcmp(name, "move")) {
      post(kCGEventMouseMoved, to);
    } else if (!strcmp(name, "drag")) {
      const CGPoint from = where;
      for (int step = 1; step <= 20; ++step) {
        post(kCGEventLeftMouseDragged,
             CGPointMake(from.x + (to.x - from.x) * step / 20, from.y + (to.y - from.y) * step / 20));
        usleep(12000);
      }
    } else {
      fprintf(stderr, "unknown step: %s\n", argv[i]);
      return 2;
    }
    usleep(30000);
  }
  return 0;
}
