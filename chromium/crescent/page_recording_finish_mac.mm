// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/page_recording_finish.h"

#import <AVFoundation/AVFoundation.h>
#import <CoreImage/CoreImage.h>
#import <CoreText/CoreText.h>
#import <CoreVideo/CoreVideo.h>
#import <ImageIO/ImageIO.h>
#include <dispatch/dispatch.h>

#include <algorithm>
#include <cmath>
#include <limits>
#include <map>
#include <numbers>
#include <set>
#include <tuple>
#include <utility>
#include <vector>

#include "base/apple/bridging.h"
#include "base/apple/foundation_util.h"
#include "base/apple/scoped_cftyperef.h"
#include "base/containers/span.h"
#include "base/compiler_specific.h"
#include "base/files/file_util.h"
#include "base/functional/bind.h"
#include "base/logging.h"
#include "base/strings/sys_string_conversions.h"
#include "base/system/sys_info.h"
#include "base/threading/scoped_blocking_call.h"
#include "crescent/page_recording_mix.h"
#include "crescent/page_recording_policy.h"
#include "skia/ext/skia_utils_mac.h"
#include "third_party/skia/include/core/SkColor.h"
#include "third_party/skia/include/utils/mac/SkCGUtils.h"

namespace crescent {
namespace {

using base::apple::ScopedCFTypeRef;

constexpr int kGridStep = 8;
// What the comparison of pictures may hold in memory. Past it, a zoom knows only what was pressed.
constexpr size_t kGridBytes = size_t{96} << 20;
// The sizes of a finished video. A film is shown a little larger than it is when there is room.
constexpr double kPlainWidest = 1600;
constexpr double kPlainLargest = 1.5;
constexpr double kStageWidth = 1920, kStageHeight = 1080;
// What the zoom may ask of things that are drawn once.
constexpr double kStageScale = 1.7;
constexpr base::TimeDelta kEncoderLongest = base::Seconds(30);
constexpr double kRingShows = 0.45;
constexpr size_t kListLargest = 64 << 20;

struct Colour {
  double r, g, b, a = 1;
};
constexpr Colour Hex(uint32_t rgb, double a = 1) {
  return {((rgb >> 16) & 255) / 255.0, ((rgb >> 8) & 255) / 255.0, (rgb & 255) / 255.0, a};
}

ScopedCFTypeRef<CGColorSpaceRef> Srgb() { return ScopedCFTypeRef<CGColorSpaceRef>(CGColorSpaceCreateWithName(kCGColorSpaceSRGB)); }

ScopedCFTypeRef<CGColorRef> ColourRef(const Colour& c) {
  const CGFloat parts[] = {c.r, c.g, c.b, c.a};
  return ScopedCFTypeRef<CGColorRef>(CGColorCreate(Srgb().get(), parts));
}

ScopedCFTypeRef<CGContextRef> Canvas(int width, int height) {
  return ScopedCFTypeRef<CGContextRef>(CGBitmapContextCreate(nullptr, width, height, 8, 0, Srgb().get(), static_cast<uint32_t>(kCGImageAlphaPremultipliedLast)));
}

CIImage* Picture(CGContextRef canvas) {
  ScopedCFTypeRef<CGImageRef> image(CGBitmapContextCreateImage(canvas));
  return [CIImage imageWithCGImage:image.get()];
}

void Shade(CGContextRef canvas, CGPoint from, CGPoint to, const std::vector<std::pair<double, Colour>>& stops) {
  std::vector<CGFloat> parts, places;
  for (const auto& [place, c] : stops) {
    places.push_back(place);
    parts.insert(parts.end(), {c.r, c.g, c.b, c.a});
  }
  ScopedCFTypeRef<CGGradientRef> shade(CGGradientCreateWithColorComponents(Srgb().get(), parts.data(), places.data(), places.size()));
  CGContextDrawLinearGradient(canvas, shade.get(), from, to, kCGGradientDrawsBeforeStartLocation | kCGGradientDrawsAfterEndLocation);
}

void Glow(CGContextRef canvas, CGPoint at, double radius, const Colour& c) {
  const CGFloat parts[] = {c.r, c.g, c.b, c.a, c.r, c.g, c.b, c.a * 0.35, c.r, c.g, c.b, 0}, places[] = {0, 0.4, 1};
  ScopedCFTypeRef<CGGradientRef> shade(CGGradientCreateWithColorComponents(Srgb().get(), parts, places, 3));
  CGContextDrawRadialGradient(canvas, shade.get(), at, 0, at, radius, 0);
}

// A line of hills, made of a few waves, filled down to the ground.
struct Hills {
  double height, rough, turn;  // parts of the picture's height; where the waves begin
  Colour top, foot;
};
void Draw(CGContextRef canvas, double w, double h, const Hills& hills) {
  ScopedCFTypeRef<CGMutablePathRef> line(CGPathCreateMutable());
  CGPathMoveToPoint(line.get(), nullptr, 0, 0);
  for (double x = 0; x <= w + 2; x += 2) {
    const double u = x / w * 2 * std::numbers::pi;
    const double wave = std::sin(u * 0.8 + hills.turn) * 0.55 + std::sin(u * 1.9 + hills.turn * 2.3) * 0.27 + std::sin(u * 4.3 + hills.turn * 1.1) * 0.1 + std::sin(u * 9.1 + hills.turn * 3.7) * 0.03;
    CGPathAddLineToPoint(line.get(), nullptr, x, h * (hills.height + hills.rough * wave));
  }
  CGPathAddLineToPoint(line.get(), nullptr, w + 2, 0);
  CGPathCloseSubpath(line.get());
  CGContextSaveGState(canvas);
  CGContextAddPath(canvas, line.get());
  CGContextClip(canvas);
  Shade(canvas, CGPointMake(0, h * (hills.height + hills.rough)), CGPointMake(0, h * std::max(0.0, hills.height - 0.3)), {{0, hills.top}, {1, hills.foot}});
  CGContextRestoreGState(canvas);
}

void DrawBackground(CGContextRef canvas, RecordingBackground background, double w, double h) {
  const CGPoint top = CGPointMake(w * 0.45, h), foot = CGPointMake(w * 0.55, 0);
  switch (background) {
    case RecordingBackground::kNone:
    case RecordingBackground::kDesktop:
    case RecordingBackground::kPicture: return;  // DrawPicture()
    case RecordingBackground::kDawn:
      Shade(canvas, top, foot, {{0, Hex(0x7FB2E5)}, {0.38, Hex(0xBCD7F0)}, {0.62, Hex(0xFBE3D2)}, {1, Hex(0xF6C9B8)}});
      Glow(canvas, CGPointMake(w * 0.72, h * 0.5), h * 0.75, Hex(0xFFF3DC, 0.85));
      Draw(canvas, w, h, {0.44, 0.10, 0.6, Hex(0xB9C6E3), Hex(0xE6D8E2)});
      Draw(canvas, w, h, {0.33, 0.09, 2.4, Hex(0x8EA6D2), Hex(0xC3C8E0)});
      Draw(canvas, w, h, {0.22, 0.08, 4.1, Hex(0x5F80BB), Hex(0x93A6D1)});
      Draw(canvas, w, h, {0.10, 0.07, 5.6, Hex(0x3C5D9C), Hex(0x5C78B3)});
      return;
    case RecordingBackground::kDusk:
      Shade(canvas, top, foot, {{0, Hex(0x2A2366)}, {0.34, Hex(0x6B3FA0)}, {0.6, Hex(0xE0729A)}, {0.78, Hex(0xFFB48A)}, {1, Hex(0xFFD3A5)}});
      Glow(canvas, CGPointMake(w * 0.3, h * 0.42), h * 0.7, Hex(0xFFD9A8, 0.8));
      Draw(canvas, w, h, {0.42, 0.10, 1.2, Hex(0xB45C9C), Hex(0xE88FA0)});
      Draw(canvas, w, h, {0.31, 0.09, 3.3, Hex(0x7D4396), Hex(0xB0609D)});
      Draw(canvas, w, h, {0.20, 0.08, 5.2, Hex(0x4E2F80), Hex(0x7A4292)});
      Draw(canvas, w, h, {0.09, 0.07, 0.3, Hex(0x2B1F5C), Hex(0x452B74)});
      return;
    case RecordingBackground::kNight:
      Shade(canvas, top, foot, {{0, Hex(0x070B1E)}, {0.5, Hex(0x131B45)}, {1, Hex(0x2B2F6B)}});
      Glow(canvas, CGPointMake(w * 0.2, h * 0.72), h * 0.8, Hex(0x1FA39A, 0.34));
      Glow(canvas, CGPointMake(w * 0.62, h * 0.8), h * 0.85, Hex(0x6A5CF0, 0.38));
      Glow(canvas, CGPointMake(w * 0.92, h * 0.55), h * 0.6, Hex(0xC05BD0, 0.22));
      Draw(canvas, w, h, {0.34, 0.10, 2.0, Hex(0x1D2557), Hex(0x2A3272)});
      Draw(canvas, w, h, {0.22, 0.09, 4.4, Hex(0x141B42), Hex(0x1E2658)});
      Draw(canvas, w, h, {0.10, 0.07, 0.9, Hex(0x0A0F2A), Hex(0x131A40)});
      return;
    case RecordingBackground::kPaper:
      Shade(canvas, top, foot, {{0, Hex(0xF7F7FA)}, {1, Hex(0xDFE2EA)}});
      Glow(canvas, CGPointMake(w * 0.3, h * 0.85), h, Hex(0xFFFFFF, 0.9));
      return;
  }
}

// Which picture of a file is shown now: Apple's own hold one for light and one for dark, and say which is which. 0 for all others.
size_t PictureFor(CGImageSourceRef source, bool dark) {
  ScopedCFTypeRef<CGImageMetadataRef> says(CGImageSourceCopyMetadataAtIndex(source, 0, nullptr));
  if (!says) return 0;
  // "apr": the two. "solr" and "h24": by the sun or the clock, with the two among them as "ap".
  for (NSString* kind in @[ @"apple_desktop:apr", @"apple_desktop:solr", @"apple_desktop:h24" ]) {
    ScopedCFTypeRef<CFStringRef> text(CGImageMetadataCopyStringValueWithPath(says.get(), nullptr, base::apple::NSToCFPtrCast(kind)));
    if (!text) continue;
    NSData* const data = [[NSData alloc] initWithBase64EncodedString:base::apple::CFToNSPtrCast(text.get()) options:0];
    NSDictionary* const all = data ? base::apple::ObjCCast<NSDictionary>([NSPropertyListSerialization propertyListWithData:data options:NSPropertyListImmutable format:nil error:nil]) : nil;
    NSDictionary* const two = base::apple::ObjCCast<NSDictionary>(all[@"ap"]) ?: all;
    NSNumber* const which = base::apple::ObjCCast<NSNumber>(two[dark ? @"d" : @"l"]);
    if (which && which.unsignedIntegerValue < CGImageSourceGetCount(source)) return which.unsignedIntegerValue;
  }
  return 0;
}

// A picture, or the first one of a film. Nothing when it cannot be read.
ScopedCFTypeRef<CGImageRef> ReadPicture(const base::FilePath& file, bool dark) {
  // As many points as the stage has when it is closest, in any shape that is no strip.
  constexpr int kLongest = 6000;
  if (file.empty()) return ScopedCFTypeRef<CGImageRef>();
  NSURL* const url = base::apple::FilePathToNSURL(file);
  if (file.MatchesExtension(".mov") || file.MatchesExtension(".mp4")) {
    AVAssetImageGenerator* const pictures = [AVAssetImageGenerator assetImageGeneratorWithAsset:[AVURLAsset URLAssetWithURL:url options:nil]];
    pictures.appliesPreferredTrackTransform = YES;
    __block ScopedCFTypeRef<CGImageRef> first;
    dispatch_semaphore_t done = dispatch_semaphore_create(0);
    [pictures generateCGImageAsynchronouslyForTime:kCMTimeZero
                                 completionHandler:^(CGImageRef image, CMTime, NSError*) {
                                   first.reset(image, base::scoped_policy::RETAIN);
                                   dispatch_semaphore_signal(done);
                                 }];
    dispatch_semaphore_wait(done, DISPATCH_TIME_FOREVER);
    return first;
  }
  ScopedCFTypeRef<CGImageSourceRef> source(CGImageSourceCreateWithURL(base::apple::NSToCFPtrCast(url), nullptr));
  if (!source) return ScopedCFTypeRef<CGImageRef>();
  return ScopedCFTypeRef<CGImageRef>(CGImageSourceCreateThumbnailAtIndex(source.get(), PictureFor(source.get(), dark), base::apple::NSToCFPtrCast(@{
                                                                           (__bridge id)kCGImageSourceCreateThumbnailFromImageAlways : @YES,
                                                                           (__bridge id)kCGImageSourceCreateThumbnailWithTransform : @YES,
                                                                           (__bridge id)kCGImageSourceThumbnailMaxPixelSize : @(kLongest),
                                                                         })));
}

// It fills the stage, as on a desktop, and what is too much is cut off at both sides.
bool DrawPicture(CGContextRef canvas, CGImageRef picture, double w, double h) {
  if (!picture) return false;
  const double pw = CGImageGetWidth(picture), ph = CGImageGetHeight(picture);
  if (pw < 1 || ph < 1) return false;
  const double larger = std::max(w / pw, h / ph);
  // Under one that can be seen through.
  CGContextSetFillColorWithColor(canvas, ColourRef(Hex(0x2B2E3A)).get());
  CGContextFillRect(canvas, CGRectMake(0, 0, w, h));
  CGContextSetInterpolationQuality(canvas, kCGInterpolationHigh);
  CGContextDrawImage(canvas, CGRectMake((w - pw * larger) / 2, (h - ph * larger) / 2, pw * larger, ph * larger), picture);
  return true;
}

double Brightness(const Colour& c) { return 0.299 * c.r + 0.587 * c.g + 0.114 * c.b; }

// One line of text, as wide as it is. Nothing when it cannot be drawn.
struct Line {
  ScopedCFTypeRef<CTLineRef> line;
  double width = 0, up = 0, down = 0;
};
Line TextLine(const std::string& text, double size, bool strong, const Colour& c, double widest) {
  ScopedCFTypeRef<CTFontRef> font(CTFontCreateUIFontForLanguage(strong ? kCTFontUIFontEmphasizedSystem : kCTFontUIFontSystem, size, nullptr));
  ScopedCFTypeRef<CGColorRef> colour = ColourRef(c);
  // One line, whatever was given.
  NSString* shown = [[base::SysUTF8ToNSString(text) componentsSeparatedByCharactersInSet:NSCharacterSet.newlineCharacterSet] componentsJoinedByString:@" "];
  NSAttributedString* written = [[NSAttributedString alloc]
      initWithString:shown ?: @""
          attributes:@{(__bridge id)kCTFontAttributeName : (__bridge id)font.get(), (__bridge id)kCTForegroundColorAttributeName : (__bridge id)colour.get()}];
  Line made;
  made.line.reset(CTLineCreateWithAttributedString(base::apple::NSToCFPtrCast(written)));
  CGFloat up = 0, down = 0, leading = 0;
  made.width = CTLineGetTypographicBounds(made.line.get(), &up, &down, &leading);
  if (made.width > widest) {
    NSAttributedString* dots = [[NSAttributedString alloc]
        initWithString:@"…"
            attributes:@{(__bridge id)kCTFontAttributeName : (__bridge id)font.get(), (__bridge id)kCTForegroundColorAttributeName : (__bridge id)colour.get()}];
    ScopedCFTypeRef<CTLineRef> end(CTLineCreateWithAttributedString(base::apple::NSToCFPtrCast(dots)));
    ScopedCFTypeRef<CTLineRef> cut(CTLineCreateTruncatedLine(made.line.get(), widest, kCTLineTruncationEnd, end.get()));
    if (cut) made.line = std::move(cut);
    made.width = CTLineGetTypographicBounds(made.line.get(), &up, &down, &leading);
  }
  made.up = up;
  made.down = down;
  return made;
}

void RoundedBox(CGContextRef canvas, const CGRect& box, double radius) {
  ScopedCFTypeRef<CGPathRef> path(CGPathCreateWithRoundedRect(box, std::min(radius, CGRectGetWidth(box) / 2), std::min(radius, CGRectGetHeight(box) / 2), nullptr));
  CGContextAddPath(canvas, path.get());
}

CIImage* Arrow(double scale) {
  ScopedCFTypeRef<CGContextRef> canvas = Canvas(static_cast<int>(std::ceil(34 * scale)), static_cast<int>(std::ceil(34 * scale)));
  CGContextScaleCTM(canvas.get(), scale, scale);
  const CGPoint corners[] = {{4, 30}, {4, 9}, {9, 13.6}, {12.4, 6}, {16, 7.6}, {12.7, 15}, {19.4, 15}};
  CGContextSetShadowWithColor(canvas.get(), CGSizeMake(0, -1.5 * scale), 3 * scale, ColourRef({0, 0, 0, 0.35}).get());
  CGContextAddLines(canvas.get(), corners, std::size(corners));
  CGContextClosePath(canvas.get());
  CGContextSetFillColorWithColor(canvas.get(), ColourRef({0.07, 0.07, 0.07}).get());
  CGContextSetStrokeColorWithColor(canvas.get(), ColourRef({1, 1, 1}).get());
  CGContextSetLineWidth(canvas.get(), 1.6);
  CGContextSetLineJoin(canvas.get(), kCGLineJoinRound);
  CGContextDrawPath(canvas.get(), kCGPathFillStroke);
  return Picture(canvas.get());
}

CIImage* Ring(double radius, double strength) {
  const int side = static_cast<int>(std::ceil(radius * 2 + 8));
  ScopedCFTypeRef<CGContextRef> canvas = Canvas(side, side);
  const CGRect circle = CGRectMake(4, 4, radius * 2, radius * 2);
  CGContextSetFillColorWithColor(canvas.get(), ColourRef({0.9, 0.25, 0.1, 0.22 * strength}).get());
  CGContextFillEllipseInRect(canvas.get(), circle);
  CGContextSetStrokeColorWithColor(canvas.get(), ColourRef({0.9, 0.25, 0.1, strength}).get());
  CGContextSetLineWidth(canvas.get(), 3);
  CGContextStrokeEllipseInRect(canvas.get(), circle);
  return Picture(canvas.get());
}

CIImage* CaptionPicture(const std::string& text, double width) {
  const double size = width * 0.0205;
  const Line line = TextLine(text, size, /*strong=*/true, {1, 1, 1}, width * 0.86);
  const int w = static_cast<int>(line.width + size * 1.8), h = static_cast<int>(size * 2.1);
  ScopedCFTypeRef<CGContextRef> canvas = Canvas(w, h);
  RoundedBox(canvas.get(), CGRectMake(0, 0, w, h), h * 0.32);
  CGContextSetFillColorWithColor(canvas.get(), ColourRef({0.07, 0.08, 0.11}).get());
  CGContextFillPath(canvas.get());
  CGContextSetTextPosition(canvas.get(), size * 0.9, (h - line.up - line.down) / 2 + line.down);
  CTLineDraw(line.line.get(), canvas.get());
  return Picture(canvas.get());
}

CIImage* Faded(CIImage* picture, double strength) {
  if (strength >= 1) return picture;
  CIVector* const r = [CIVector vectorWithX:strength Y:0 Z:0 W:0];
  CIVector* const g = [CIVector vectorWithX:0 Y:strength Z:0 W:0];
  CIVector* const b = [CIVector vectorWithX:0 Y:0 Z:strength W:0];
  CIVector* const a = [CIVector vectorWithX:0 Y:0 Z:0 W:strength];
  return [picture imageByApplyingFilter:@"CIColorMatrix" withInputParameters:@{@"inputRVector" : r, @"inputGVector" : g, @"inputBVector" : b, @"inputAVector" : a}];
}

CIImage* Moved(CIImage* picture, double x, double y) { return [picture imageByApplyingTransform:CGAffineTransformMakeTranslation(x, y)]; }

// Where the film is in the finished picture, and what is around it. y goes up here, as in everything Apple draws.
struct Stage {
  double width = 0, height = 0;
  CGRect film = CGRectZero;
  CGRect window = CGRectZero;  // the film and its title bar; empty when the film fills the picture
  CIImage* __strong under = nil;  // in `width` by `height`
  CIImage* __strong mask = nil;   // white where the film is
  RecordingBackground drawn = RecordingBackground::kNone;
};

constexpr double kCorner = 13;  // of the window

// What the look leaves free around the window, above and below it. At its sides it is a little more.
double RoomOf(RecordingMargin margin) {
  switch (margin) {
    case RecordingMargin::kNarrow: return 26;
    case RecordingMargin::kMedium: return 64;
    case RecordingMargin::kWide: return 130;
  }
}

Stage LayOut(const RecordingLook& look, const gfx::Size& film) {
  Stage stage;
  const double w = film.width(), h = film.height();
  if (look.background == RecordingBackground::kNone) {
    const double larger = std::min(kPlainLargest, std::max(1.0, kPlainWidest / w));
    stage.width = std::floor(w * larger / 2) * 2;
    stage.height = std::floor(h * larger / 2) * 2;
    stage.film = CGRectMake(0, 0, stage.width, stage.height);
    return stage;
  }
  stage.width = kStageWidth;
  stage.height = kStageHeight;
  const double bar = look.bar ? 40 : 0, room = RoomOf(look.margin);
  const double larger = std::min({(stage.width - 2 * room - 40) / w, (stage.height - 2 * room - bar) / h, 2.0});
  const double fw = std::round(w * larger), fh = std::round(h * larger);
  // A little above the middle, where the shadow under it leaves it looking in the middle.
  stage.film = CGRectMake(std::round((stage.width - fw) / 2), std::round((stage.height - fh - bar) / 2) + 6, fw, fh);
  stage.window = CGRectMake(stage.film.origin.x, stage.film.origin.y, fw, fh + bar);
  return stage;
}

// The background alone, as large as `w` by `h`. Returns what was drawn.
RecordingBackground DrawBehind(CGContextRef c, const RecordingLook& look, double w, double h) {
  RecordingBackground drawn = look.background;
  if (drawn == RecordingBackground::kDesktop || drawn == RecordingBackground::kPicture) {
    const base::FilePath file = drawn == RecordingBackground::kPicture ? look.picture : FindDesktopPicture(look.desktop, DesktopPictureFolder());
    if (!DrawPicture(c, ReadPicture(file, look.desktop.dark).get(), w, h)) drawn = RecordingBackground::kDusk;
  }
  DrawBackground(c, drawn, w, h);
  return drawn;
}

// Everything but the film, on a canvas that has `scale` points for each of the stage's.
void DrawUnder(CGContextRef c, const RecordingLook& look, double scale, bool light, Stage& stage) {
  stage.drawn = DrawBehind(c, look, stage.width, stage.height);
  const Colour plate = light ? Hex(0xF3F3F6) : Hex(0x1F2027);
  const double dark = look.background == RecordingBackground::kPaper ? 0.26 : 0.46;
  for (const auto& [drop, blur, strength] : {std::tuple{26.0, 60.0, dark}, std::tuple{5.0, 12.0, dark * 0.5}}) {
    CGContextSaveGState(c);
    CGContextSetShadowWithColor(c, CGSizeMake(0, -drop * scale), blur * scale, ColourRef({0, 0, 0, strength}).get());
    RoundedBox(c, stage.window, kCorner);
    CGContextSetFillColorWithColor(c, ColourRef(plate).get());
    CGContextFillPath(c);
    CGContextRestoreGState(c);
  }
  if (look.bar) {
    const double y = (CGRectGetMaxY(stage.film) + CGRectGetMaxY(stage.window)) / 2, width = CGRectGetWidth(stage.window);
    int i = 0;
    for (uint32_t light_of : {0xFF5F57, 0xFEBC2E, 0x28C840}) {
      CGContextSetFillColorWithColor(c, ColourRef(Hex(light_of)).get());
      CGContextFillEllipseInRect(c, CGRectMake(stage.window.origin.x + 16 + 21 * i++, y - 6.5, 13, 13));
    }
    if (!look.title.empty()) {
      const Line line = TextLine(look.title, 14, /*strong=*/false, light ? Hex(0x4B4D58) : Hex(0xB9BBC8), width - 220);
      CGContextSetTextPosition(c, stage.window.origin.x + (width - line.width) / 2, y - (line.up - line.down) / 2);
      CTLineDraw(line.line.get(), c);
    }
  }
  // A thin edge, so that a window as dark or as light as what is behind it has an end.
  CGContextSetStrokeColorWithColor(c, ColourRef(light ? Colour{0, 0, 0, 0.14} : Colour{1, 1, 1, 0.16}).get());
  CGContextSetLineWidth(c, 1);
  RoundedBox(c, CGRectInset(stage.window, -0.5, -0.5), kCorner + 0.5);
  CGContextStrokePath(c);
}

// Only inside the film, whose corners are the window's.
void ClipToFilm(CGContextRef c, const Stage& stage) {
  CGContextClipToRect(c, stage.film);
  if (CGRectIsEmpty(stage.window)) return;
  RoundedBox(c, stage.window, kCorner);
  CGContextClip(c);
}

Stage SetStage(const RecordingLook& look, const gfx::Size& film, const Colour& top_of_film) {
  Stage stage = LayOut(look, film);
  if (look.background == RecordingBackground::kNone) return stage;
  const int sw = static_cast<int>(stage.width * kStageScale), sh = static_cast<int>(stage.height * kStageScale);
  ScopedCFTypeRef<CGContextRef> canvas = Canvas(sw, sh);
  CGContextScaleCTM(canvas.get(), kStageScale, kStageScale);
  DrawUnder(canvas.get(), look, kStageScale, Brightness(top_of_film) > 0.5, stage);
  const CGAffineTransform smaller = CGAffineTransformMakeScale(1 / kStageScale, 1 / kStageScale);
  stage.under = [Picture(canvas.get()) imageByApplyingTransform:smaller];

  const CGRect whole = CGRectMake(0, 0, stage.width, stage.height);
  ScopedCFTypeRef<CGContextRef> hole = Canvas(sw, sh);
  CGContextScaleCTM(hole.get(), kStageScale, kStageScale);
  CGContextSetFillColorWithColor(hole.get(), ColourRef({0, 0, 0}).get());
  CGContextFillRect(hole.get(), whole);
  ClipToFilm(hole.get(), stage);
  CGContextSetFillColorWithColor(hole.get(), ColourRef({1, 1, 1}).get());
  CGContextFillRect(hole.get(), whole);
  stage.mask = [Picture(hole.get()) imageByApplyingTransform:smaller];
  return stage;
}

AVAssetTrack* TrackOf(AVURLAsset* asset, AVMediaType kind) {
  __block AVAssetTrack* track = nil;
  dispatch_semaphore_t loaded = dispatch_semaphore_create(0);
  [asset loadTracksWithMediaType:kind
               completionHandler:^(NSArray<AVAssetTrack*>* tracks, NSError* error) {
                 track = tracks.firstObject;
                 dispatch_semaphore_signal(loaded);
               }];
  if (dispatch_semaphore_wait(loaded, dispatch_time(DISPATCH_TIME_NOW, 20 * int64_t{NSEC_PER_SEC})) != 0) return nil;
  return track;
}

// Goes through the pictures of a film from first to last.
class Pictures {
 public:
  Pictures(AVAsset* asset, AVAssetTrack* track, bool decoded) {
    reader_ = [AVAssetReader assetReaderWithAsset:asset error:nil];
    output_ = [AVAssetReaderTrackOutput assetReaderTrackOutputWithTrack:track outputSettings:decoded ? @{(id)kCVPixelBufferPixelFormatTypeKey : @(kCVPixelFormatType_32BGRA)} : nil];
    output_.alwaysCopiesSampleData = NO;
    if (!reader_ || ![reader_ canAddOutput:output_]) return;
    [reader_ addOutput:output_];
    good_ = [reader_ startReading];
  }
  ~Pictures() { [reader_ cancelReading]; }

  bool good() const { return good_; }
  // Null at the end.
  ScopedCFTypeRef<CMSampleBufferRef> Next() {
    while (good_) {
      ScopedCFTypeRef<CMSampleBufferRef> next([output_ copyNextSampleBuffer]);
      if (!next || CMSampleBufferGetNumSamples(next.get()) > 0) return next;
    }
    return ScopedCFTypeRef<CMSampleBufferRef>();
  }
  bool Broke() const { return reader_.status == AVAssetReaderStatusFailed; }

 private:
  AVAssetReader* __strong reader_;
  AVAssetReaderTrackOutput* __strong output_;
  bool good_ = false;
};

// The film's pictures, coarse, at the moments the edit asks about.
class Comparison {
 public:
  Comparison(const std::vector<double>& times, const gfx::Size& size, const std::vector<double>& moments) : times_(times), columns_(size.width() / StepFor(size, moments.size())), rows_(size.height() / StepFor(size, moments.size())), step_(StepFor(size, moments.size())) {
    for (double moment : moments) {
      if (wanted_.size() * columns_ * rows_ >= kGridBytes) break;
      if (const int at = PictureAt(moment); at >= 0) wanted_.insert(at);
    }
  }
  int last() const { return wanted_.empty() ? -1 : *wanted_.rbegin(); }
  void Look(int number, CVPixelBufferRef picture) {
    if (!wanted_.contains(number)) return;
    CVPixelBufferLockBaseAddress(picture, kCVPixelBufferLock_ReadOnly);
    const size_t row = CVPixelBufferGetBytesPerRow(picture), rows = CVPixelBufferGetHeight(picture), width = CVPixelBufferGetWidth(picture);
    // SAFETY: the buffer is locked, and has `rows` rows of `row` bytes.
    UNSAFE_BUFFERS(base::span<const uint8_t> bytes(static_cast<const uint8_t*>(CVPixelBufferGetBaseAddress(picture)), row * rows));
    std::vector<uint8_t>& grid = grids_[number];
    grid.resize(size_t{1} * columns_ * rows_);
    for (int y = 0; y < rows_; ++y) {
      for (int x = 0; x < columns_; ++x) {
        const size_t px = size_t{1} * x * step_, py = size_t{1} * y * step_;
        if (px < width && py < rows) grid[size_t{1} * y * columns_ + x] = bytes[py * row + px * 4 + 1];
      }
    }
    CVPixelBufferUnlockBaseAddress(picture, kCVPixelBufferLock_ReadOnly);
  }
  gfx::RectF Changed(double before, double after) const {
    const int a = PictureAt(before), b = PictureAt(after);
    auto one = grids_.find(a), two = grids_.find(b);
    if (b <= a || one == grids_.end() || two == grids_.end()) return gfx::RectF();
    int left = columns_, top = rows_, right = -1, bottom = -1;
    for (int y = 0; y < rows_; ++y) {
      for (int x = 0; x < columns_; ++x) {
        const size_t at = size_t{1} * y * columns_ + x;
        if (std::abs(int{one->second[at]} - int{two->second[at]}) <= 24) continue;
        left = std::min(left, x);
        right = std::max(right, x);
        top = std::min(top, y);
        bottom = std::max(bottom, y);
      }
    }
    if (right < 0) return gfx::RectF();
    return gfx::RectF(left * step_, top * step_, (right - left + 1) * step_, (bottom - top + 1) * step_);
  }

 private:
  // Coarser for a film in which much is done, so that all of it is compared and not only its beginning.
  static int StepFor(const gfx::Size& size, size_t moments) {
    int step = kGridStep;
    while (step < 64 && moments * (size.width() / step) * (size.height() / step) > kGridBytes) step *= 2;
    return step;
  }
  int PictureAt(double t) const { return static_cast<int>(std::ranges::upper_bound(times_, t) - times_.begin()) - 1; }

  const std::vector<double> times_;
  const int columns_, rows_, step_;
  std::set<int> wanted_;
  std::map<int, std::vector<uint8_t>> grids_;
};

// The film's sound, laid along the video: where the film is held or something was left out there is none, or it jumps with the picture.
class Sound {
 public:
  Sound(const base::FilePath& file, const std::vector<RecordingEdit::Stretch>& stretches, double length) {
    if (file.empty() || !base::PathExists(file)) return;
    AVURLAsset* asset = [AVURLAsset URLAssetWithURL:base::apple::FilePathToNSURL(file) options:@{AVURLAssetPreferPreciseDurationAndTimingKey : @YES}];
    AVAssetTrack* track = TrackOf(asset, AVMediaTypeAudio);
    if (!track) return;
    const double has = CMTimeGetSeconds(CMTimeRangeGetEnd(track.timeRange));
    AVMutableComposition* laid = [AVMutableComposition composition];
    AVMutableCompositionTrack* along = [laid addMutableTrackWithMediaType:AVMediaTypeAudio preferredTrackID:kCMPersistentTrackID_Invalid];
    bool any = false;
    for (const RecordingEdit::Stretch& one : stretches) {
      const double lasts = std::min({one.length, has - one.from, length - one.out});
      if (lasts <= 0) continue;
      const CMTime at = Time(one.out), end = CMTimeRangeGetEnd(along.timeRange);
      if (CMTIME_IS_NUMERIC(end) && CMTimeCompare(end, at) < 0) [along insertEmptyTimeRange:CMTimeRangeFromTimeToTime(end, at)];
      NSError* error = nil;
      if (![along insertTimeRange:CMTimeRangeMake(Time(one.from), Time(lasts)) ofTrack:track atTime:at error:&error]) {
        LOG(ERROR) << "Page recording: the sound is left out: " << base::SysNSStringToUTF8(error.description);
        return;
      }
      any = true;
    }
    if (!any) return;
    AVAssetReader* reader = [AVAssetReader assetReaderWithAsset:laid error:nil];
    AVAssetReaderAudioMixOutput* output = [AVAssetReaderAudioMixOutput assetReaderAudioMixOutputWithAudioTracks:@[ along ]
                                                                                                  audioSettings:@{
                                                                                                    AVFormatIDKey : @(kAudioFormatLinearPCM),
                                                                                                    AVSampleRateKey : @(kRecordingSoundRate),
                                                                                                    AVNumberOfChannelsKey : @(kRecordingSoundChannels),
                                                                                                    AVLinearPCMBitDepthKey : @16,
                                                                                                    AVLinearPCMIsFloatKey : @NO,
                                                                                                    AVLinearPCMIsBigEndianKey : @NO,
                                                                                                    AVLinearPCMIsNonInterleaved : @NO,
                                                                                                  }];
    if (!reader || ![reader canAddOutput:output]) return;
    [reader addOutput:output];
    if (![reader startReading]) return;
    reader_ = reader;
    output_ = output;
    input_ = [AVAssetWriterInput assetWriterInputWithMediaType:AVMediaTypeAudio
                                                outputSettings:@{
                                                  AVFormatIDKey : @(kAudioFormatMPEG4AAC),
                                                  AVSampleRateKey : @(kRecordingSoundRate),
                                                  AVNumberOfChannelsKey : @(kRecordingSoundChannels),
                                                  AVEncoderBitRateKey : @160000,
                                                }];
  }
  Sound(const Sound&) = delete;
  Sound& operator=(const Sound&) = delete;
  ~Sound() { [reader_ cancelReading]; }

  // Null when there is none.
  AVAssetWriterInput* input() const { return input_; }

  // How many pieces the writer took. While that grows, the writer goes on.
  int64_t given() const { return given_; }

  // Gives the writer what sounds before `until`, as far as it takes it. False when there is no more.
  bool Give(double until) {
    while (input_ && !ended_) {
      @autoreleasepool {
        if (!next_) {
          next_.reset([output_ copyNextSampleBuffer]);
          if (!next_) {
            ended_ = true;
            [input_ markAsFinished];
            break;
          }
        }
        if (CMTimeGetSeconds(CMSampleBufferGetPresentationTimeStamp(next_.get())) > until || !input_.readyForMoreMediaData) return true;
        [input_ appendSampleBuffer:next_.get()];  // the writer says at the end what went wrong
        ++given_;
        next_.reset();
      }
    }
    return false;
  }

 private:
  static CMTime Time(double at) { return CMTimeMake(std::llround(at * kRecordingSoundRate), kRecordingSoundRate); }

  AVAssetReader* __strong reader_ = nil;
  AVAssetReaderAudioMixOutput* __strong output_ = nil;
  AVAssetWriterInput* __strong input_ = nil;
  ScopedCFTypeRef<CMSampleBufferRef> next_;
  int64_t given_ = 0;
  bool ended_ = false;
};
// The writer lays sound and pictures beside each other: it waits for the one that is behind.
constexpr double kSoundAhead = 1;
// The film is written in pieces of two seconds.
constexpr double kLastPiece = 2.5;

RecordingFinished Problem(std::string why, NSError* error = nil) {
  if (error) LOG(ERROR) << "Page recording: " << base::SysNSStringToUTF8(error.description);
  RecordingFinished none;
  none.problem = std::move(why);
  return none;
}

}  // namespace

std::optional<RecordingBackground> RecordingBackgroundFrom(std::string_view name) {
  for (RecordingBackground one : {RecordingBackground::kNone, RecordingBackground::kDawn, RecordingBackground::kDusk, RecordingBackground::kNight, RecordingBackground::kPaper, RecordingBackground::kDesktop, RecordingBackground::kPicture}) {
    if (RecordingBackgroundName(one) == name) return one;
  }
  return std::nullopt;
}

std::string_view RecordingBackgroundName(RecordingBackground background) {
  switch (background) {
    case RecordingBackground::kNone: return "none";
    case RecordingBackground::kDawn: return "dawn";
    case RecordingBackground::kDusk: return "dusk";
    case RecordingBackground::kNight: return "night";
    case RecordingBackground::kPaper: return "paper";
    case RecordingBackground::kDesktop: return "desktop";
    case RecordingBackground::kPicture: return "picture";
  }
}

std::optional<RecordingMargin> RecordingMarginFrom(std::string_view name) {
  for (RecordingMargin one : {RecordingMargin::kNarrow, RecordingMargin::kMedium, RecordingMargin::kWide}) {
    if (RecordingMarginName(one) == name) return one;
  }
  return std::nullopt;
}

std::string_view RecordingMarginName(RecordingMargin margin) {
  switch (margin) {
    case RecordingMargin::kNarrow: return "narrow";
    case RecordingMargin::kMedium: return "medium";
    case RecordingMargin::kWide: return "wide";
  }
}

// What is behind the film in the last preview. Reading a large picture and drawing the shadows takes far longer than laying the page over them.
struct RecordingPreview::Under {
  RecordingLook look;
  gfx::Size film;
  int width = 0;
  bool light = false;
  Stage stage;
  ScopedCFTypeRef<CGImageRef> picture;
};
RecordingPreview::RecordingPreview() = default;
RecordingPreview::~RecordingPreview() = default;

SkBitmap RecordingPreview::Draw(const RecordingLook& look, const SkBitmap& page, const gfx::Size& film, int width) {
  base::ScopedBlockingCall blocking(FROM_HERE, base::BlockingType::MAY_BLOCK);
  if (film.IsEmpty() || width < 1 || page.drawsNothing()) return SkBitmap();
  @autoreleasepool {
    double bright = 0;
    for (int x = 0; x < page.width(); ++x) {
      const SkColor c = page.getColor(x, 0);
      bright += Brightness({SkColorGetR(c) / 255.0, SkColorGetG(c) / 255.0, SkColorGetB(c) / 255.0});
    }
    const bool light = bright / page.width() > 0.5;
    Stage laid = LayOut(look, film);
    const double scale = width / laid.width;
    const int height = std::max(1, static_cast<int>(std::lround(laid.height * scale)));
    const CGRect whole = CGRectMake(0, 0, width, height);
    ScopedCFTypeRef<CGContextRef> canvas = Canvas(width, height);
    if (!canvas) return SkBitmap();
    if (look.background != RecordingBackground::kNone) {
      if (!under_ || under_->look != look || under_->film != film || under_->width != width || under_->light != light) {
        ScopedCFTypeRef<CGContextRef> behind = Canvas(width, height);
        CGContextScaleCTM(behind.get(), scale, scale);
        DrawUnder(behind.get(), look, scale, light, laid);
        under_ = std::make_unique<Under>(look, film, width, light, laid, ScopedCFTypeRef<CGImageRef>(CGBitmapContextCreateImage(behind.get())));
      }
      CGContextDrawImage(canvas.get(), whole, under_->picture.get());
    }
    ScopedCFTypeRef<CGColorSpaceRef> colours = Srgb();
    ScopedCFTypeRef<CGImageRef> shown(SkCreateCGImageRefWithColorspace(page, colours.get()));
    CGContextScaleCTM(canvas.get(), scale, scale);
    ClipToFilm(canvas.get(), laid);
    CGContextSetInterpolationQuality(canvas.get(), kCGInterpolationHigh);
    if (shown) CGContextDrawImage(canvas.get(), laid.film, shown.get());
    ScopedCFTypeRef<CGImageRef> made(CGBitmapContextCreateImage(canvas.get()));
    return made ? skia::CGImageToSkBitmap(made.get()) : SkBitmap();
  }
}

SkBitmap RecordingSwatch(const RecordingLook& look, const gfx::Size& size) {
  base::ScopedBlockingCall blocking(FROM_HERE, base::BlockingType::MAY_BLOCK);
  @autoreleasepool {
    ScopedCFTypeRef<CGContextRef> canvas = Canvas(size.width(), size.height());
    if (!canvas || look.background == RecordingBackground::kNone || DrawBehind(canvas.get(), look, size.width(), size.height()) != look.background) return SkBitmap();
    ScopedCFTypeRef<CGImageRef> made(CGBitmapContextCreateImage(canvas.get()));
    return made ? skia::CGImageToSkBitmap(made.get()) : SkBitmap();
  }
}

RecordingFinished FinishRecording(const RecordingFinishRequest& request, const base::RepeatingCallback<bool(double)>& go_on) {
  base::ScopedBlockingCall blocking(FROM_HERE, base::BlockingType::WILL_BLOCK);
  @autoreleasepool {
    std::string list;
    // Without it the film is only made larger. A part of it would show a cursor that stops.
    if (!base::ReadFileToStringWithMaxSize(request.list, &list, kListLargest)) {
      LOG(ERROR) << "Page recording: the list of what was done is not read";
      list.clear();
    }
    AVURLAsset* asset = [AVURLAsset URLAssetWithURL:base::apple::FilePathToNSURL(request.film) options:@{AVURLAssetPreferPreciseDurationAndTimingKey : @YES}];
    AVAssetTrack* track = TrackOf(asset, AVMediaTypeVideo);
    if (!track) return Problem("the film does not open");

    std::vector<double> times;
    double length = 0;
    {
      Pictures stored(asset, track, /*decoded=*/false);
      for (bool more = true; more;) {
        @autoreleasepool {
          ScopedCFTypeRef<CMSampleBufferRef> next = stored.Next();
          more = !!next;
          if (!more) break;
          times.push_back(CMTimeGetSeconds(CMSampleBufferGetPresentationTimeStamp(next.get())));
          const double lasts = CMTimeGetSeconds(CMSampleBufferGetDuration(next.get()));
          length = std::max(length, times.back() + (std::isfinite(lasts) ? lasts : 0));
        }
        if (times.size() % 500 == 0 && !go_on.Run(0)) return Problem("cancelled");
      }
    }
    if (times.empty()) return Problem("the film is empty");
    std::ranges::sort(times);
    // The last picture is said to last as long as the one before it, and a film's only one no time at all. The film knows where it ends, so a still end counts.
    if (const double ends = CMTimeGetSeconds(CMTimeRangeGetEnd(track.timeRange)); std::isfinite(ends) && ends > times.back()) length = ends;
    length = std::min(length, kRecordingFinishedLongest);

    std::optional<Pictures> first_look(std::in_place, asset, track, /*decoded=*/true);
    ScopedCFTypeRef<CMSampleBufferRef> sample = first_look->Next();
    CVPixelBufferRef first = sample ? CMSampleBufferGetImageBuffer(sample.get()) : nullptr;
    if (!first) return Problem("the film does not play");
    const gfx::Size film_size(static_cast<int>(CVPixelBufferGetWidth(first)), static_cast<int>(CVPixelBufferGetHeight(first)));
    Colour top;
    {
      CVPixelBufferLockBaseAddress(first, kCVPixelBufferLock_ReadOnly);
      // SAFETY: the buffer is locked; one row of it.
      UNSAFE_BUFFERS(base::span<const uint8_t> row(static_cast<const uint8_t*>(CVPixelBufferGetBaseAddress(first)), CVPixelBufferGetBytesPerRow(first)));
      double b = 0, g = 0, r = 0;
      for (int x = 0; x < film_size.width(); ++x) {
        b += row[x * 4];
        g += row[x * 4 + 1];
        r += row[x * 4 + 2];
      }
      const double all = 255.0 * film_size.width();
      top = {r / all, g / all, b / all};
      CVPixelBufferUnlockBaseAddress(first, kCVPixelBufferLock_ReadOnly);
    }

    RecordingEditOptions wanted = request.edit;
    // Cut with the picture, a song or a voice would jump.
    if (!wanted.cut_waits && !request.sound.empty() && base::PathExists(request.sound)) wanted.cut_waits = false;
    wanted.ends_wide = wanted.ends_wide || request.look.background != RecordingBackground::kNone;
    RecordingEdit edit(ReadRecordingEvents(list), gfx::SizeF(film_size), length, wanted);
    Comparison comparison(times, film_size, edit.MomentsToCompare());
    for (int number = 0; sample && number <= comparison.last(); ++number) {
      @autoreleasepool {
        if (CVPixelBufferRef picture = CMSampleBufferGetImageBuffer(sample.get())) comparison.Look(number, picture);
        sample = first_look->Next();
      }
      if (number % 100 == 0 && !go_on.Run(0.2 * number / times.size())) return Problem("cancelled");
    }
    sample.reset();
    first_look.reset();  // it holds pictures it decoded ahead
    edit.Plan(base::BindRepeating(&Comparison::Changed, base::Unretained(&comparison)));

    const Stage stage = SetStage(request.look, film_size, top);
    const int width = static_cast<int>(stage.width), height = static_cast<int>(stage.height);
    const double film_scale = CGRectGetWidth(stage.film) / film_size.width();
    const double big = std::max(1.0, film_size.width() / 1250.0) * film_scale;

    NSError* error = nil;
    // Written beside it and moved there when it is whole.
    const base::FilePath making = request.to.AddExtensionASCII("making.mp4");
    base::DeleteFile(making);
    AVAssetWriter* writer = [[AVAssetWriter alloc] initWithURL:base::apple::FilePathToNSURL(making) fileType:AVFileTypeMPEG4 error:&error];
    NSDictionary* settings = @{
      AVVideoCodecKey : AVVideoCodecTypeH264,
      AVVideoWidthKey : @(width),
      AVVideoHeightKey : @(height),
      AVVideoCompressionPropertiesKey : @{AVVideoProfileLevelKey : AVVideoProfileLevelH264HighAutoLevel, AVVideoQualityKey : @0.75, AVVideoMaxKeyFrameIntervalDurationKey : @4},
      AVVideoColorPropertiesKey : @{
        AVVideoColorPrimariesKey : AVVideoColorPrimaries_ITU_R_709_2,
        AVVideoTransferFunctionKey : AVVideoTransferFunction_ITU_R_709_2,
        AVVideoYCbCrMatrixKey : AVVideoYCbCrMatrix_ITU_R_709_2,
      },
    };
    if (!writer || ![writer canApplyOutputSettings:settings forMediaType:AVMediaTypeVideo]) return Problem("the video cannot be written", error);
    writer.shouldOptimizeForNetworkUse = YES;
    AVAssetWriterInput* input = [AVAssetWriterInput assetWriterInputWithMediaType:AVMediaTypeVideo outputSettings:settings];
    input.mediaTimeScale = 600;
    AVAssetWriterInputPixelBufferAdaptor* adaptor = [AVAssetWriterInputPixelBufferAdaptor
        assetWriterInputPixelBufferAdaptorWithAssetWriterInput:input
                                   sourcePixelBufferAttributes:@{
                                     (id)kCVPixelBufferPixelFormatTypeKey : @(kCVPixelFormatType_32BGRA),
                                     (id)kCVPixelBufferWidthKey : @(width),
                                     (id)kCVPixelBufferHeightKey : @(height),
                                     (id)kCVPixelBufferIOSurfacePropertiesKey : @{},
                                   }];
    [writer addInput:input];
    Sound sound(request.sound, edit.Stretches(), edit.pictures() / kRecordingFinishedRate);
    const bool sounds = sound.input() && [writer canAddInput:sound.input()];
    if (sounds) [writer addInput:sound.input()];
    if (![writer startWriting]) return Problem("the video cannot be written", writer.error);
    [writer startSessionAtSourceTime:kCMTimeZero];
    auto give_up = [&](RecordingFinished why) {
      [writer cancelWriting];
      base::DeleteFile(making);
      return why;
    };

    // Numbers in, the same numbers out, and both files say that they mean the same by them: converting there and back would change every colour of the page a little.
    CIContext* drawing = [CIContext contextWithOptions:@{kCIContextCacheIntermediates : @NO, kCIContextWorkingColorSpace : NSNull.null, kCIContextOutputColorSpace : NSNull.null}];
    CIImage* arrow = Arrow(1.5 * big);
    // One caption shows at a time. Its picture is made when it comes: there may be a thousand.
    size_t caption = 0;
    std::pair<size_t, CIImage*> caption_picture(0, nil);

    Pictures film(asset, track, /*decoded=*/true);
    int number = -1, shown = -1;
    bool broken = false;
    ScopedCFTypeRef<CMSampleBufferRef> now, next = film.Next();
    const CGRect whole = CGRectMake(0, 0, width, height);
    // What a picture is made of. The same as the last one: no new picture is needed.
    struct Made {
      int film = -1;
      gfx::RectF view;
      std::optional<gfx::PointF> cursor;
      std::optional<std::pair<size_t, double>> caption;
      bool moving = false;
      bool operator==(const Made&) const = default;
    };
    Made last;
    size_t ring = 0;
    for (int i = 0; i < edit.pictures(); ++i) {
      @autoreleasepool {
        const double at = i / kRecordingFinishedRate, in_film = edit.FilmTime(at);
        if (sounds) sound.Give(at + kSoundAhead);
        while (next && (!now || CMTimeGetSeconds(CMSampleBufferGetPresentationTimeStamp(next.get())) <= in_film + 1e-6)) {
          @autoreleasepool {
            now = std::move(next);
            shown = ++number;
            next = film.Next();
            // A film that was cut off may miss its last piece. One that stops playing before that is broken, and the video would stand still from there on.
            broken = !next && times.back() - times[static_cast<size_t>(number)] > kLastPiece;
          }
        }
        if (broken) return give_up(Problem("the film does not play"));
        CVPixelBufferRef picture = now ? CMSampleBufferGetImageBuffer(now.get()) : nullptr;
        // One that was cut off may not play to its end: what came last stays.
        if (!picture) return give_up(Problem("the film does not play"));

        Made made{shown, edit.View(i), edit.CursorAt(at), std::nullopt, false};
        const std::vector<RecordingEdit::Caption>& captions = edit.captions();
        while (caption < captions.size() && captions[caption].to <= at) ++caption;
        if (caption < captions.size() && at >= captions[caption].from) {
          made.caption.emplace(caption, std::clamp(std::min((at - captions[caption].from) / 0.2, (captions[caption].to - at) / 0.2), 0.0, 1.0));
        }
        const std::vector<RecordingEdit::Press>& presses = edit.presses();
        while (ring < presses.size() && at - presses[ring].at + 0.08 >= kRingShows) ++ring;
        const bool rings = ring < presses.size() && at - presses[ring].at + 0.08 >= 0;
        const std::optional<RecordingEdit::Carried> carried = edit.CarriedAt(at);
        made.moving = rings || carried;
        if (i > 0 && !made.moving && made == last) continue;
        last = made;

        CIImage* image = [CIImage imageWithCVPixelBuffer:picture options:@{kCIImageColorSpace : NSNull.null}];
        const double fh = film_size.height();
        if (carried) {
          const CGRect from = CGRectMake(carried->box.x(), fh - carried->box.bottom(), carried->box.width(), carried->box.height());
          image = [Moved(Faded([image imageByCroppingToRect:from], 0.9), carried->by.x(), -carried->by.y()) imageByCompositingOverImage:image];
        }
        image = [image imageByCroppingToRect:CGRectMake(0, 0, film_size.width(), fh)];
        // Into its place on the stage. The edge is stretched first, so that no seam shows under the mask.
        image = [[image imageByClampingToExtent] imageByApplyingTransform:CGAffineTransformMake(film_scale, 0, 0, CGRectGetHeight(stage.film) / fh, stage.film.origin.x, stage.film.origin.y)];
        if (stage.under) {
          image = [image imageByApplyingFilter:@"CIBlendWithMask" withInputParameters:@{kCIInputBackgroundImageKey : stage.under, kCIInputMaskImageKey : stage.mask}];
        }
        // The camera looks at the stage, not only at the film in it.
        const double zoom = film_size.width() / made.view.width();
        const double vw = width / zoom, vh = height / zoom;
        auto on_stage = [&](const gfx::PointF& p) { return CGPointMake(stage.film.origin.x + p.x() * film_scale, CGRectGetMaxY(stage.film) - p.y() * film_scale); };
        const CGPoint middle = on_stage(made.view.CenterPoint());
        // Close up, it stays within the film: a strip of background beside it would look like a mistake. Further out, it has the whole stage.
        const double close = RecordingEase(std::clamp((zoom - 1) / 0.35, 0.0, 1.0));
        auto within = [close](double at, double view, double all, double from, double to) {
          const double wide = std::clamp(at - view / 2, 0.0, std::max(0.0, all - view));
          const double near = to - from > view ? std::clamp(at - view / 2, from, to - view) : std::clamp((from + to - view) / 2, 0.0, std::max(0.0, all - view));
          return wide + (near - wide) * close;
        };
        const double vx = within(middle.x, vw, width, CGRectGetMinX(stage.film), CGRectGetMaxX(stage.film)), vy = within(middle.y, vh, height, CGRectGetMinY(stage.film), CGRectGetMaxY(stage.film));
        image = [image imageByApplyingTransform:CGAffineTransformMake(zoom, 0, 0, zoom, -vx * zoom, -vy * zoom)];
        auto on_screen = [&](const gfx::PointF& p) {
          const CGPoint on = on_stage(p);
          return CGPointMake((on.x - vx) * zoom, (on.y - vy) * zoom);
        };
        // A ring stays where the press was, also when the cursor is on its way again.
        for (size_t r = ring; rings && r < presses.size(); ++r) {
          const double since = at - presses[r].at + 0.08;
          if (since < 0) break;
          if (since >= kRingShows) continue;
          const CGPoint on = on_screen(presses[r].where);
          const double part = since / kRingShows, radius = (8 + 20 * RecordingEase(part)) * big;
          image = [Moved(Ring(radius, 1 - part), on.x - radius - 4, on.y - radius - 4) imageByCompositingOverImage:image];
        }
        if (made.cursor) {
          const CGPoint on = on_screen(*made.cursor);
          image = [Moved(arrow, on.x - 4 * 1.5 * big, on.y - 30 * 1.5 * big) imageByCompositingOverImage:image];
        }
        if (made.caption) {
          if (!caption_picture.second || caption_picture.first != made.caption->first) caption_picture = {made.caption->first, CaptionPicture(captions[made.caption->first].text, width)};
          CIImage* const words = caption_picture.second;
          image = [Moved(Faded(words, made.caption->second), std::round((width - CGRectGetWidth(words.extent)) / 2), std::round(height * 0.045)) imageByCompositingOverImage:image];
        }

        ScopedCFTypeRef<CVPixelBufferRef> drawn;
        if (!adaptor.pixelBufferPool || CVPixelBufferPoolCreatePixelBuffer(nullptr, adaptor.pixelBufferPool, drawn.InitializeInto()) != kCVReturnSuccess) return give_up(Problem("no room for a picture"));
        CVBufferSetAttachment(drawn.get(), kCVImageBufferColorPrimariesKey, kCVImageBufferColorPrimaries_ITU_R_709_2, kCVAttachmentMode_ShouldPropagate);
        CVBufferSetAttachment(drawn.get(), kCVImageBufferTransferFunctionKey, kCVImageBufferTransferFunction_ITU_R_709_2, kCVAttachmentMode_ShouldPropagate);
        CVBufferSetAttachment(drawn.get(), kCVImageBufferYCbCrMatrixKey, kCVImageBufferYCbCrMatrix_ITU_R_709_2, kCVAttachmentMode_ShouldPropagate);
        [drawing render:[image imageByCroppingToRect:whole] toCVPixelBuffer:drawn.get() bounds:whole colorSpace:nullptr];
        base::TimeTicks asked = base::TimeTicks::Now();
        while (!input.readyForMoreMediaData && writer.status == AVAssetWriterStatusWriting) {
          // As much as it takes: it may want more sound than is due before it goes on with pictures, and both would wait for ever.
          const int64_t given = sound.given();
          if (sounds) sound.Give(std::numeric_limits<double>::infinity());
          if (sound.given() > given) asked = base::TimeTicks::Now();
          [NSThread sleepForTimeInterval:0.0005];
          if (base::TimeTicks::Now() - asked > kEncoderLongest) return give_up(Problem("the encoder does not go on"));
        }
        if (![adaptor appendPixelBuffer:drawn.get() withPresentationTime:CMTimeMake(int64_t{i} * 10, 600)]) return give_up(Problem("the video cannot be written", writer.error));
      }
      if (i % 30 == 0 && !go_on.Run(0.2 + 0.8 * i / edit.pictures())) return give_up(Problem("cancelled"));
      // What else is written on this disk, a recording that runs too, needs some of it.
      if (const std::optional<int64_t> free = i % 120 == 0 ? base::SysInfo::AmountOfFreeDiskSpace(making.DirName()) : std::nullopt; free && *free < kRecordingDiskToGoOn) return give_up(Problem("disk_low"));
    }
    [input markAsFinished];
    base::TimeTicks last_taken = base::TimeTicks::Now();
    for (int64_t given = sound.given(); sounds && sound.Give(std::numeric_limits<double>::infinity()) && writer.status == AVAssetWriterStatusWriting; given = sound.given()) {
      if (sound.given() > given) last_taken = base::TimeTicks::Now();
      [NSThread sleepForTimeInterval:0.0005];
      if (base::TimeTicks::Now() - last_taken > kEncoderLongest) return give_up(Problem("the encoder does not go on"));
    }
    [writer endSessionAtSourceTime:CMTimeMake(int64_t{edit.pictures()} * 10, 600)];
    dispatch_semaphore_t closed = dispatch_semaphore_create(0);
    [writer finishWritingWithCompletionHandler:^{
      dispatch_semaphore_signal(closed);
    }];
    dispatch_semaphore_wait(closed, DISPATCH_TIME_FOREVER);
    if (writer.status != AVAssetWriterStatusCompleted) return give_up(Problem("the video cannot be written", writer.error));
    if (!go_on.Run(1)) {
      base::DeleteFile(making);
      return Problem("cancelled");
    }
    base::File::Error why;
    if (!base::ReplaceFile(making, request.to, &why)) {
      base::DeleteFile(making);
      return Problem("the video cannot be put in its place");
    }
    RecordingFinished done;
    done.length = base::Seconds(edit.pictures() / kRecordingFinishedRate);
    done.bytes = base::GetFileSize(request.to).value_or(0);
    done.size = gfx::Size(width, height);
    done.zooms = edit.zooms();
    done.presses = static_cast<int>(edit.presses().size());
    done.captions = static_cast<int>(edit.captions().size());
    done.sound = sounds;
    done.background = stage.drawn;
    return done;
  }
}

}  // namespace crescent
