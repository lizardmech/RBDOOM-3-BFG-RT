// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <algorithm>
#include <charconv>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace renderer_clean {

struct CardParticleStage {
  std::string_view particle;
  int ordinal = -1;
};

class TransientCardViewPolicy {
  struct Rule {
    std::string material, particle;
    int ordinal = -1;
  };
  std::vector<Rule> rules;

  static constexpr char LowerAscii(char ch) {
    return ch >= 'A' && ch <= 'Z' ? char(ch + ('a' - 'A')) : ch;
  }

  static bool NormalizeName(std::string &name) {
    if (name.empty() || name.size() > 255 || name.find("..") != std::string::npos) return false;
    for (auto &ch : name) {
      ch = LowerAscii(ch);
      if (!(ch >= 'a' && ch <= 'z') && !(ch >= '0' && ch <= '9') &&
          ch != '/' && ch != '_' && ch != '-' && ch != '.') return false;
    }
    return true;
  }

  static bool Matches(std::string_view key, std::string_view name) {
    return key.size() == name.size() && std::equal(key.begin(), key.end(), name.begin(),
        [](char lower, char ch) { return lower == LowerAscii(ch); });
  }

public:
  static constexpr char Path[] = "pt/effects/card-view.v1";

  bool Read(std::istream &input) {
    rules.clear();
    std::vector<Rule> parsed;
    std::string line;
    while (std::getline(input, line)) {
      if (const auto comment = line.find('#'); comment != std::string::npos) line.resize(comment);
      std::istringstream row(line);
      std::string op, extra;
      Rule entry;
      if (!(row >> op)) continue;
      if (op == "glow") {
        std::string ordinal;
        if (!(row >> entry.particle >> ordinal) || !NormalizeName(entry.particle)) return false;
        const auto *end = ordinal.data() + ordinal.size();
        const auto index = std::from_chars(ordinal.data(), end, entry.ordinal);
        if (index.ec != std::errc{} || index.ptr != end || entry.ordinal < 0) return false;
      } else if (op != "native") {
        return false;
      }
      if (!(row >> entry.material) || !NormalizeName(entry.material) || (row >> extra) ||
          parsed.size() == 256 || std::any_of(parsed.begin(), parsed.end(), [&](const Rule &other) {
            return other.material == entry.material && other.particle == entry.particle &&
                other.ordinal == entry.ordinal;
          })) return false;
      parsed.push_back(std::move(entry));
    }
    if (input.bad() || parsed.empty()) return false;
    rules = std::move(parsed);
    return true;
  }

  // Called only for supported additive color stages. A missing policy keeps native gain.
  bool Calibrate(std::string_view material, CardParticleStage source) const {
    if (rules.empty()) return false;
    bool glow = true;
    for (const auto &entry : rules) {
      if (!Matches(entry.material, material)) continue;
      if (entry.particle.empty()) glow = false;
      else if (source.ordinal == entry.ordinal && Matches(entry.particle, source.particle)) return true;
    }
    return glow;
  }
};

} // namespace renderer_clean
