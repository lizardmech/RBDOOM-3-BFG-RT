// SPDX-License-Identifier: GPL-3.0-or-later
// Narrow opt-in filesystem envelope for the single local level census.
#pragma once
#include <algorithm>
#include <cctype>
#include <filesystem>
#include <string>
#ifdef _WIN32
#include <windows.h>
#endif
namespace inventory_paths {
struct State {
  bool enabled = false;
  std::string assets, work, base, save;
  unsigned long long rejected = 0;
};
inline State state;
inline std::string Normalize(std::string s) {
  std::replace(s.begin(), s.end(), '\\', '/');
  std::transform(s.begin(), s.end(), s.begin(),
                 [](unsigned char c) { return char(std::tolower(c)); });
  while (s.size() > 3 && s.back() == '/')
    s.pop_back();
  return s;
}
inline bool Within(const std::string &p, const std::string &root) {
  return p == root ||
         (p.size() > root.size() && p.compare(0, root.size(), root) == 0 &&
          p[root.size()] == '/');
}
inline bool Components(const std::string &s, bool absolute) {
  if (s.empty() || s.find_first_of("<>\"|?*") != std::string::npos)
    return false;
  std::string t = s;
  std::replace(t.begin(), t.end(), '\\', '/');
  if (absolute) {
    if (t.size() < 4 || !std::isalpha((unsigned char)t[0]) || t[1] != ':' ||
        t[2] != '/')
      return false;
    t.erase(0, 3);
  } else if (t[0] == '/')
    return false;
  if (t.find(':') != std::string::npos)
    return false;
  size_t at = 0;
  while (at < t.size()) {
    const auto end = t.find('/', at);
    const auto c =
        Normalize(t.substr(at, end == std::string::npos ? end : end - at));
    if (c.empty() || c == "." || c == ".." || c.back() == '.' ||
        c.back() == ' ' || c.find_first_of("\r\n\t") != std::string::npos)
      return false;
    const auto stem = c.substr(0, c.find('.'));
    if (stem == "con" || stem == "prn" || stem == "aux" || stem == "nul" ||
        (stem.size() == 4 &&
         (stem.substr(0, 3) == "com" || stem.substr(0, 3) == "lpt") &&
         stem[3] >= '1' && stem[3] <= '9'))
      return false;
    if (end == std::string::npos)
      break;
    at = end + 1;
  }
  return true;
}
// Exact destinations for atomic replacement in the private PT editor profile.
// Keep the renderer map-key grammar and the filesystem allowlist in sync.
inline bool FixtureMapKey(const std::string &key) {
  return !key.empty() && key.size() <= 180 && key.back() != '/' &&
      key.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789_-/") == std::string::npos &&
      Components(key, false);
}
inline bool PtIndexRename(const std::string &base, const std::string &from, const std::string &to) {
  if (base != "fs_savepath") return false;
  if (to != "pt/materials/edits.txt" && to != "pt/materials/packages.txt" &&
      to != "pt/lights/presets.txt" && to != "pt/lights/dynamic.txt" && to != "pt/lights/effects.txt") {
    const std::string prefix = "pt/lights/";
    if (to.size() <= prefix.size()+3 || to.compare(0,prefix.size(),prefix) != 0 ||
        to.compare(to.size()-3,3,".v1") != 0 ||
        !FixtureMapKey(to.substr(prefix.size(),to.size()-prefix.size()-3))) return false;
  }
  const auto sibling = to + ".tmp-";
  if (from.compare(0,sibling.size(),sibling) != 0) return false;
  const auto digits = from.substr(sibling.size());
  const auto dash = digits.find('-');
  return dash != std::string::npos && dash > 0 && dash+1 < digits.size() &&
      digits.find('-',dash+1) == std::string::npos &&
      digits.find_first_not_of("0123456789-") == std::string::npos;
}
inline bool Physical(const std::string &path) {
  std::filesystem::path current;
  for (const auto &part : std::filesystem::path(path)) {
    current /= part;
#ifdef _WIN32
    const auto attr = GetFileAttributesW(current.c_str());
    if (attr == INVALID_FILE_ATTRIBUTES) {
      const auto e = GetLastError();
      if (e != ERROR_FILE_NOT_FOUND && e != ERROR_PATH_NOT_FOUND)
        return false;
    } else {
      if (attr & FILE_ATTRIBUTE_REPARSE_POINT)
        return false;
      if (!(attr & FILE_ATTRIBUTE_DIRECTORY)) {
        HANDLE h = CreateFileW(
            current.c_str(), FILE_READ_ATTRIBUTES,
            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
            OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
        if (h == INVALID_HANDLE_VALUE)
          return false;
        BY_HANDLE_FILE_INFORMATION info{};
        const bool ok = GetFileInformationByHandle(h, &info) != 0 &&
                        info.nNumberOfLinks == 1;
        CloseHandle(h);
        if (!ok)
          return false;
      }
    }
#else
    std::error_code e;
    const auto s = std::filesystem::symlink_status(current, e);
    if (std::filesystem::is_symlink(s))
      return false;
    if (std::filesystem::is_regular_file(s) &&
        std::filesystem::hard_link_count(current, e) != 1)
      return false;
#endif
  }
  return true;
}
inline bool Enabled() { return state.enabled; }
inline bool Relative(const char *p) {
  if (!state.enabled)
    return true;
  if (p && Components(p, false))
    return true;
  ++state.rejected;
  return false;
}
inline bool Write(const char *p) {
  if (!state.enabled)
    return true;
  if (p && Components(p, true) && Within(Normalize(p), state.work) &&
      !Within(Normalize(p), state.assets) && Physical(p))
    return true;
  ++state.rejected;
  return false;
}
inline std::string Configure(const char *assets, const char *work,
                             const char *base, const char *save,
                             const char *game = "", const char *gameBase = "") {
  state = {};
  if ((!assets || !*assets) && (!work || !*work))
    return {};
  if((game && *game) || (gameBase && *gameBase)) return "Inventory permits only the explicit base game; mod/escaping game paths rejected";
  if (!assets || !work || !base || !save || !Components(assets, true) ||
      !Components(work, true) || !Components(base, true) ||
      !Components(save, true))
    return "Inventory roots must be explicit absolute paths without "
           "escape/aliases";
  const auto a = Normalize(assets), w = Normalize(work), b = Normalize(base),
             s = Normalize(save);
  if (Within(a, w) || Within(w, a) || !Within(b, w) || !Within(s, w) ||
      Within(b, s) || Within(s, b) || b == w || s == w)
    return "Conflicting asset/work/base/save roots";
  if (!std::filesystem::is_directory(assets) ||
      !std::filesystem::is_directory(work) ||
      !std::filesystem::is_directory(base) ||
      !std::filesystem::is_directory(save) || !Physical(work) ||
      !Physical(base) || !Physical(save))
    return "Inventory output roots must already exist without reparse points "
           "or hardlinks";
  state = {true, a, w, b, s, 0};
  return {};
}
} // namespace inventory_paths
