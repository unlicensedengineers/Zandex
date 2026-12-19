// Zandex: message boxes through /bin/message-box, the system's message box
// as a program of its own (outside/iUserApps/message-box): it prints the
// index of the button pressed, then "checked" when its check box was ticked.
// The async calls wait for it on the thread pool; the sync ones block the
// calling thread, as Electron's own sync boxes do. CloseMessageBox ends the
// program, which counts as the cancel button.
#include <signal.h>
#include <unistd.h>

#include <map>
#include <optional>
#include <string>
#include <vector>

#include "base/functional/bind.h"
#include "base/functional/callback.h"
#include "base/logging.h"
#include "base/no_destructor.h"
#include "base/posix/eintr_wrapper.h"
#include "base/process/launch.h"
#include "base/process/process.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/utf_string_conversions.h"
#include "base/synchronization/lock.h"
#include "base/task/thread_pool.h"
#include "shell/browser/ui/message_box.h"
#include "shell/common/thread_restrictions.h"

namespace electron {

MessageBoxSettings::MessageBoxSettings() = default;
MessageBoxSettings::MessageBoxSettings(const MessageBoxSettings&) = default;
MessageBoxSettings::~MessageBoxSettings() = default;

namespace {

constexpr char kProgram[] = "/bin/message-box";

struct Answer {
  int code;
  bool checked;
};

base::Lock& BoxesLock() {
  static base::NoDestructor<base::Lock> lock;
  return *lock;
}

// Message boxes showing, by the id the app gave them.
std::map<int, base::ProcessId>& Boxes() {
  static base::NoDestructor<std::map<int, base::ProcessId>> boxes;
  return *boxes;
}

std::vector<std::string> Argv(const MessageBoxSettings& settings) {
  std::vector<std::string> argv = {kProgram};
  const char* type = nullptr;
  switch (settings.type) {
    case MessageBoxType::kInformation:
      type = "info";
      break;
    case MessageBoxType::kWarning:
      type = "warning";
      break;
    case MessageBoxType::kError:
      type = "error";
      break;
    case MessageBoxType::kQuestion:
      type = "question";
      break;
    default:
      break;
  }
  if (type) {
    argv.push_back("--type");
    argv.push_back(type);
  }
  if (!settings.title.empty()) {
    argv.push_back("--title");
    argv.push_back(settings.title);
  }
  argv.push_back("--message");
  argv.push_back(settings.message);
  if (!settings.detail.empty()) {
    argv.push_back("--detail");
    argv.push_back(settings.detail);
  }
  for (const std::string& button : settings.buttons) {
    argv.push_back("--button");
    argv.push_back(button);
  }
  if (settings.default_id >= 0) {
    argv.push_back("--default");
    argv.push_back(base::NumberToString(settings.default_id));
  }
  if (settings.cancel_id >= 0) {
    argv.push_back("--cancel");
    argv.push_back(base::NumberToString(settings.cancel_id));
  }
  if (!settings.checkbox_label.empty()) {
    argv.push_back("--checkbox");
    argv.push_back(settings.checkbox_label);
    if (settings.checkbox_checked)
      argv.push_back("--checked");
  }
  return argv;
}

// Runs the box and waits for its answer (blocking).
Answer Run(std::vector<std::string> argv,
           std::optional<int> id,
           int cancel_id,
           bool checked) {
  Answer answer = {cancel_id < 0 ? 0 : cancel_id, checked};
  int fds[2];
  if (pipe(fds) != 0)
    return answer;
  base::LaunchOptions options;
  options.fds_to_remap.emplace_back(fds[1], STDOUT_FILENO);
  base::Process process = base::LaunchProcess(argv, options);
  close(fds[1]);
  if (!process.IsValid()) {
    LOG(ERROR) << "zandex: could not run " << kProgram;
    close(fds[0]);
    return answer;
  }
  if (id) {
    base::AutoLock lock(BoxesLock());
    Boxes()[*id] = process.Pid();
  }
  std::string output;
  char buffer[256];
  for (;;) {
    const ssize_t n = HANDLE_EINTR(read(fds[0], buffer, sizeof(buffer)));
    if (n <= 0)
      break;
    output.append(buffer, static_cast<size_t>(n));
  }
  close(fds[0]);
  int exit_code = -1;
  process.WaitForExit(&exit_code);
  if (id) {
    base::AutoLock lock(BoxesLock());
    Boxes().erase(*id);
  }
  int code = 0;
  const size_t newline = output.find('\n');
  if (exit_code == 0 &&
      base::StringToInt(output.substr(0, newline), &code)) {
    answer.code = code;
    answer.checked = output.find("checked", newline) != std::string::npos;
  }
  return answer;
}

}  // namespace

int ShowMessageBoxSync(const MessageBoxSettings& settings) {
  ScopedAllowBlockingForElectron allow_blocking;
  return Run(Argv(settings), std::nullopt, settings.cancel_id,
             settings.checkbox_checked)
      .code;
}

void ShowMessageBox(const MessageBoxSettings& settings,
                    MessageBoxCallback callback) {
  base::ThreadPool::PostTaskAndReplyWithResult(
      FROM_HERE, {base::MayBlock(), base::TaskPriority::USER_BLOCKING},
      base::BindOnce(&Run, Argv(settings), settings.id, settings.cancel_id,
                     settings.checkbox_checked),
      base::BindOnce(
          [](MessageBoxCallback callback, Answer answer) {
            std::move(callback).Run(answer.code, answer.checked);
          },
          std::move(callback)));
}

void CloseMessageBox(int id) {
  base::AutoLock lock(BoxesLock());
  auto it = Boxes().find(id);
  if (it != Boxes().end())
    kill(it->second, SIGTERM);
}

void ShowErrorBox(const std::u16string& title, const std::u16string& content) {
  LOG(ERROR) << base::UTF16ToUTF8(title) << ": " << base::UTF16ToUTF8(content);
  MessageBoxSettings settings;
  settings.type = MessageBoxType::kError;
  settings.title = base::UTF16ToUTF8(title);
  settings.message = base::UTF16ToUTF8(title);
  settings.detail = base::UTF16ToUTF8(content);
  settings.buttons = {"OK"};
  settings.default_id = 0;
  settings.cancel_id = 0;
  ShowMessageBoxSync(settings);
}

}  // namespace electron
