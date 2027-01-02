// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/page_recording_film.h"

#import <AVFoundation/AVFoundation.h>
#import <CoreVideo/CoreVideo.h>
#import <VideoToolbox/VideoToolbox.h>
#include <dispatch/dispatch.h>

#include <algorithm>
#include <atomic>
#include <utility>

#include "base/apple/bridging.h"
#include "base/apple/foundation_util.h"
#include "base/apple/scoped_cftyperef.h"
#include "base/files/file_util.h"
#include "base/functional/bind.h"
#include "base/functional/callback_helpers.h"
#include "base/logging.h"
#include "base/strings/sys_string_conversions.h"
#include "base/task/bind_post_task.h"
#include "base/threading/scoped_blocking_call.h"
#include "base/time/time.h"
#include "crescent/page_recording_mix.h"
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
  ~MacFilm() override {
    WaitForCut();
    if (cutter_) VTPixelTransferSessionInvalidate(cutter_.get());
  }

  bool Start(const base::FilePath& path, const gfx::Size& size) {
    size_ = size;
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

  Added Add(const gfx::GpuMemoryBufferHandle& picture, const gfx::Rect& part, base::TimeDelta at, base::OnceClosure done) override {
    base::ScopedClosureRunner now(std::move(done));
    if (cutting_.load(std::memory_order_acquire)) return Added::kNoRoom;
    if (cut_failed_) return Added::kFailed;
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
    if (!part.IsEmpty() && part != gfx::Rect(size_)) {
      // Cutting takes some milliseconds, too many for the thread that the windows are on. One at a time: until it is done, `cutting_` keeps this object's other functions away. One that fails is
      // told with the next picture. The surface is free again after it: what goes to the encoder is a copy.
      const gfx::Rect wanted = part;  // a block keeps a reference as one, and what `part` refers to is gone by then
      __block base::OnceClosure after = base::BindPostTaskToCurrentDefault(now.Release());
      cutting_.store(true, std::memory_order_relaxed);
      dispatch_async(cut_queue_, ^{
        @autoreleasepool {
          base::apple::ScopedCFTypeRef<CVPixelBufferRef> cut = Cut(pixels.get(), wanted);
          if (!cut) {
            problem_ = "the picture cannot be cut";
            cut_failed_ = true;
          } else if (![adaptor_ appendPixelBuffer:cut.get() withPresentationTime:FilmTime(at)]) {
            Fail(writer_.error);
            cut_failed_ = true;
          }
        }
        cutting_.store(false, std::memory_order_release);
        std::move(after).Run();
      });
      last_ = at;
      return Added::kYes;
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
    WaitForCut();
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
  // A cut that is under way takes a few milliseconds.
  void WaitForCut() {
    dispatch_sync(cut_queue_, ^{
                  });
  }

  // `part` of a picture in one of the film's size, black where there is none of it. The video hardware does it.
  base::apple::ScopedCFTypeRef<CVPixelBufferRef> Cut(CVPixelBufferRef from, const gfx::Rect& part) {
    base::apple::ScopedCFTypeRef<CVPixelBufferRef> to;
    if (!cutter_) {
      if (VTPixelTransferSessionCreate(kCFAllocatorDefault, cutter_.InitializeInto()) != noErr) return to;
      VTSessionSetProperty(cutter_.get(), kVTPixelTransferPropertyKey_ScalingMode, kVTScalingMode_Letterbox);
      NSDictionary* const wanted = @{
        (id)kCVPixelBufferPixelFormatTypeKey : @(CVPixelBufferGetPixelFormatType(from)),
        (id)kCVPixelBufferWidthKey : @(size_.width()),
        (id)kCVPixelBufferHeightKey : @(size_.height()),
        (id)kCVPixelBufferIOSurfacePropertiesKey : @{},
      };
      CVPixelBufferPoolCreate(kCFAllocatorDefault, nullptr, base::apple::NSToCFPtrCast(wanted), pool_.InitializeInto());
    }
    if (!pool_ || CVPixelBufferPoolCreatePixelBuffer(kCFAllocatorDefault, pool_.get(), to.InitializeInto()) != kCVReturnSuccess) return to;
    // The middle of the part, from the middle of the picture.
    NSDictionary* const shown = @{
      (id)kCVImageBufferCleanApertureWidthKey : @(part.width()),
      (id)kCVImageBufferCleanApertureHeightKey : @(part.height()),
      (id)kCVImageBufferCleanApertureHorizontalOffsetKey : @(part.x() + part.width() / 2.0 - CVPixelBufferGetWidth(from) / 2.0),
      (id)kCVImageBufferCleanApertureVerticalOffsetKey : @(part.y() + part.height() / 2.0 - CVPixelBufferGetHeight(from) / 2.0),
    };
    CVBufferSetAttachment(from, kCVImageBufferCleanApertureKey, (__bridge CFTypeRef)shown, kCVAttachmentMode_ShouldNotPropagate);
    if (VTPixelTransferSessionTransferImage(cutter_.get(), from, to.get()) != noErr) to.reset();
    return to;
  }

  bool Fail(NSError* error) {
    problem_ = error ? base::SysNSStringToUTF8(error.localizedDescription) : "the encoder does not take this size";
    LOG(ERROR) << "Page recording: " << (error ? base::SysNSStringToUTF8(error.description) : problem_);
    return false;
  }

  AVAssetWriter* __strong writer_;
  AVAssetWriterInput* __strong input_;
  AVAssetWriterInputPixelBufferAdaptor* __strong adaptor_;
  base::apple::ScopedCFTypeRef<VTPixelTransferSessionRef> cutter_;
  base::apple::ScopedCFTypeRef<CVPixelBufferPoolRef> pool_;
  gfx::Size size_;
  base::TimeDelta last_ = base::Microseconds(-1);
  dispatch_queue_t __strong cut_queue_ =
      dispatch_queue_create("com.crescentbrowser.film", dispatch_queue_attr_make_with_qos_class(DISPATCH_QUEUE_SERIAL, QOS_CLASS_USER_INITIATED, 0));
  std::atomic<bool> cutting_ = false;
  bool cut_failed_ = false;  // written while `cutting_`
  std::string problem_;
};

constexpr int kSoundBits = 160000;
constexpr base::TimeDelta kSoundWriterLongest = base::Seconds(10);

class MacSoundFile : public RecordingSoundFile {
 public:
  bool Start(const base::FilePath& path) {
    NSError* error = nil;
    writer_ = [[AVAssetWriter alloc] initWithURL:base::apple::FilePathToNSURL(path) fileType:AVFileTypeAppleM4A error:&error];
    if (!writer_) return Failed(error);
    writer_.movieFragmentInterval = CMTimeMake(2, 1);
    input_ = [AVAssetWriterInput assetWriterInputWithMediaType:AVMediaTypeAudio
                                                outputSettings:@{
                                                  AVFormatIDKey : @(kAudioFormatMPEG4AAC),
                                                  AVSampleRateKey : @(kRecordingSoundRate),
                                                  AVNumberOfChannelsKey : @(kRecordingSoundChannels),
                                                  AVEncoderBitRateKey : @(kSoundBits),
                                                }];
    input_.expectsMediaDataInRealTime = YES;
    if (![writer_ canAddInput:input_]) return Failed(nil);
    [writer_ addInput:input_];
    AudioStreamBasicDescription description = {};
    description.mSampleRate = kRecordingSoundRate;
    description.mFormatID = kAudioFormatLinearPCM;
    description.mFormatFlags = kAudioFormatFlagIsFloat | kAudioFormatFlagIsPacked;
    description.mBytesPerPacket = description.mBytesPerFrame = sizeof(float) * kRecordingSoundChannels;
    description.mFramesPerPacket = 1;
    description.mChannelsPerFrame = kRecordingSoundChannels;
    description.mBitsPerChannel = 32;
    if (CMAudioFormatDescriptionCreate(kCFAllocatorDefault, &description, 0, nullptr, 0, nullptr, nullptr, format_.InitializeInto()) != noErr) return Failed(nil);
    if (![writer_ startWriting]) return Failed(writer_.error);
    [writer_ startSessionAtSourceTime:kCMTimeZero];
    return true;
  }

  bool Add(base::span<const float> sound) override {
    const size_t samples = sound.size() / kRecordingSoundChannels;
    if (samples == 0) return true;
    @autoreleasepool {
      base::apple::ScopedCFTypeRef<CMBlockBufferRef> block;
      const size_t bytes = samples * kRecordingSoundChannels * sizeof(float);
      if (CMBlockBufferCreateWithMemoryBlock(kCFAllocatorDefault, nullptr, bytes, kCFAllocatorDefault, nullptr, 0, bytes, kCMBlockBufferAssureMemoryNowFlag, block.InitializeInto()) != noErr ||
          CMBlockBufferReplaceDataBytes(sound.data(), block.get(), 0, bytes) != noErr) {
        return false;
      }
      base::apple::ScopedCFTypeRef<CMSampleBufferRef> piece;
      if (CMAudioSampleBufferCreateReadyWithPacketDescriptions(kCFAllocatorDefault, block.get(), format_.get(), static_cast<CMItemCount>(samples), CMTimeMake(at_, kRecordingSoundRate), nullptr,
                                                               piece.InitializeInto()) != noErr) {
        return false;
      }
      const base::TimeTicks asked = base::TimeTicks::Now();
      while (!input_.readyForMoreMediaData && writer_.status == AVAssetWriterStatusWriting) {
        if (base::TimeTicks::Now() - asked > kSoundWriterLongest) return Failed(nil);
        [NSThread sleepForTimeInterval:0.002];
      }
      if (![input_ appendSampleBuffer:piece.get()]) return Failed(writer_.error);
    }
    at_ += static_cast<int64_t>(samples);
    return true;
  }

  bool Close() override {
    if (writer_.status != AVAssetWriterStatusWriting) return false;
    [input_ markAsFinished];
    dispatch_semaphore_t closed = dispatch_semaphore_create(0);
    [writer_ finishWritingWithCompletionHandler:^{
      dispatch_semaphore_signal(closed);
    }];
    if (dispatch_semaphore_wait(closed, dispatch_time(DISPATCH_TIME_NOW, 20 * int64_t{NSEC_PER_SEC})) != 0) return false;
    return writer_.status == AVAssetWriterStatusCompleted;
  }

 private:
  bool Failed(NSError* error) {
    LOG(ERROR) << "Page recording: the sound is not written: " << (error ? base::SysNSStringToUTF8(error.description) : "no such encoder");
    return false;
  }

  AVAssetWriter* __strong writer_;
  AVAssetWriterInput* __strong input_;
  base::apple::ScopedCFTypeRef<CMAudioFormatDescriptionRef> format_;
  int64_t at_ = 0;
};

}  // namespace

std::unique_ptr<RecordingSoundFile> RecordingSoundFile::Open(const base::FilePath& path) {
  base::ScopedBlockingCall blocking(FROM_HERE, base::BlockingType::WILL_BLOCK);
  auto file = std::make_unique<MacSoundFile>();
  return file->Start(path) ? std::move(file) : nullptr;
}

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
