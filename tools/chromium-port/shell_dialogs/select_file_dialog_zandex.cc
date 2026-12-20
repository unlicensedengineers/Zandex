// Zandex: see select_file_dialog_zandex.h.
#include "ui/shell_dialogs/select_file_dialog_zandex.h"

#include "base/command_line.h"
#include "base/functional/bind.h"
#include "base/logging.h"
#include "base/process/launch.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/string_split.h"
#include "base/strings/utf_string_conversions.h"
#include "base/task/thread_pool.h"
#include "ui/shell_dialogs/select_file_policy.h"
#include "ui/shell_dialogs/selected_file_info.h"
#include "url/gurl.h"

namespace ui {

namespace {
constexpr char kChooser[] = "/bin/file-chooser";
}

ZandexChooserRequest::ZandexChooserRequest() = default;
ZandexChooserRequest::ZandexChooserRequest(const ZandexChooserRequest&) =
    default;
ZandexChooserRequest::~ZandexChooserRequest() = default;

std::optional<std::vector<base::FilePath>> RunZandexFileChooser(
    const ZandexChooserRequest& request) {
  std::vector<std::string> argv = {kChooser};
  switch (request.mode) {
    case ZandexChooserRequest::Mode::kOpen:
      argv.push_back("open");
      break;
    case ZandexChooserRequest::Mode::kSave:
      argv.push_back("save");
      break;
    case ZandexChooserRequest::Mode::kFolder:
      argv.push_back("folder");
      break;
  }
  if (request.multiple)
    argv.push_back("--multiple");
  if (request.hidden)
    argv.push_back("--hidden");
  if (!request.confirm_overwrite)
    argv.push_back("--no-confirm");
  if (!request.create_folders)
    argv.push_back("--no-create");
  if (!request.title.empty()) {
    argv.push_back("--title");
    argv.push_back(request.title);
  }
  if (!request.button.empty()) {
    argv.push_back("--button");
    argv.push_back(request.button);
  }
  if (!request.path.empty()) {
    argv.push_back("--path");
    argv.push_back(request.path.value());
  }
  for (const auto& [name, extensions] : request.filters) {
    std::string spec = name.empty() ? "Files" : name;
    for (char& c : spec) {
      if (c == '|')
        c = '/';
    }
    spec += '|';
    for (size_t i = 0; i < extensions.size(); ++i) {
      if (i)
        spec += ',';
      spec += extensions[i];
    }
    argv.push_back("--filter");
    argv.push_back(spec);
  }
  if (request.filter_index > 0) {
    argv.push_back("--filter-index");
    argv.push_back(base::NumberToString(request.filter_index));
  }

  std::string output;
  int exit_code = -1;
  if (!base::GetAppOutputWithExitCode(argv, &output, &exit_code)) {
    LOG(ERROR) << "zandex: could not run " << kChooser;
    return std::nullopt;
  }
  if (exit_code != 0)
    return std::nullopt;
  std::vector<base::FilePath> paths;
  for (const std::string& line : base::SplitString(
           output, "\n", base::TRIM_WHITESPACE, base::SPLIT_WANT_NONEMPTY)) {
    paths.emplace_back(line);
  }
  if (paths.empty())
    return std::nullopt;
  return paths;
}

SelectFileDialogZandex::SelectFileDialogZandex(
    Listener* listener,
    std::unique_ptr<SelectFilePolicy> policy)
    : SelectFileDialogLinux(listener, std::move(policy)) {}

SelectFileDialogZandex::~SelectFileDialogZandex() = default;

bool SelectFileDialogZandex::IsRunning(gfx::NativeWindow) const {
  return running_ > 0;
}

bool SelectFileDialogZandex::HasMultipleFileTypeChoicesImpl() {
  return file_types().extensions.size() > 1;
}

void SelectFileDialogZandex::SelectFileImpl(
    Type type,
    const std::u16string& title,
    const base::FilePath& default_path,
    const FileTypeInfo* file_types,
    int file_type_index,
    const base::FilePath::StringType& default_extension,
    gfx::NativeWindow owning_window,
    const GURL* caller) {
  set_type(type);
  if (file_types)
    set_file_types(*file_types);
  set_file_type_index(file_type_index);

  ZandexChooserRequest request;
  switch (type) {
    case SELECT_FOLDER:
    case SELECT_UPLOAD_FOLDER:
      request.mode = ZandexChooserRequest::Mode::kFolder;
      break;
    case SELECT_EXISTING_FOLDER:
      request.mode = ZandexChooserRequest::Mode::kFolder;
      request.create_folders = false;
      break;
    case SELECT_SAVEAS_FILE:
      request.mode = ZandexChooserRequest::Mode::kSave;
      // Electron's SelectFileDialogLinux has the dialog options of its
      // dialog.showSaveDialog (patched in); Chromium's has neither.
      request.confirm_overwrite = [](auto* self) {
        if constexpr (requires { self->show_overwrite_confirmation(); }) {
          return self->show_overwrite_confirmation();
        } else {
          return true;
        }
      }(this);
      break;
    case SELECT_OPEN_MULTI_FILE:
      request.multiple = true;
      [[fallthrough]];
    default:
      request.mode = ZandexChooserRequest::Mode::kOpen;
      break;
  }
  request.title = base::UTF16ToUTF8(title);
  request.button = [](auto* self) -> std::string {
    if constexpr (requires { self->button_label(); }) {
      return self->button_label();
    } else {
      return std::string();
    }
  }(this);
  request.path = default_path;
  if (request.path.empty()) {
    const base::FilePath* last = type == SELECT_SAVEAS_FILE
                                     ? last_saved_path()
                                     : last_opened_path();
    if (last && !last->empty())
      request.path = *last;
  } else if (!request.path.IsAbsolute() && type == SELECT_SAVEAS_FILE) {
    const base::FilePath* last = last_saved_path();
    if (last && !last->empty())
      request.path = last->Append(request.path);
  }
  const FileTypeInfo& info = this->file_types();
  for (size_t i = 0; i < info.extensions.size(); ++i) {
    std::string name;
    if (i < info.extension_description_overrides.size())
      name = base::UTF16ToUTF8(info.extension_description_overrides[i]);
    if (name.empty() && !info.extensions[i].empty()) {
      for (size_t e = 0; e < info.extensions[i].size(); ++e)
        name += (e ? ", ." : ".") + info.extensions[i][e];
      name += " files";
    }
    request.filters.emplace_back(name, info.extensions[i]);
  }
  if (info.include_all_files && !request.filters.empty())
    request.filters.emplace_back("All files",
                                 std::vector<std::string>{"*"});
  request.filter_index = file_type_index > 0 ? file_type_index - 1 : 0;

  ++running_;
  base::ThreadPool::PostTaskAndReplyWithResult(
      FROM_HERE, {base::MayBlock(), base::TaskPriority::USER_BLOCKING},
      base::BindOnce(&RunZandexFileChooser, request),
      base::BindOnce(&SelectFileDialogZandex::OnChosen,
                     scoped_refptr<SelectFileDialogZandex>(this), type));
}

void SelectFileDialogZandex::OnChosen(
    Type type,
    std::optional<std::vector<base::FilePath>> paths) {
  --running_;
  if (!listener_)
    return;
  if (!paths) {
    listener_->FileSelectionCanceled();
    return;
  }
  if (type == SELECT_SAVEAS_FILE)
    set_last_saved_path(paths->front().DirName());
  else if (type == SELECT_OPEN_FILE || type == SELECT_OPEN_MULTI_FILE)
    set_last_opened_path(paths->front().DirName());
  if (type == SELECT_OPEN_MULTI_FILE) {
    std::vector<SelectedFileInfo> files;
    for (const base::FilePath& path : *paths)
      files.emplace_back(path);
    listener_->MultiFilesSelected(files);
    return;
  }
  listener_->FileSelected(SelectedFileInfo(paths->front()),
                          static_cast<int>(file_type_index()));
}

}  // namespace ui
