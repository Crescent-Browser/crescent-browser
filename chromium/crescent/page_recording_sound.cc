// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/page_recording_sound.h"

#include <algorithm>
#include <cmath>
#include <string>
#include <utility>

#include "base/command_line.h"
#include "base/files/file_util.h"
#include "base/functional/bind.h"
#include "base/logging.h"
#include "base/task/thread_pool.h"
#include "base/unguessable_token.h"
#include "content/public/browser/audio_service.h"
#include "content/public/browser/web_contents.h"
#include "crescent/page_recording_film.h"
#include "media/audio/audio_device_description.h"
#include "media/audio/audio_input_device.h"
#include "media/audio/audio_input_ipc.h"
#include "media/base/audio_bus.h"
#include "media/base/audio_capturer_source.h"
#include "media/base/audio_parameters.h"
#include "media/base/audio_processing.h"
#include "media/base/media_switches.h"
#include "media/mojo/mojom/audio_data_pipe.mojom.h"
#include "media/mojo/mojom/audio_input_stream.mojom.h"
#include "media/mojo/mojom/audio_stream_factory.mojom.h"
#include "mojo/public/cpp/bindings/pending_receiver.h"
#include "mojo/public/cpp/bindings/pending_remote.h"
#include "mojo/public/cpp/bindings/receiver.h"
#include "mojo/public/cpp/bindings/remote.h"
#include "mojo/public/cpp/bindings/self_owned_receiver.h"
#include "services/audio/public/cpp/device_factory.h"

namespace crescent {
namespace {

// Pieces of 10 ms, as the sound cards have them.
constexpr int kPiece = kRecordingSoundRate / 100;
// How late a piece may come and still be in its place.
constexpr base::TimeDelta kLate = base::Milliseconds(400);
constexpr base::TimeDelta kLateAtTheEnd = base::Milliseconds(150);
constexpr base::TimeDelta kPump = base::Milliseconds(250);
// The sound of a computer that plays nothing is not always zero.
constexpr float kSilence = 0.0005f;

media::AudioParameters Wanted(bool mono, bool made_up = false) {
  return media::AudioParameters(made_up ? media::AudioParameters::AUDIO_FAKE : media::AudioParameters::AUDIO_PCM_LOW_LATENCY, mono ? media::ChannelLayoutConfig::Mono() : media::ChannelLayoutConfig::Stereo(), kRecordingSoundRate, kPiece);
}

class NoObserver final : public media::mojom::AudioInputStreamObserver {
  void DidStartRecording() override {}
};

// Asks the audio service for what one page plays, by the group its streams have. As Chromium does when it casts a tab (CastMirroringServiceHost::CreateAudioStreamForTab), without muting it.
class PageStream final : public media::AudioInputIPC, public media::mojom::AudioInputStreamClient {
 public:
  explicit PageStream(const base::UnguessableToken& group) : group_(group) {}
  ~PageStream() override = default;

  // media::AudioInputIPC. On the sequence AudioInputDevice was made on.
  void CreateStream(media::AudioInputIPCDelegate* delegate, const media::AudioParameters& params, bool automatic_gain_control, uint32_t total_segments) override {
    delegate_ = delegate;
    content::GetAudioServiceStreamFactoryBinder().Run(factory_.BindNewPipeAndPassReceiver());
    factory_.set_disconnect_handler(base::BindOnce(&PageStream::Lost, base::Unretained(this)));
    mojo::PendingRemote<media::mojom::AudioInputStreamObserver> observer;
    mojo::MakeSelfOwnedReceiver(std::make_unique<NoObserver>(), observer.InitWithNewPipeAndPassReceiver());
    factory_->CreateLoopbackStream(stream_.BindNewPipeAndPassReceiver(), client_.BindNewPipeAndPassRemote(), std::move(observer), params, total_segments, group_,
                                   base::BindOnce(&PageStream::Created, weak_.GetWeakPtr()));
  }
  void RecordStream() override {
    if (stream_) stream_->Record();
  }
  void SetVolume(double volume) override {
    if (stream_) stream_->SetVolume(volume);
  }
  void CloseStream() override {
    delegate_ = nullptr;
    weak_.InvalidateWeakPtrs();
    client_.reset();
    stream_.reset();
    factory_.reset();
  }
  void SetOutputDeviceForAec(const std::string& output_device_id) override {}

 private:
  void Created(media::mojom::ReadWriteAudioDataPipePtr pipe) {
    if (!delegate_) return;
    if (!pipe || !pipe->shared_memory.IsValid() || !pipe->socket.is_valid_platform_file()) return Lost();
    delegate_->OnStreamCreated(std::move(pipe->shared_memory), pipe->socket.TakePlatformFile(), /*initially_muted=*/false);
  }
  void Lost() {
    if (delegate_) delegate_->OnError(media::AudioCapturerSource::ErrorCode::kUnknown);
  }

  // media::mojom::AudioInputStreamClient:
  void OnError(media::mojom::InputStreamErrorCode code) override { Lost(); }
  void OnMutedStateChanged(bool is_muted) override {}

  const base::UnguessableToken group_;
  raw_ptr<media::AudioInputIPCDelegate> delegate_ = nullptr;
  mojo::Remote<media::mojom::AudioStreamFactory> factory_;
  mojo::Remote<media::mojom::AudioInputStream> stream_;
  mojo::Receiver<media::mojom::AudioInputStreamClient> client_{this};
  base::WeakPtrFactory<PageStream> weak_{this};
};

}  // namespace

// One source that sounds into the mix until it is gone.
class RecordingSound::Input final : public media::AudioCapturerSource::CaptureCallback {
 public:
  Input(scoped_refptr<RecordingMix> mix, int number, scoped_refptr<media::AudioCapturerSource> source, const media::AudioParameters& wanted)
      : mix_(std::move(mix)), number_(number), source_(std::move(source)) {
    source_->Initialize(wanted, this);
    source_->Start();
  }
  ~Input() override {
    source_->Stop();  // no call comes after this
    mix_->Forget(number_);
  }

  // media::AudioCapturerSource::CaptureCallback. On the sound's own thread. Whatever goes wrong, the film goes on, with silence where this source was.
  void Capture(const media::AudioBus* bus, base::TimeTicks at, const media::AudioGlitchInfo& glitches, double volume) override {
    const auto left = bus->channel(0), right = bus->channel(bus->channels() > 1 ? 1 : 0);
    piece_.resize(left.size() * kRecordingSoundChannels);
    for (size_t i = 0; i < left.size(); ++i) {
      piece_[i * 2] = left[i];
      piece_[i * 2 + 1] = right[i];
    }
    mix_->Add(number_, at, piece_);
  }
  void OnCaptureError(media::AudioCapturerSource::ErrorCode code, const std::string& message) override {
    LOG(ERROR) << "Page recording: a source of sound has a problem: " << message;
  }
  void OnCaptureMuted(bool is_muted) override {}

 private:
  const scoped_refptr<RecordingMix> mix_;
  const int number_;
  const scoped_refptr<media::AudioCapturerSource> source_;
  std::vector<float> piece_;
};

// Takes from the mix and writes. On the thread for files. A film in which nothing was heard keeps no file.
class RecordingSound::Writer {
 public:
  Writer(base::FilePath file, scoped_refptr<RecordingMix> mix) : file_(std::move(file)), mix_(std::move(mix)) {}

  void Write(base::TimeTicks until) {
    const std::vector<float> sound = mix_->Take(until);
    if (sound.empty() || failed_) return;
    if (!out_) out_ = RecordingSoundFile::Open(file_);
    heard_ = heard_ || std::ranges::any_of(sound, [](float one) { return std::abs(one) >= kSilence; });
    failed_ = !out_ || !out_->Add(sound);
  }
  bool Close(base::TimeTicks at) {
    Write(at);
    if (!out_) return false;
    // One that broke off still plays what came before.
    if (!std::exchange(out_, nullptr)->Close()) LOG(ERROR) << "Page recording: the sound ends before the film";
    if (!heard_) base::DeleteFile(file_);
    return heard_;
  }

 private:
  const base::FilePath file_;
  const scoped_refptr<RecordingMix> mix_;
  std::unique_ptr<RecordingSoundFile> out_;
  bool heard_ = false;
  bool failed_ = false;
};

RecordingSound::RecordingSound(base::FilePath file)
    : files_(base::ThreadPool::CreateSequencedTaskRunner({base::MayBlock(), base::TaskPriority::USER_VISIBLE, base::TaskShutdownBehavior::SKIP_ON_SHUTDOWN})),
      mix_(base::MakeRefCounted<RecordingMix>(base::TimeTicks::Now())),
      writer_(new Writer(std::move(file), mix_), base::OnTaskRunnerDeleter(files_)) {}

RecordingSound::~RecordingSound() = default;

void RecordingSound::Listen(bool pages, bool microphone) {
  if (ended_) return;
  pages_wanted_ = pages;
  microphone_wanted_ = microphone;
  if (!pages) pages_.clear();
  if (!microphone) microphone_.reset();
  if (microphone && !microphone_ && !paused_) OpenMicrophone();
}

void RecordingSound::SetPages(const std::vector<content::WebContents*>& pages) {
  if (!pages_wanted_ || paused_ || ended_) return;
  std::erase_if(pages_, [&](const auto& open) { return !std::ranges::contains(pages, open.first, &content::WebContents::GetAudioGroupId); });
  for (content::WebContents* page : pages) {
    if (!pages_.contains(page->GetAudioGroupId())) OpenPage(page);
  }
}

void RecordingSound::OpenPage(content::WebContents* page) {
  auto source = base::MakeRefCounted<media::AudioInputDevice>(std::make_unique<PageStream>(page->GetAudioGroupId()), media::AudioInputDevice::Purpose::kLoopback,
                                                              media::AudioInputDevice::DeadStreamDetection::kEnabled);
  pages_[page->GetAudioGroupId()] = std::make_unique<Input>(mix_, next_source_++, std::move(source), Wanted(/*mono=*/false));
}

void RecordingSound::OpenMicrophone() {
  mojo::PendingRemote<media::mojom::AudioStreamFactory> factory;
  content::GetAudioServiceStreamFactoryBinder().Run(factory.InitWithNewPipeAndPassReceiver());
  // What the loudspeakers play comes from the pages already. Without this it would be heard twice.
  const media::AudioProcessingSettings clean{.echo_cancellation = true, .noise_suppression = true, .automatic_gain_control = true, .multi_channel_capture_processing = false};
  microphone_ = std::make_unique<Input>(mix_, next_source_++,
                                        audio::CreateInputDevice(std::move(factory), media::AudioDeviceDescription::kDefaultDeviceId, audio::DeadStreamDetection::kEnabled, clean),
                                        // A test hears beeps, as its pages do, and not the room.
                                        Wanted(/*mono=*/true, base::CommandLine::ForCurrentProcess()->HasSwitch(switches::kUseFakeDeviceForMediaStream)));
}

void RecordingSound::Begin(base::TimeTicks at) {
  if (begun_ || ended_) return;
  begun_ = true;
  mix_->Begin(at);
  pump_.Start(FROM_HERE, kPump, base::BindRepeating(&RecordingSound::Pump, base::Unretained(this)));
}

void RecordingSound::Pause(base::TimeTicks at) {
  mix_->Pause(at);
  paused_ = true;
  // The last of it is still on its way.
  quiet_.Start(FROM_HERE, kLateAtTheEnd, base::BindOnce(&RecordingSound::StopListening, base::Unretained(this)));
}

void RecordingSound::Resume(base::TimeTicks at) {
  mix_->Resume(at);
  paused_ = false;
  quiet_.Stop();
  if (microphone_wanted_ && !microphone_ && !ended_) OpenMicrophone();
}

void RecordingSound::StopListening() {
  pages_.clear();
  microphone_.reset();
}

void RecordingSound::Pump() {
  files_->PostTask(FROM_HERE, base::BindOnce(&Writer::Write, base::Unretained(writer_.get()), base::TimeTicks::Now() - kLate));
}

void RecordingSound::End(base::TimeTicks at, base::OnceCallback<void(bool)> done) {
  pump_.Stop();
  if (!begun_) return Close(at, std::move(done));
  // The last of it is still on its way.
  base::SequencedTaskRunner::GetCurrentDefault()->PostDelayedTask(FROM_HERE, base::BindOnce(&RecordingSound::Close, weak_.GetWeakPtr(), at, std::move(done)), kLateAtTheEnd);
}

void RecordingSound::Close(base::TimeTicks at, base::OnceCallback<void(bool)> done) {
  ended_ = true;
  quiet_.Stop();
  StopListening();
  files_->PostTaskAndReplyWithResult(FROM_HERE, base::BindOnce(&Writer::Close, base::Unretained(writer_.get()), at), std::move(done));
}

}  // namespace crescent
