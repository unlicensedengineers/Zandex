// Zandex: file dialogs through /bin/file-chooser, the system's chooser as a
// program of its own (outside/iUserApps/file-chooser): it prints the chosen
// paths a line each and exits 0, or exits 1 when cancelled. Chromium's
// SelectFileDialog on Zandex is SelectFileDialogZandex; Electron's
// file_dialog calls RunZandexFileChooser itself.
#ifndef UI_SHELL_DIALOGS_SELECT_FILE_DIALOG_ZANDEX_H_
#define UI_SHELL_DIALOGS_SELECT_FILE_DIALOG_ZANDEX_H_

#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "base/files/file_path.h"
#include "ui/shell_dialogs/select_file_dialog_linux.h"
#include "ui/shell_dialogs/shell_dialogs_export.h"

namespace ui {

struct SHELL_DIALOGS_EXPORT ZandexChooserRequest {
  enum class Mode { kOpen, kSave, kFolder };
  ZandexChooserRequest();
  ZandexChooserRequest(const ZandexChooserRequest&);
  ~ZandexChooserRequest();

  Mode mode = Mode::kOpen;
  bool multiple = false;
  bool hidden = false;
  bool confirm_overwrite = true;
  bool create_folders = true;
  std::string title;
  std::string button;
  base::FilePath path;   // a folder, or for saving a file path
  // <name, extensions without dots>; an extension "*" is every file.
  std::vector<std::pair<std::string, std::vector<std::string>>> filters;
  int filter_index = 0;  // from 0
};

// Runs the chooser and waits for it (blocking: call it where that may
// block). nullopt when cancelled or the chooser could not run.
SHELL_DIALOGS_EXPORT std::optional<std::vector<base::FilePath>>
RunZandexFileChooser(const ZandexChooserRequest& request);

class SelectFileDialogZandex : public SelectFileDialogLinux {
 public:
  SelectFileDialogZandex(Listener* listener,
                         std::unique_ptr<SelectFilePolicy> policy);
  SelectFileDialogZandex(const SelectFileDialogZandex&) = delete;
  SelectFileDialogZandex& operator=(const SelectFileDialogZandex&) = delete;

  bool IsRunning(gfx::NativeWindow owning_window) const override;

 protected:
  ~SelectFileDialogZandex() override;
  void SelectFileImpl(Type type,
                      const std::u16string& title,
                      const base::FilePath& default_path,
                      const FileTypeInfo* file_types,
                      int file_type_index,
                      const base::FilePath::StringType& default_extension,
                      gfx::NativeWindow owning_window,
                      const GURL* caller) override;
  bool HasMultipleFileTypeChoicesImpl() override;

 private:
  void OnChosen(Type type, std::optional<std::vector<base::FilePath>> paths);

  int running_ = 0;
};

}  // namespace ui

#endif  // UI_SHELL_DIALOGS_SELECT_FILE_DIALOG_ZANDEX_H_
