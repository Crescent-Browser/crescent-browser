// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/page_recorder_orders.h"

#include "build/build_config.h"

#if defined(OFFICIAL_BUILD)
namespace crescent {
void TakePageRecorderOrdersIfAsked() {}
}  // namespace crescent
#else

#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "base/command_line.h"
#include "base/files/file_path.h"
#include "base/files/file_util.h"
#include "base/functional/bind.h"
#include "base/json/json_writer.h"
#include "base/strings/strcat.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/string_split.h"
#include "base/strings/string_util.h"
#include "base/task/sequenced_task_runner.h"
#include "base/task/thread_pool.h"
#include "base/timer/timer.h"
#include "content/public/browser/devtools_agent_host.h"
#include "content/public/browser/web_contents.h"
#include "crescent/page_recorder.h"
#include "crescent/page_recording_policy.h"

namespace crescent {
namespace {

constexpr char kSwitch[] = "crescent-page-recorder-orders";

class Orders {
 public:
  explicit Orders(base::FilePath folder) : folder_(std::move(folder)), recorder_(folder_.AppendASCII("Page Recordings")) {
    look_.Start(FROM_HERE, base::Milliseconds(50), base::BindRepeating(&Orders::Look, base::Unretained(this)));
  }

 private:
  void Look() {
    if (looking_) return;
    looking_ = true;
    files_->PostTaskAndReplyWithResult(FROM_HERE,
                                       base::BindOnce(
                                           [](base::FilePath path) {
                                             std::string order;
                                             if (base::ReadFileToString(path, &order)) base::DeleteFile(path);
                                             return order;
                                           },
                                           folder_.AppendASCII("order")),
                                       base::BindOnce(&Orders::Obey, base::Unretained(this)));
  }

  static RecordingOptions Options(const std::vector<std::string>& words) {
    RecordingOptions options;
    for (size_t i = 1; i < words.size(); ++i) {
      const std::string& word = words[i];
      int seconds = 0;
      if (word == "session" || word == "window") {
        options.follow_tool = word == "session";
      } else if (word == "bare") {
        options.cover_private_fields = false;
      } else if (const auto longest = base::RemovePrefix(word, "longest="); longest && base::StringToInt(*longest, &seconds)) {
        options.longest = base::Seconds(seconds);
      } else if (auto host = content::DevToolsAgentHost::GetForId(word); host && host->GetWebContents()) {
        options.page = host->GetWebContents()->GetWeakPtr();
      }
    }
    return options;
  }

  // finish [id] [background=dusk] [margin=wide] [nobar] [nozoom] [nocursor] [noclicks] [nocaptions] [cuts|nocuts] [title=...to the end]
  void Finish(const std::string& text, const std::vector<std::string>& words, PageRecorder::Reply answer) {
    std::string id;
    RecordingEditOptions edit;
    RecordingLook look;
    for (const std::string& word : words) {
      if (word == "nobar") look.bar = false;
      if (word == "nozoom") edit.zoom = false;
      if (word == "nocursor") edit.cursor = false;
      if (word == "noclicks") edit.clicks = false;
      if (word == "nocaptions") edit.captions = false;
      if (word == "cuts" || word == "nocuts") edit.cut_waits = word == "cuts";
      if (const auto name = base::RemovePrefix(word, "background=")) look.background = RecordingBackgroundFrom(*name).value_or(RecordingBackground::kNone);
      if (const auto name = base::RemovePrefix(word, "margin=")) look.margin = RecordingMarginFrom(*name).value_or(RecordingMargin::kMedium);
      if (IsRecordingId(word)) id = word;
    }
    if (const size_t at = text.find("title="); at != std::string::npos) look.title = text.substr(at + 6);
    recorder_.Finish(std::string(), id, edit, std::move(look), std::move(answer));
  }

  void Obey(const std::string& text) {
    looking_ = false;
    const std::vector<std::string> words = base::SplitString(text, " \n", base::TRIM_WHITESPACE, base::SPLIT_WANT_NONEMPTY);
    if (words.empty()) return;
    const std::string& order = words[0];
    auto answer = base::BindOnce(&Orders::Answer, base::Unretained(this));
    if (order == "start") return recorder_.Start(Options(words), std::move(answer));
    if (order == "restart") return recorder_.Restart(std::move(answer));
    if (order == "stop") return recorder_.Stop(std::move(answer));
    if (order == "cancel") return recorder_.Cancel(std::move(answer));
    if (order == "finish") return Finish(text, words, std::move(answer));
    if (order == "cancelfinish") return std::move(answer).Run(recorder_.CancelFinish());
    if (order == "list") return recorder_.List(std::string(), std::move(answer));
    if (order == "pause") return std::move(answer).Run(recorder_.Pause());
    if (order == "resume") return std::move(answer).Run(recorder_.Resume());
    if (order == "mark") return std::move(answer).Run(recorder_.Mark(std::string(base::TrimWhitespaceASCII(text.substr(text.find("mark") + 4), base::TRIM_ALL))));
    std::move(answer).Run(recorder_.Status());
  }

  void Answer(base::DictValue answer) {
    files_->PostTask(FROM_HERE, base::BindOnce(
                                    [](base::FilePath path, std::string text) {
                                      const base::FilePath part = path.AddExtensionASCII("part");
                                      base::WriteFile(part, text);
                                      base::Move(part, path);
                                    },
                                    folder_.AppendASCII("answer"), base::WriteJson(answer).value_or("{}")));
  }

  const base::FilePath folder_;
  const scoped_refptr<base::SequencedTaskRunner> files_ = base::ThreadPool::CreateSequencedTaskRunner({base::MayBlock()});
  base::RepeatingTimer look_;
  bool looking_ = false;
  PageRecorder recorder_;
};

}  // namespace

void TakePageRecorderOrdersIfAsked() {
  static Orders* orders = [] {
    const base::FilePath folder = base::CommandLine::ForCurrentProcess()->GetSwitchValuePath(kSwitch);
    return folder.empty() ? nullptr : new Orders(folder);
  }();
  (void)orders;
}

}  // namespace crescent
#endif
