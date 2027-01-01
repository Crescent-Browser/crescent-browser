// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/page_recording_film.h"

#import <AVFoundation/AVFoundation.h>
#import <CoreVideo/CoreVideo.h>
#include <dispatch/dispatch.h>

#include <algorithm>
#include <utility>

#include "base/apple/foundation_util.h"
#include "base/apple/scoped_cftyperef.h"
#include "base/files/file_util.h"
#include "base/functional/bind.h"
#include "base/functional/callback_helpers.h"
#include "base/logging.h"
#include "base/strings/sys_string_conversions.h"
#include "base/task/bind_post_task.h"
#include "base/threading/scoped_blocking_call.h"
#include "ui/gfx/gpu_memory_buffer_handle.h"

// Runs a block when the picture it hangs on is let go: the encoder is done with the surface, so the capturer may draw into it again.
@interface CrescentPictureRelease : NSObject
@property(nonatomic, copy) void (^whenGone)(void);
@end
@implementation CrescentPictureRelease
@synthesize whenGone = _whenGone;
- (void)dealloc {
  if (_whenGone) _whenGone();
}
@end

namespace crescent {
namespace {

CMTime FilmTime(base::TimeDelta at) {
  return CMTimeMake(at.InMicroseconds() * 9 / 100, 90000);
}

class MacFilm : public RecordingFilm {
 public:
  bool Start(const base::FilePath& path, const gfx::Size& size) {
    NSError* error = nil;
    writer_ = [[AVAssetWriter alloc] initWithURL:base::apple::FilePathToNSURL(path) fileType:AVFileTypeMPEG4 error:&error];
    if (!writer_) return Fail(error);
    // What a crash may lose.
    writer_.movieFragmentInterval = CMTimeMake(2, 1);
    NSDictionary* settings = @{
      AVVideoCodecKey : AVVideoCodecTypeH264,
      AVVideoWidthKey : @(size.width()),
      AVVideoHeightKey : @(size.height()),
      AVVideoEncoderSpecificationKey : @{@"RequireHardwareAcceleratedVideoEncoder" : @YES},
      AVVideoCompressionPropertiesKey : @{
        AVVideoProfileLevelKey : AVVideoProfileLevelH264HighAutoLevel,
        AVVideoQualityKey : @0.7,
        AVVideoMaxKeyFrameIntervalDurationKey : @5,
        AVVideoAllowFrameReorderingKey : @NO,
      },
      AVVideoColorPropertiesKey : @{
        AVVideoColorPrimariesKey : AVVideoColorPrimaries_ITU_R_709_2,
        AVVideoTransferFunctionKey : AVVideoTransferFunction_ITU_R_709_2,
        AVVideoYCbCrMatrixKey : AVVideoYCbCrMatrix_ITU_R_709_2,
      },
    };
    if (![writer_ canApplyOutputSettings:settings forMediaType:AVMediaTypeVideo]) return Fail(nil);
    input_ = [AVAssetWriterInput assetWriterInputWithMediaType:AVMediaTypeVideo outputSettings:settings];
    input_.expectsMediaDataInRealTime = YES;
    input_.mediaTimeScale = 90000;
    adaptor_ = [AVAssetWriterInputPixelBufferAdaptor assetWriterInputPixelBufferAdaptorWithAssetWriterInput:input_ sourcePixelBufferAttributes:nil];
    [writer_ addInput:input_];
    if (![writer_ startWriting]) return Fail(writer_.error);
    [writer_ startSessionAtSourceTime:kCMTimeZero];
    return true;
  }

  Added Add(const gfx::GpuMemoryBufferHandle& picture, base::TimeDelta at, base::OnceClosure done) override {
    base::ScopedClosureRunner now(std::move(done));
    if (writer_.status == AVAssetWriterStatusFailed) {
      Fail(writer_.error);
      return Added::kFailed;
    }
    if (!input_.readyForMoreMediaData || at <= last_) return Added::kNoRoom;
    if (picture.type != gfx::IO_SURFACE_BUFFER) {
      problem_ = "the picture is not in a surface";
      return Added::kFailed;
    }
    base::apple::ScopedCFTypeRef<CVPixelBufferRef> pixels;
    if (CVPixelBufferCreateWithIOSurface(kCFAllocatorDefault, picture.io_surface().get(), nullptr, pixels.InitializeInto()) != kCVReturnSuccess) {
      problem_ = "the surface does not open";
      return Added::kFailed;
    }
    CrescentPictureRelease* release = [[CrescentPictureRelease alloc] init];
    __block base::OnceClosure later = base::BindPostTaskToCurrentDefault(now.Release());
    release.whenGone = ^{
      std::move(later).Run();
    };
    CVBufferSetAttachment(pixels.get(), CFSTR("CrescentPictureRelease"), (__bridge CFTypeRef)release, kCVAttachmentMode_ShouldNotPropagate);
    if (![adaptor_ appendPixelBuffer:pixels.get() withPresentationTime:FilmTime(at)]) {
      Fail(writer_.error);
      return Added::kFailed;
    }
    last_ = at;
    return Added::kYes;
  }

  void Close(base::TimeDelta end, base::OnceCallback<void(bool)> closed) override {
    __block base::OnceCallback<void(bool)> after = base::BindPostTaskToCurrentDefault(std::move(closed));
    if (writer_.status != AVAssetWriterStatusWriting) {
      std::move(after).Run(false);
      return;
    }
    [writer_ endSessionAtSourceTime:FilmTime(std::max(end, last_ + base::Milliseconds(33)))];
    [input_ markAsFinished];
    AVAssetWriter* writer = writer_;
    [writer finishWritingWithCompletionHandler:^{
      const bool good = writer.status == AVAssetWriterStatusCompleted;
      if (!good) LOG(ERROR) << "Page recording: " << base::SysNSStringToUTF8(writer.error.description);
      std::move(after).Run(good);
    }];
  }

  const std::string& problem() const override { return problem_; }

 private:
  bool Fail(NSError* error) {
    problem_ = error ? base::SysNSStringToUTF8(error.localizedDescription) : "the encoder does not take this size";
    LOG(ERROR) << "Page recording: " << (error ? base::SysNSStringToUTF8(error.description) : problem_);
    return false;
  }

  AVAssetWriter* __strong writer_;
  AVAssetWriterInput* __strong input_;
  AVAssetWriterInputPixelBufferAdaptor* __strong adaptor_;
  base::TimeDelta last_ = base::Microseconds(-1);
  std::string problem_;
};

}  // namespace

std::unique_ptr<RecordingFilm> RecordingFilm::Open(const base::FilePath& path, const gfx::Size& size, std::string& problem) {
  auto film = std::make_unique<MacFilm>();
  if (film->Start(path, size)) return film;
  problem = film->problem();
  return nullptr;
}

namespace {

std::optional<RecordingFilmFacts> Read(const base::FilePath& path, bool every_picture) {
  base::ScopedBlockingCall blocking(FROM_HERE, base::BlockingType::WILL_BLOCK);
  RecordingFilmFacts facts;
  const std::optional<int64_t> bytes = base::GetFileSize(path);
  if (!bytes || *bytes == 0) return std::nullopt;
  facts.bytes = *bytes;
  @autoreleasepool {
    AVURLAsset* asset = [AVURLAsset URLAssetWithURL:base::apple::FilePathToNSURL(path) options:@{AVURLAssetPreferPreciseDurationAndTimingKey : @YES}];
    __block AVAssetTrack* track = nil;
    dispatch_semaphore_t loaded = dispatch_semaphore_create(0);
    [asset loadTracksWithMediaType:AVMediaTypeVideo
                 completionHandler:^(NSArray<AVAssetTrack*>* tracks, NSError* error) {
                   track = tracks.firstObject;
                   dispatch_semaphore_signal(loaded);
                 }];
    if (dispatch_semaphore_wait(loaded, dispatch_time(DISPATCH_TIME_NOW, 20 * int64_t{NSEC_PER_SEC})) != 0 || !track) return std::nullopt;
    dispatch_semaphore_t measured = dispatch_semaphore_create(0);
    __block CGSize size = CGSizeZero;
    [track loadValuesAsynchronouslyForKeys:@[ @"naturalSize", @"timeRange" ]
                         completionHandler:^{
                           if ([track statusOfValueForKey:@"naturalSize" error:nil] == AVKeyValueStatusLoaded) size = track.naturalSize;
                           dispatch_semaphore_signal(measured);
                         }];
    if (dispatch_semaphore_wait(measured, dispatch_time(DISPATCH_TIME_NOW, 20 * int64_t{NSEC_PER_SEC})) != 0) return std::nullopt;
    facts.size = gfx::Size(static_cast<int>(size.width), static_cast<int>(size.height));
    const CMTime length = CMTimeRangeGetEnd(track.timeRange);
    if (!CMTIME_IS_NUMERIC(length)) return std::nullopt;
    facts.length = base::Seconds(CMTimeGetSeconds(length));

    // The first picture, decoded.
    AVAssetReader* look = [AVAssetReader assetReaderWithAsset:asset error:nil];
    AVAssetReaderTrackOutput* shown =
        [AVAssetReaderTrackOutput assetReaderTrackOutputWithTrack:track
                                                   outputSettings:@{(id)kCVPixelBufferPixelFormatTypeKey : @(kCVPixelFormatType_32BGRA)}];
    if (!look || ![look canAddOutput:shown]) return std::nullopt;
    [look addOutput:shown];
    if (![look startReading]) return std::nullopt;
    base::apple::ScopedCFTypeRef<CMSampleBufferRef> first([shown copyNextSampleBuffer]);
    const bool decodes = first && CMSampleBufferGetImageBuffer(first.get());
    [look cancelReading];
    if (!decodes) return std::nullopt;
    if (!every_picture) return facts;

    // All of them, counted and not decoded.
    AVAssetReader* count = [AVAssetReader assetReaderWithAsset:asset error:nil];
    AVAssetReaderTrackOutput* stored = [AVAssetReaderTrackOutput assetReaderTrackOutputWithTrack:track outputSettings:nil];
    stored.alwaysCopiesSampleData = NO;
    if (!count || ![count canAddOutput:stored]) return std::nullopt;
    [count addOutput:stored];
    if (![count startReading]) return std::nullopt;
    while (true) {
      base::apple::ScopedCFTypeRef<CMSampleBufferRef> next([stored copyNextSampleBuffer]);
      if (!next) break;
      facts.pictures += static_cast<int>(CMSampleBufferGetNumSamples(next.get()));
    }
    if (count.status != AVAssetReaderStatusCompleted) return std::nullopt;
  }
  return facts;
}

}  // namespace

std::optional<RecordingFilmFacts> ReadRecordingFilm(const base::FilePath& path) {
  return Read(path, /*every_picture=*/true);
}

std::optional<RecordingFilmFacts> LookAtRecordingFilm(const base::FilePath& path) {
  return Read(path, /*every_picture=*/false);
}

uint32_t RecordingPictureSurface(const gfx::GpuMemoryBufferHandle& picture) {
  return picture.type == gfx::IO_SURFACE_BUFFER ? IOSurfaceGetID(picture.io_surface().get()) : 0;
}

}  // namespace crescent
