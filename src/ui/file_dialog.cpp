#include "ui/file_dialog.h"

#ifdef _WIN32
#include <windows.h>
#include <shellapi.h>
#include <commdlg.h>
#include <shobjidl.h>
#pragma comment(lib, "comdlg32.lib")
#pragma comment(lib, "ole32.lib")
#endif

namespace palantir::ui {

#ifdef _WIN32
namespace {

std::wstring widen(const char* s) {
  const int n = MultiByteToWideChar(CP_UTF8, 0, s, -1, nullptr, 0);
  std::wstring w(static_cast<size_t>(n > 0 ? n - 1 : 0), L'\0');
  if (n > 1) MultiByteToWideChar(CP_UTF8, 0, s, -1, w.data(), n);
  return w;
}

// "Name (*.ext)\0*.ext\0All files\0*.*\0\0"
std::wstring makeFilter(const char* name, const char* ext) {
  std::wstring f = widen(name) + L" (*." + widen(ext) + L")";
  f.push_back(L'\0');
  f += L"*." + widen(ext);
  f.push_back(L'\0');
  f += L"All files";
  f.push_back(L'\0');
  f += L"*.*";
  f.push_back(L'\0');
  f.push_back(L'\0');
  return f;
}

}  // namespace

std::optional<std::filesystem::path> openFileDialog(const char* filterName, const char* extension) {
  wchar_t buf[MAX_PATH * 4] = {};
  const std::wstring filter = makeFilter(filterName, extension);
  OPENFILENAMEW ofn{};
  ofn.lStructSize = sizeof ofn;
  ofn.lpstrFilter = filter.c_str();
  ofn.lpstrFile = buf;
  ofn.nMaxFile = static_cast<DWORD>(std::size(buf));
  ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
  if (!GetOpenFileNameW(&ofn)) return std::nullopt;
  return std::filesystem::path(buf);
}

std::optional<std::filesystem::path> saveFileDialog(const char* filterName, const char* extension,
                                                    const std::filesystem::path& suggested) {
  wchar_t buf[MAX_PATH * 4] = {};
  const std::wstring s = suggested.wstring();
  wcsncpy_s(buf, s.c_str(), _TRUNCATE);
  const std::wstring filter = makeFilter(filterName, extension);
  const std::wstring ext = widen(extension);
  OPENFILENAMEW ofn{};
  ofn.lStructSize = sizeof ofn;
  ofn.lpstrFilter = filter.c_str();
  ofn.lpstrFile = buf;
  ofn.nMaxFile = static_cast<DWORD>(std::size(buf));
  ofn.lpstrDefExt = ext.c_str();
  ofn.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
  if (!GetSaveFileNameW(&ofn)) return std::nullopt;
  return std::filesystem::path(buf);
}
std::optional<std::filesystem::path> folderDialog(const char* title) {
  // COM is initialized here for this call (the app thread may not have done it).
  const HRESULT init = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
  std::optional<std::filesystem::path> result;
  IFileOpenDialog* dlg = nullptr;
  if (SUCCEEDED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dlg)))) {
    DWORD opts = 0;
    dlg->GetOptions(&opts);
    dlg->SetOptions(opts | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST);
    dlg->SetTitle(widen(title).c_str());
    if (SUCCEEDED(dlg->Show(GetActiveWindow()))) {
      IShellItem* item = nullptr;
      if (SUCCEEDED(dlg->GetResult(&item))) {
        PWSTR path = nullptr;
        if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path))) {
          result = std::filesystem::path(path);
          CoTaskMemFree(path);
        }
        item->Release();
      }
    }
    dlg->Release();
  }
  if (SUCCEEDED(init)) CoUninitialize();
  return result;
}

#else
std::optional<std::filesystem::path> folderDialog(const char*) { return std::nullopt; }
std::optional<std::filesystem::path> openFileDialog(const char*, const char*) { return std::nullopt; }
std::optional<std::filesystem::path> saveFileDialog(const char*, const char*, const std::filesystem::path&) {
  return std::nullopt;
}
#endif

void showInExplorer(const std::filesystem::path& path) {
#ifdef _WIN32
  ShellExecuteW(nullptr, L"open", path.wstring().c_str(), nullptr, nullptr, SW_SHOWNORMAL);
#else
  (void)path;
#endif
}

}  // namespace palantir::ui
