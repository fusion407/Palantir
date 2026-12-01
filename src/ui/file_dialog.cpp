#include "ui/file_dialog.h"

#ifdef _WIN32
#include <windows.h>
#include <commdlg.h>
#pragma comment(lib, "comdlg32.lib")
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
#else
std::optional<std::filesystem::path> openFileDialog(const char*, const char*) { return std::nullopt; }
std::optional<std::filesystem::path> saveFileDialog(const char*, const char*, const std::filesystem::path&) {
  return std::nullopt;
}
#endif

}  // namespace palantir::ui
