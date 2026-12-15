// Copyright 2026 Crescent Authors. MIT License.
// Drives a real Quarantine Mojo pipe while controlling only the reply queue.
#include <deque>
#include <iostream>
#include <mutex>
#include <utility>
#include "build/build_config.h"
#if BUILDFLAG(IS_MAC)
#include <sys/xattr.h>
#endif
#include "base/at_exit.h"
#include "base/check.h"
#include "base/command_line.h"
#include "base/files/file_util.h"
#include "base/files/scoped_temp_dir.h"
#include "base/functional/bind.h"
#include "base/run_loop.h"
#include "base/task/single_thread_task_executor.h"
#include "base/task/thread_pool/thread_pool_instance.h"
#include "base/threading/platform_thread.h"
#include "base/time/time.h"
#include "components/services/quarantine/quarantine_impl.h"
#include "mojo/core/embedder/embedder.h"
#include "mojo/public/cpp/bindings/remote.h"
#include "url/gurl.h"

namespace {
using Result=quarantine::mojom::QuarantineFileResult;
// Runs on the receiver thread, but accepts posts from the worker thread.
class ReplyQueue : public base::TaskRunner {
 public:
  bool PostDelayedTask(const base::Location&,base::OnceClosure task,
                       base::TimeDelta delay) override {
    CHECK(delay.is_zero());
    std::lock_guard guard(lock_);
    if(reject_) {++rejected_;return false;}
    tasks_.push_back(std::move(task));return true;
  }
  void RejectPosts() {std::lock_guard guard(lock_);reject_=true;}
  void WaitFor(size_t count) {
    const auto deadline=base::TimeTicks::Now()+base::Seconds(10);
    while(true) {
      {std::lock_guard guard(lock_);if(tasks_.size()>=count) return;}
      CHECK_LT(base::TimeTicks::Now(),deadline);
      base::PlatformThread::Sleep(base::Milliseconds(5));
    }
  }
  void WaitForRejected() {
    const auto deadline=base::TimeTicks::Now()+base::Seconds(10);
    while(true) {
      {std::lock_guard guard(lock_);if(rejected_) return;}
      CHECK_LT(base::TimeTicks::Now(),deadline);
      base::PlatformThread::Sleep(base::Milliseconds(5));
    }
  }
  void Clear() {auto tasks=Take();tasks.clear();}
  void RunAll() {auto tasks=Take();for(auto& task:tasks) std::move(task).Run();}
 private:
  ~ReplyQueue() override=default;
  std::deque<base::OnceClosure> Take() {
    std::lock_guard guard(lock_);return std::exchange(tasks_,{});
  }
  std::mutex lock_;
  bool reject_=false;
  int rejected_=0;
  std::deque<base::OnceClosure> tasks_;
};
void Request(mojo::Remote<quarantine::mojom::Quarantine>& remote,
             const base::FilePath& file,base::OnceCallback<void(Result)> callback) {
 remote->QuarantineFile(file,GURL("https://example.invalid/quarantine-qa"),
                       GURL(),std::nullopt,"",std::move(callback));
 remote.FlushForTesting();
}
void Drain() {base::RunLoop().RunUntilIdle();}
}
int main(int argc,char** argv) {
 base::AtExitManager at_exit;
 base::CommandLine::Init(argc,argv);
 base::SingleThreadTaskExecutor executor(base::MessagePumpType::IO);
 base::ThreadPoolInstance::CreateAndStartWithDefaultParams("QuarantineQA");
 mojo::core::Init();
 base::ScopedTempDir temp;CHECK(temp.CreateUniqueTempDir());
 const auto missing=temp.GetPath().AppendASCII("missing.txt");
 const auto file=temp.GetPath().AppendASCII("quarantine-qa.txt");
 CHECK(base::WriteFile(file,"Crescent quarantine synthetic fixture.\n"));
 {
  auto queue=base::MakeRefCounted<ReplyQueue>();
  mojo::Remote<quarantine::mojom::Quarantine> remote;
  quarantine::QuarantineImpl service(remote.BindNewPipeAndPassReceiver(),queue);
  bool called=false;
  Request(remote,file,base::BindOnce([](bool* called,Result result){CHECK_EQ(result,Result::OK);*called=true;},&called));
  queue->WaitFor(1);queue->RunAll();Drain();CHECK(called);
#if BUILDFLAG(IS_MAC)
  CHECK_GT(getxattr(file.value().c_str(),"com.apple.quarantine",nullptr,0,0,0),0);
  std::cout<<"QUARANTINE_MAC_METADATA_PRESERVED_PASS\n"<<std::flush;
#endif
  std::cout<<"QUARANTINE_NORMAL_RESPONSE_PASS\n"<<std::flush;
 }
 {
  auto queue=base::MakeRefCounted<ReplyQueue>();
  mojo::Remote<quarantine::mojom::Quarantine> remote;
  auto service=std::make_unique<quarantine::QuarantineImpl>(remote.BindNewPipeAndPassReceiver(),queue);
  bool called=false;
  Request(remote,missing,base::BindOnce([](bool* called,Result){*called=true;},&called));
  queue->WaitFor(1);
  // Reproduces BrowserUIThreadScheduler dropping queued replies at shutdown.
  // Before the fix this destroys the real, still-connected Mojo responder.
  queue->Clear();Drain();
  CHECK(!called);CHECK(remote.is_connected());
  service.reset();Drain();CHECK(!remote.is_connected());
  std::cout<<"QUARANTINE_DISCARDED_REPLY_CONNECTED_PIPE_PASS\n"<<std::flush;
 }
 {
  auto queue=base::MakeRefCounted<ReplyQueue>();
  mojo::Remote<quarantine::mojom::Quarantine> remote;
  auto service=std::make_unique<quarantine::QuarantineImpl>(remote.BindNewPipeAndPassReceiver(),queue);
  bool called=false;
  Request(remote,missing,base::BindOnce([](bool* called,Result){*called=true;},&called));
  queue->WaitFor(1);service.reset();Drain();queue->RunAll();Drain();CHECK(!called);
  std::cout<<"QUARANTINE_RECEIVER_CLOSE_BEFORE_REPLY_PASS\n"<<std::flush;
 }
 {
  auto queue=base::MakeRefCounted<ReplyQueue>();
  mojo::Remote<quarantine::mojom::Quarantine> remote;
  quarantine::QuarantineImpl service(remote.BindNewPipeAndPassReceiver(),queue);
  int called=0;
  for(int i=0;i<3;++i) Request(remote,missing,base::BindOnce([](int* called,Result result){CHECK_EQ(result,Result::FILE_MISSING);++*called;},&called));
  queue->WaitFor(3);queue->RunAll();Drain();CHECK_EQ(called,3);
  std::cout<<"QUARANTINE_CONCURRENT_RESPONSE_IDENTITY_PASS\n"<<std::flush;
 }
 {
  auto queue=base::MakeRefCounted<ReplyQueue>();queue->RejectPosts();
  mojo::Remote<quarantine::mojom::Quarantine> remote;
  auto service=std::make_unique<quarantine::QuarantineImpl>(remote.BindNewPipeAndPassReceiver(),queue);
  bool called=false;
  Request(remote,missing,base::BindOnce([](bool* called,Result){*called=true;},&called));
  queue->WaitForRejected();Drain();CHECK(!called);CHECK(remote.is_connected());
  service.reset();Drain();CHECK(!remote.is_connected());
  std::cout<<"QUARANTINE_REJECTED_REPLY_POST_PASS\n"<<std::flush;
 }
 base::ThreadPoolInstance::Get()->Shutdown();
#if BUILDFLAG(IS_MAC)
 {
  mojo::Remote<quarantine::mojom::Quarantine> remote;
  quarantine::QuarantineImpl service(remote.BindNewPipeAndPassReceiver());
  bool called=false;
  Request(remote,missing,base::BindOnce([](bool* called,Result result){CHECK_EQ(result,Result::ANNOTATION_FAILED);*called=true;},&called));
  Drain();CHECK(called);
  std::cout<<"QUARANTINE_REJECTED_WORKER_POST_FAILURE_PASS\n"<<std::flush;
 }
#endif

 std::cout<<"QUARANTINE_LIFECYCLE_SMOKE_PASS\n";
}
