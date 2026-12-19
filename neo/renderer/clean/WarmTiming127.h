// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <array>
#include <cmath>
#include <cstdint>
#include <limits>

namespace renderer_clean::warm_timing {

using Tick = uint64_t;

struct Root {
  uint64_t world = 0, config = 0, history = 0, root = 0, membership = 0;
};

struct Interval {
  Tick first = 0, last = 0, ticks = 0;
  unsigned calls = 0;

  void Add(Tick begin, Tick end) noexcept {
    if (!begin || end < begin) return;
    if (!calls) first = begin;
    last = end;
    ticks += end - begin;
    ++calls;
  }
};

struct Front {
  Root root;
  uint64_t frame = 0, endImplUs = 0;
  Tick begin = 0, end = 0;
  Interval reporting, queue;
};

enum class Phase { Fetch, AcquireSlot, AcquireImage, Present, PresentWait, Count };
enum class GpuState { NotIssued, Open, Pending, Valid, Missing, Stale, Invalid };

struct TimerToken {
  uint64_t frame = 0, generation = 0;
  unsigned slot = 0;
  uint32_t row = 0; // Recorder index plus one. Never serialized.
};

// The spatial dispatch includes presentation and is nested in reuse.
constexpr unsigned CompiledGpuPassCount = 7;
struct CaptureSlices {
  uint64_t posed=0, projected=0, screens=0, cards=0, lights=0, effectLights=0;
  uint32_t effectCount=0, cardDraws=0;
};
struct Backend {
  uint64_t frame = 0, serial = 0;
  Tick begin = 0, submitted = 0;
  Root root;
  uint64_t captureUs = 0, recordUs = 0, submitUs = 0;
  bool captureProfile = false;
  CaptureSlices slices;
  std::array<Interval, static_cast<unsigned>(Phase::Count)> spans{};
  unsigned rebuilds = 0, acquireResults = 0, presentResults = 0;
  int firstAcquireResult = 0, acquireResult = 0, presentResult = 0;
  TimerToken timer;
  GpuState gpuState = GpuState::NotIssued;
  Tick gpuReadQpc = 0;
  uint64_t gpuReadFrame = 0;
  double gpuUs = 0;
  std::array<double, CompiledGpuPassCount> compiledGpuUs{{-1, -1, -1, -1, -1, -1, -1}};
};

// Pure value recorder, with monotonic frame and query identities supplied by
// this owner. Runtime hooks use only the joined main thread (com_smp=0).
template <unsigned Capacity, unsigned TimerSlots>
struct Recorder {
  std::array<Front, Capacity> frontend{};
  std::array<Backend, Capacity> backend{};
  unsigned frontCount = 0, backCount = 0;
  uint64_t frontOverflow = 0, backOverflow = 0, staleTimers = 0, missingTimers = 0;
  Tick anchor = 0, frequency = 0, from = 0, until = 0, drainUntil = 0;
  Root anchorRoot;
  uint64_t anchorSerial = 0, anchorFrame = 0;
  uint64_t backendSequence = 0, timerGeneration = 0;
  std::array<TimerToken, TimerSlots> slots{};
  uint32_t recording = 0, pendingPresent = 0, presenting = 0;

  bool Arm(Tick now, Tick hz, Root root, uint64_t serial, bool immediate=false) noexcept {
    if (anchor || !now || !hz || hz > ((std::numeric_limits<Tick>::max)() - now) / 14
        || !serial || !backendSequence) return false;
    anchor = now;
    frequency = hz;
    from = immediate ? now : now + 3 * hz;
    until = now + 13 * hz;
    drainUntil = now + 14 * hz;
    anchorRoot = root;
    anchorSerial = serial;
    anchorFrame = backendSequence;
    return true;
  }

  bool InWindow(Tick now) const noexcept { return anchor && now >= from && now < until; }

  void BeginBackend(Tick now) noexcept {
    ++backendSequence;
    recording = 0;
    if (!InWindow(now)) return;
    if (backCount == Capacity) {
      ++backOverflow;
      return;
    }
    auto &row = backend[backCount++];
    row.frame = backendSequence;
    row.begin = now;
    recording = backCount;
  }

  void AddFront(const Front &row) noexcept {
    if (!InWindow(row.begin)) return;
    if (frontCount < Capacity) frontend[frontCount++] = row;
    else ++frontOverflow;
  }

  Backend *At(uint32_t row) noexcept { return row && row <= backCount ? &backend[row - 1] : nullptr; }

  void FinishBackend() noexcept {
    pendingPresent = recording;
    recording = 0;
  }
  void BeginPresent() noexcept {
    presenting = pendingPresent;
    pendingPresent = 0;
  }
  void FinishPresent() noexcept { presenting = 0; }

  Backend *For(Phase phase) noexcept {
    return At(phase == Phase::Present || phase == Phase::PresentWait ? presenting : recording);
  }

  bool Matches(const Backend &row, TimerToken token) const noexcept {
    return row.frame == token.frame && row.timer.generation == token.generation && row.timer.slot == token.slot;
  }

  void OpenTimer(unsigned slot) noexcept {
    if (slot >= TimerSlots) return;
    if (const auto stale = slots[slot]; stale.row) {
      if (auto *row = At(stale.row); row && Matches(*row, stale)) row->gpuState = GpuState::Stale;
      ++staleTimers;
    }
    slots[slot] = {};
    if (auto *row = At(recording)) {
      row->timer = slots[slot] = {row->frame, ++timerGeneration, slot, recording};
      row->gpuState = GpuState::Open;
    }
  }

  void CloseTimer(unsigned slot) noexcept {
    if (slot >= TimerSlots) return;
    const auto token = slots[slot];
    if (auto *row = At(token.row); row && Matches(*row, token)) {
      if (token.row == recording && row->gpuState == GpuState::Open) row->gpuState = GpuState::Pending;
      else {
        row->gpuState = GpuState::Stale;
        slots[slot] = {};
        ++staleTimers;
      }
    }
  }

  void ReadTimer(unsigned slot, bool hadResult, double usec, Tick now) noexcept {
    if (slot >= TimerSlots) return;
    const auto token = slots[slot];
    slots[slot] = {};
    auto *row = At(token.row);
    if (!row) return; // Timestamp belongs to an unselected frame.
    if (!Matches(*row, token)) {
      ++staleTimers;
      return;
    }
    row->gpuReadFrame = backendSequence;
    row->gpuReadQpc = now;
    if (!hadResult) {
      row->gpuState = GpuState::Missing;
      ++missingTimers;
    } else if (row->gpuState != GpuState::Pending || backendSequence <= token.frame) {
      row->gpuState = GpuState::Stale;
      ++staleTimers;
    } else if (!now || !std::isfinite(usec) || usec <= 0.0) {
      row->gpuState = GpuState::Invalid;
    } else {
      row->gpuUs = usec;
      row->gpuState = GpuState::Valid;
    }
  }

  void SealTimers() noexcept {
    for (unsigned slot = 0; slot < TimerSlots; ++slot) {
      const auto token = slots[slot];
      slots[slot] = {};
      if (auto *row = At(token.row); row && Matches(*row, token)) {
        row->gpuState = GpuState::Missing;
        ++missingTimers;
      }
    }
  }
};

// Fixed storage. Reservation does no formatting, I/O or allocation.
template <typename Row, unsigned Capacity>
class DeferredReports {
  std::array<Row, Capacity> rows{};
  unsigned used = 0;
  uint64_t overflow = 0;
  bool drained = false;
public:
  Row *Reserve() noexcept {
    if (drained || used == Capacity) {
      ++overflow;
      return nullptr;
    }
    return &rows[used++];
  }
  unsigned Size() const noexcept { return used; }
  uint64_t Overflow() const noexcept { return overflow; }
  template <typename Emit>
  unsigned Drain(Emit emit) noexcept {
    if (drained) return 0;
    drained = true;
    for (unsigned i = 0; i < used; ++i) emit(rows[i]);
    return used;
  }
};

struct ReportDrain {
  unsigned capacity, scheduled;
  uint64_t overflow, synchronousExceptions;
  unsigned emitted;
};

bool DeferRoutineReports() noexcept;
bool AreaFailureInWindow() noexcept;
ReportDrain DrainRoutineReports(bool elapsed) noexcept;

Tick Clock() noexcept;
struct EmissionSample {
  Root attempted{}, previous{};
  uint64_t previousSerial=0, currentCount=0, previousCount=0, begin=0, end=0;
  unsigned calls=0, mode=0;
  bool exact=false, packed=false;
};
int EmissionMeasurementMode() noexcept;
EmissionSample *EmissionForBackend() noexcept;
struct QuotaSample {
  Tick begin=0, end=0;
  unsigned calls=0, route=0;
};
QuotaSample *QuotaForBackend() noexcept;
void Arm(Root root, uint64_t serial, bool immediate=false) noexcept;
bool BeginFront(Front &row, Root root, uint64_t frame) noexcept;
void EndFront(const Front &row) noexcept;
void BeginBackend() noexcept;
void Commit(Root root, uint64_t serial, uint64_t captureUs, uint64_t recordUs,
            uint64_t submitUs, bool captureProfile, CaptureSlices slices) noexcept;
void FinishBackend() noexcept;
void BeginPresent() noexcept;
void FinishPresent();
bool CompiledGpuPassConfigured() noexcept;
bool RecordCompiledGpuPasses() noexcept;
void ReadCompiledGpuPass(unsigned slot, unsigned pass, double usec) noexcept;
void OpenTimer(unsigned slot) noexcept;
void CloseTimer(unsigned slot) noexcept;
void ReadTimer(unsigned slot, bool hadResult, double usec) noexcept;
void AcquireResult(int result) noexcept;
void PresentResult(int result) noexcept;
void SwapchainRebuild() noexcept;
void Shutdown();

class FrontSpan {
  Interval *interval;
  Tick start;
public:
  explicit FrontSpan(Interval *target) noexcept : interval(target), start(target ? Clock() : 0) {}
  ~FrontSpan() { if (start) interval->Add(start, Clock()); }
};

class BackendSpan {
  Interval *interval;
  Tick start;
public:
  explicit BackendSpan(Phase phase) noexcept;
  ~BackendSpan() { if (start) interval->Add(start, Clock()); }
};

} // namespace renderer_clean::warm_timing
