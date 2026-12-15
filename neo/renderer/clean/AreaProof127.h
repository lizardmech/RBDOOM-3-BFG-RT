// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "WarmTiming127.h"
#include <array>
#include <cstdint>
#include <string_view>

namespace renderer_clean::area_proof127 {
enum class Path { Reused, Initial, Witness, Direct, WitnessThenFull };
enum class Refusal { NoAuthority, Manager, Source, Binding, FpOrTest, Count };

inline int Number(const char* name) noexcept {
  if (!name) return -1;
  const char* digit=name;
  for(const char letter: std::string_view("_area")) if(*digit++!=letter)return -1;
  if (*digit < '0' || *digit > '9' || (*digit == '0' && digit[1])) return -1;
  unsigned value = 0;
  do {
    value = value * 10 + unsigned(*digit++ - '0');
    if (value >= 128) return -1;
  } while (*digit >= '0' && *digit <= '9');
  return *digit ? -1 : int(value);
}

struct Site {
  std::array<uint64_t,2> seen{}, reusedMask{};
  std::array<uint64_t,size_t(Refusal::Count)> refused{};
  uint64_t calls=0, reused=0, initial=0, witness=0, direct=0, retry=0, failed=0;
  uint64_t domainBytes=0, reusedBytes=0, reusedIndices=0, requested=0;

  void Note(unsigned area, Path path, bool success, Refusal why, uint64_t bytes,
            uint64_t indices, uint64_t witnessBytes) noexcept {
    const auto bit = uint64_t(1) << (area % 64);
    seen[area/64] |= bit;
    ++calls;
    failed += !success;
    domainBytes += bytes;
    requested += witnessBytes;
    switch (path) {
      case Path::Reused:
        ++reused; reusedBytes += bytes; reusedIndices += indices;
        reusedMask[area/64] |= bit;
        return;
      case Path::Initial: ++initial; return;
      case Path::Witness: ++witness; break;
      case Path::Direct: ++direct; break;
      case Path::WitnessThenFull: ++retry; break;
    }
    ++refused[size_t(why)];
  }
};

struct Row {
  uint64_t frame=0, begin=0, unknown=0;
  warm_timing::Root root{};
  Site sites[2]{};
};
template<size_t Capacity> struct Rows {
  std::array<Row,Capacity> rows{};
  Row pending{};
  size_t count=0;
  uint64_t overflow=0, missing=0, unknown=0, failedFrames=0;
  bool open=false;

  void Begin(uint64_t frame) noexcept {
    if (open) ++missing;
    pending = {};
    pending.frame = frame;
    open = true;
  }
  void Close(uint64_t frame, const warm_timing::Front* front, bool failedInWindow) noexcept {
    if (failedInWindow) ++failedFrames;
    if (front) {
      if (!open || !frame || frame != pending.frame || front->frame != frame) ++missing;
      else if (count == Capacity) ++overflow;
      else {
        pending.begin = front->begin;
        pending.root = front->root;
        unknown += pending.unknown;
        rows[count++] = pending;
      }
    }
    open = false;
  }
};
constexpr unsigned Capacity=2048;
using Session=Rows<Capacity>;
inline thread_local Session* active = nullptr;
} // namespace renderer_clean::area_proof127
