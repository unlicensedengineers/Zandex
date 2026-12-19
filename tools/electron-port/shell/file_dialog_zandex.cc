// Zandex: file dialogs through /bin/file-chooser (the system's chooser, a
// program of its own; ui/shell_dialogs/select_file_dialog_zandex.h runs it).
// The async calls wait for it on the thread pool; the sync ones block the
// calling thread, as Electron's own sync dialogs do.
#include <optional>
#include <vector>

#include "base/files/file_path.h"
#include "base/functional/bind.h"
#include "base/task/thread_pool.h"
#include "shell/common/thread_restrictions.h"
#include "shell/browser/ui/file_dialog.h"
#include "shell/common/gin_converters/file_path_converter.h"
#include "shell/common/gin_helper/dictionary.h"
#include "shell/common/gin_helper/promise.h"
#include "ui/shell_dialogs/select_file_dialog_zandex.h"

namespace file_dialog {

DialogSettings::DialogSettings() = default;
DialogSettings::DialogSettings(const DialogSettings&) = default;
DialogSettings::~DialogSettings() = default;

namespace {

using Paths = std::optional<std::vector<base::FilePath>>;

ui::ZandexChooserRequest MakeRequest(const DialogSettings& settings,
                                     bool save) {
  ui::ZandexChooserRequest request;
  const int p = settings.properties;
  if (save) {
    request.mode = ui::ZandexChooserRequest::Mode::kSave;
    request.hidden = p & SAVE_DIALOG_SHOW_HIDDEN_FILES;
  } else {
    request.mode = (p & OPEN_DIALOG_OPEN_DIRECTORY)
                       ? ui::ZandexChooserRequest::Mode::kFolder
                       : ui::ZandexChooserRequest::Mode::kOpen;
    request.multiple = p & OPEN_DIALOG_MULTI_SELECTIONS;
    request.hidden = p & OPEN_DIALOG_SHOW_HIDDEN_FILES;
  }
  request.title = settings.title;
  request.button = settings.button_label;
  request.path = settings.default_path;
  for (const auto& [name, extensions] : settings.filters)
    request.filters.emplace_back(name, extensions);
  return request;
}

Paths RunBlocking(const ui::ZandexChooserRequest& request) {
  electron::ScopedAllowBlockingForElectron allow_blocking;
  return ui::RunZandexFileChooser(request);
}

}  // namespace

bool ShowOpenDialogSync(const DialogSettings& settings,
                        std::vector<base::FilePath>* paths) {
  Paths chosen = RunBlocking(MakeRequest(settings, false));
  if (!chosen)
    return false;
  *paths = std::move(*chosen);
  return true;
}

void ShowOpenDialog(const DialogSettings& settings,
                    gin_helper::Promise<gin_helper::Dictionary> promise) {
  base::ThreadPool::PostTaskAndReplyWithResult(
      FROM_HERE, {base::MayBlock(), base::TaskPriority::USER_BLOCKING},
      base::BindOnce(&ui::RunZandexFileChooser, MakeRequest(settings, false)),
      base::BindOnce(
          [](gin_helper::Promise<gin_helper::Dictionary> promise,
             Paths chosen) {
            v8::HandleScope scope(promise.isolate());
            auto dict = gin_helper::Dictionary::CreateEmpty(promise.isolate());
            dict.Set("canceled", !chosen.has_value());
            dict.Set("filePaths",
                     chosen ? *chosen : std::vector<base::FilePath>());
            promise.Resolve(dict);
          },
          std::move(promise)));
}

std::optional<base::FilePath> ShowSaveDialogSync(
    const DialogSettings& settings) {
  Paths chosen = RunBlocking(MakeRequest(settings, true));
  if (!chosen)
    return std::nullopt;
  return chosen->front();
}

void ShowSaveDialog(const DialogSettings& settings,
                    gin_helper::Promise<gin_helper::Dictionary> promise) {
  base::ThreadPool::PostTaskAndReplyWithResult(
      FROM_HERE, {base::MayBlock(), base::TaskPriority::USER_BLOCKING},
      base::BindOnce(&ui::RunZandexFileChooser, MakeRequest(settings, true)),
      base::BindOnce(
          [](gin_helper::Promise<gin_helper::Dictionary> promise,
             Paths chosen) {
            v8::HandleScope scope(promise.isolate());
            auto dict = gin_helper::Dictionary::CreateEmpty(promise.isolate());
            dict.Set("canceled", !chosen.has_value());
            dict.Set("filePath", chosen ? chosen->front() : base::FilePath());
            promise.Resolve(dict);
          },
          std::move(promise)));
}

}  // namespace file_dialog
