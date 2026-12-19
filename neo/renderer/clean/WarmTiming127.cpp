// SPDX-License-Identifier: GPL-3.0-or-later
#include "../../idlib/precompiled.h"
#pragma hdrstop
#include "../../framework/InventoryPaths.h"
#include "WarmTiming127.h"
#include "AreaProof127.h"
#include "CaptureDiagnostic127.h"
#include "PortalEligibility127.h"

#include <algorithm>

#include <cstdio>

namespace renderer_clean::warm_timing {
namespace {

idCVar r_cleanWarmTiming127("r_cleanWarmTiming127", "0",
    CVAR_RENDERER | CVAR_INIT | CVAR_BOOL,
    "Record one bounded warm Stage127 timing sample in an isolated save directory");
idCVar r_cleanWarmDeferReports127("r_cleanWarmDeferReports127", "0",
    CVAR_RENDERER | CVAR_INIT | CVAR_BOOL,
    "Defer successful routine geometry and registration diagnostics during the warm timing window");
idCVar r_cleanWarmCaptureDiagnosis127("r_cleanWarmCaptureDiagnosis127", "0",
    CVAR_RENDERER | CVAR_INIT | CVAR_BOOL,
    "Record one bounded retained-capture decision and fallback-census summary");
idCVar r_cleanCompiledGpuBreakdown("r_cleanCompiledGpuBreakdown", "0",
    CVAR_RENDERER | CVAR_INIT | CVAR_BOOL,
    "Include compiled scene GPU pass durations in the private warm timing receipt");
constexpr unsigned Capacity = 2048;
idCVar r_cleanEmissionMeasure127("r_cleanEmissionMeasure127","0", CVAR_RENDERER | CVAR_INIT | CVAR_INTEGER,
    "Warm emission measurement: 0 disabled, 1 checked, 2 ordinal proof",0,2);
std::array<EmissionSample,Capacity> emissionSamples{};
std::array<QuotaSample,Capacity> quotaSamples{};
idCVar r_cleanWarmAreaProof127("r_cleanWarmAreaProof127","0",CVAR_RENDERER | CVAR_INIT | CVAR_BOOL,
    "Count geometry proof outcomes for numbered static map areas in the warm timing window");
area_proof127::Session areaProof;
namespace diagnosis = renderer_clean::capture_diagnostic127;
diagnosis::Session captureDiagnosis;
namespace eligibility = renderer_clean::portal_eligibility127;
eligibility::Session portalEligibility;
static_assert(NUM_FRAME_DATA >= 1 && NUM_FRAME_DATA <= 16);
Recorder<Capacity, NUM_FRAME_DATA> recorder;
bool dumped = false;
bool deferRoutineReports = false;
bool clockFailed = false;

bool Ready() noexcept {
  // Stage127's connected renderer accepts only the joined foreground path.
  return recorder.anchor && !dumped && idLib::IsMainThread();
}

unsigned long long U64(uint64_t value) noexcept { return value; }

const char *GpuStatus(GpuState state) noexcept {
  switch (state) {
    case GpuState::NotIssued: return "not_issued";
    case GpuState::Open: return "open";
    case GpuState::Pending: return "pending";
    case GpuState::Valid: return "valid";
    case GpuState::Missing: return "missing";
    case GpuState::Stale: return "stale";
    case GpuState::Invalid: return "invalid";
  }
  return "invalid";
}

struct Output {
  idFile &file;
  bool ok = true;

  template <typename... Args>
  void Line(const char *format, Args... args) {
    if (!ok) return;
    char buffer[2048];
    const int size = std::snprintf(buffer, sizeof(buffer), format, args...);
    ok = size > 0 && size < int(sizeof(buffer)) && file.Write(buffer, size) == size;
  }
};

void WriteCensus(Output &out, const char *route, diagnosis::Census &census) {
  const auto first = census.ticks.begin();
  const auto last = first + census.timed;
  std::sort(first, last);
  uint64_t total = 0;
  for (auto it = first; it != last; ++it) total += *it;
  const unsigned count = census.timed;
  const uint64_t median = count ? first[(count - 1) / 2] +
      (first[count / 2] - first[(count - 1) / 2]) / 2 : 0;
  const uint64_t p95 = count ? first[(95 * count + 99) / 100 - 1] : 0;
  out.Line("{\"type\":\"census\",\"route\":\"%s\",\"loops\":%llu,\"complete\":%llu,"
           "\"visited_slots\":%llu,\"live_entities\":%llu,\"producer_classified_slots\":%llu,\"unclosed_slots\":%llu,"
           "\"timed\":%u,\"invalid_clock\":%llu,\"outside_window\":%llu,"
           "\"total_ticks\":%llu,\"median_ticks\":%llu,\"p95_ticks\":%llu,\"max_ticks\":%llu}\n",
           route, U64(census.loops), U64(census.complete), U64(census.slots), U64(census.liveEntities),
           U64(census.classifiedSlots), U64(census.unclosedSlots), count, U64(census.invalidClock),
           U64(census.outsideWindow), U64(total), U64(median), U64(p95), U64(count ? last[-1] : 0));
}

void WriteCaptureDiagnosis() {
  idFile *file = fileSystem->OpenFileWrite("clean-warm-capture127.jsonl", "fs_savepath");
  if (!file) {
    common->Printf("Warm Stage127 capture diagnosis could not open the isolated save file\n");
    return;
  }
  Output out{*file};
  const auto &a = recorder.anchorRoot;
  out.Line("{\"type\":\"header\",\"schema\":1,\"capacity_per_site\":%u,\"frequency\":%llu,"
           "\"anchor_qpc\":%llu,\"window_from_qpc\":%llu,\"window_until_qpc\":%llu,"
           "\"anchor_root\":[%llu,%llu,%llu,%llu,%llu],\"anchor_serial\":%llu}\n",
           diagnosis::Capacity, U64(recorder.frequency), U64(recorder.anchor), U64(recorder.from),
           U64(recorder.until), U64(a.world), U64(a.config), U64(a.history), U64(a.root),
           U64(a.membership), U64(recorder.anchorSerial));
  const char *sites[] = {"preparation_guard", "capture"};
  for (unsigned site = 0; site < captureDiagnosis.sites.size(); ++site) {
    const auto &counts = captureDiagnosis.sites[site];
    out.Line("{\"type\":\"site\",\"site\":\"%s\",\"sampled\":%llu,\"omitted\":%llu,"
             "\"producer_profile_enabled\":%llu,\"profile_portal_non_full_map\":%llu}\n",
             sites[site], U64(counts.sampled), U64(counts.omitted), U64(counts.profileEnabled),
             U64(counts.profileNonFullMap));
    for (unsigned reason = 0; reason < counts.outcomes.size(); ++reason)
      out.Line("{\"type\":\"outcome\",\"reason\":\"%s\",\"count\":%llu}\n",
               diagnosis::ReasonNames[reason], U64(counts.outcomes[reason]));
    for (unsigned i = diagnosis::FirstCheck; i < diagnosis::AfterChecks; ++i) {
      const auto check = counts.Check(i);
      out.Line("{\"type\":\"check\",\"condition\":\"%s\",\"evaluated\":%llu,\"passed\":%llu,"
               "\"failed\":%llu,\"not_evaluated\":%llu}\n", diagnosis::ReasonNames[i],
               U64(check.evaluated), U64(check.passed), U64(check.failed), U64(check.notEvaluated));
    }
  }
  auto &capture = captureDiagnosis.sites[static_cast<unsigned>(diagnosis::Site::Capture)];
  WriteCensus(out, "fallback", capture.fallback);
  WriteCensus(out, "fast", capture.fast);
  out.Line("{\"type\":\"end\"}\n");
  fileSystem->CloseFile(file);
  if (!out.ok) common->Printf("Warm Stage127 capture diagnosis did not finish writing\n");
}

void WritePortalEligibility() {
  idFile *file = fileSystem->OpenFileWrite("clean-warm-portal-eligibility127.jsonl", "fs_savepath");
  if (!file) {
    common->Printf("Warm Stage127 portal eligibility could not open the isolated save file\n");
    return;
  }
  Output out{*file};
  const auto &a = recorder.anchorRoot;
  const auto &s = portalEligibility;
  out.Line("{\"type\":\"header\",\"schema\":1,\"root_capacity\":2,\"slot_capacity\":%u,\"frequency\":%llu,"
           "\"anchor_qpc\":%llu,\"window_from_qpc\":%llu,\"window_until_qpc\":%llu,"
           "\"anchor_root\":[%llu,%llu,%llu,%llu,%llu],\"anchor_serial\":%llu}\n",
           eligibility::MaxSlots, U64(recorder.frequency), U64(recorder.anchor), U64(s.from), U64(s.until),
           U64(a.world), U64(a.config), U64(a.history), U64(a.root), U64(a.membership), U64(recorder.anchorSerial));
  out.Line("{\"type\":\"window\",\"applied\":%llu,\"candidate_enabled_applied\":%llu,\"fast_applied\":%llu,"
           "\"zero_admitted\":%llu,\"admitted_sum\":%llu,\"admitted_min\":%llu,\"admitted_max\":%llu,"
           "\"invalid_clock\":%llu}\n", U64(s.applied), U64(s.enabledApplied), U64(s.fastApplied),
           U64(s.zeroAdmitted), U64(s.admittedSum), U64(s.admittedMin), U64(s.admittedMax), U64(s.invalidClock));
  auto b=[](bool value){return value?"true":"false";};
  for(unsigned half=0;half<s.roots.size();++half) {
    const auto &r=s.roots[half];
    const auto &k=r.stamp;
    out.Line("{\"type\":\"root\",\"half\":%u,\"stamp\":[%llu,%llu,%llu,%llu,%llu],\"qpc\":%llu,"
             "\"candidate_enabled\":%s,\"producer_enabled\":%s,\"fast\":%s,\"applied\":%s,"
             "\"certified_members\":%llu,\"applied_factory_root\":%llu}\n",half,
             U64(k.world), U64(k.config), U64(k.history), U64(k.root), U64(k.membership), U64(r.qpc),
             b(r.candidateEnabled), b(r.producerEnabled), b(r.fast), b(r.applied), U64(r.admitted), U64(r.factoryRoot));
    std::array<bool,eligibility::MaxSlots> sources{}, recipes{};
    uint64_t owners=0, uniqueSources=0, uniqueRecipes=0, bindingOrdinals=0, indexOverflow=0;
    for(const auto &v:r.owner)if(v.handle.generation) {
      ++owners;
      if(v.sourceIndex<eligibility::MaxSlots) {
        if(!sources[v.sourceIndex]){sources[v.sourceIndex]=true;++uniqueSources;}
      } else if(v.sourceIndex!=UINT32_MAX)++indexOverflow;
      if(!v.local && v.recipeIndex<eligibility::MaxSlots) {
        if(!recipes[v.recipeIndex]){recipes[v.recipeIndex]=true;++uniqueRecipes;bindingOrdinals+=v.ordinalCount;}
      } else if(!v.local && v.recipeIndex!=UINT32_MAX)++indexOverflow;
      out.Line("{\"type\":\"owner\",\"handle\":[%llu,%u,%llu],\"source\":[%llu,%llu,%llu],"
               "\"outcome\":%u,\"source_index\":%u,\"mesh\":[%llu,%u,%u,%u],"
               "\"recipe_index\":%u,\"local\":%s,\"ordinal_count\":%u,"
               "\"bindings\":[%llu,%u,%u,%u,%llu,%llu,%s],\"instance\":[%llu,%u,%llu]}\n",
               U64(v.handle.world),v.handle.slot,U64(v.handle.generation),U64(v.source.asset),U64(v.source.reload),
               U64(v.source.topology),unsigned(v.outcome),v.sourceIndex,U64(v.mesh.root),unsigned(v.mesh.result),
               unsigned(v.mesh.writerRoute),unsigned(v.mesh.origin),v.recipeIndex,b(v.local),v.ordinalCount,
               U64(v.bindings.root),unsigned(v.bindings.result),v.bindings.evaluated,v.bindings.witnessOrdinal,
               U64(v.bindings.material),U64(v.bindings.version),b(v.bindings.witnessOmitted),
               U64(v.instanceRoot),unsigned(v.writerRoute),U64(v.inputRevision));
    }
    for(const auto &v:r.lookup)if(v.result!=eligibility::Lookup::NotVisited)
      out.Line("{\"type\":\"lookup\",\"handle\":[%llu,%u,%llu],\"source\":[%llu,%llu,%llu],"
               "\"factory_root\":%llu,\"recipe_index\":%u,\"outcome\":%u,\"matched_ordinals\":%u}\n",
               U64(v.handle.world),v.handle.slot,U64(v.handle.generation),U64(v.source.asset),U64(v.source.reload),
               U64(v.source.topology),U64(v.factoryRoot),v.recipeIndex,unsigned(v.result),v.ordinals);
    out.Line("{\"type\":\"counts\",\"observed_incarnations\":%llu,\"omitted_owners\":%llu,"
             "\"distinct_linked_sources\":%llu,\"distinct_factory_recipes\":%llu,"
             "\"distinct_factory_binding_ordinals\":%llu,\"index_overflow\":%llu,"
             "\"mesh_evaluations\":%llu,\"recipe_evaluations\":%llu,\"binding_ordinal_evaluations\":%llu,"
             "\"lookup_miss\":%llu,\"lookup_factory\":%llu,\"lookup_local\":%llu,"
             "\"lookup_matched_ordinals\":%llu,\"omitted_lookups\":%llu}\n",
             U64(owners),U64(r.omittedOwners),U64(uniqueSources),U64(uniqueRecipes),U64(bindingOrdinals),U64(indexOverflow),
             U64(r.meshEvaluations),U64(r.recipesEvaluated),U64(r.bindingOrdinalsEvaluated),
             U64(r.lookups[1]),U64(r.lookups[2]),U64(r.lookups[3]),U64(r.lookupMatchedOrdinals),U64(r.omittedLookups));
  }
  out.Line("{\"type\":\"end\"}\n");
  fileSystem->CloseFile(file);
  if (!out.ok) common->Printf("Warm Stage127 portal eligibility did not finish writing\n");
}

// All input has left the warm window, including at early renderer shutdown.
// The completion row is a framing check, separate from the window status.
void Dump(const char *reason, Tick now) {
  dumped = true;
  diagnosis::active = nullptr;
  eligibility::active = nullptr;
  recorder.SealTimers();
  const bool elapsed = recorder.anchor && now >= recorder.until;
  const bool hadAreaProof=area_proof127::active!=nullptr;
  area_proof127::active=nullptr;
  const ReportDrain reports = deferRoutineReports ? DrainRoutineReports(elapsed) : ReportDrain{};
  idFile *file = fileSystem->OpenFileWrite("clean-warm-timing127.jsonl", "fs_savepath");
  if (!file) {
    common->Printf("Warm Stage127 timing dump could not open the isolated save file\n");
    return;
  }
  Output out{*file};
  const auto &r = recorder;
  const auto &a = r.anchorRoot;
  out.Line("{\"type\":\"header\",\"schema\":1,\"reason\":\"%s\",\"frequency\":%llu,"
           "\"anchor_qpc\":%llu,\"window_from_qpc\":%llu,\"window_until_qpc\":%llu,"
           "\"dump_qpc\":%llu,\"window_elapsed\":%s,\"clock_failed\":%s,"
           "\"anchor_root\":[%llu,%llu,%llu,%llu,%llu],\"anchor_serial\":%llu,"
           "\"anchor_backend_frame\":%llu,\"capacity_per_table\":%u,\"reporting_mode\":\"%s\"}\n",
           reason, U64(r.frequency), U64(r.anchor), U64(r.from), U64(r.until), U64(now),
           r.anchor && now >= r.until ? "true" : "false", clockFailed ? "true" : "false",
           U64(a.world), U64(a.config), U64(a.history), U64(a.root), U64(a.membership),
           U64(r.anchorSerial), U64(r.anchorFrame), Capacity, deferRoutineReports ? "B" : "A");
  for (unsigned i = 0; i < r.frontCount; ++i) {
    const auto &f = r.frontend[i];
    const auto &key = f.root;
    out.Line("{\"type\":\"frontend\",\"root\":[%llu,%llu,%llu,%llu,%llu],\"frontend_frame\":%llu,"
             "\"begin_qpc\":%llu,\"end_qpc\":%llu,\"end_impl_us\":%llu,"
             "\"reporting_ticks\":%llu,\"reporting_calls\":%u,\"queue_ticks\":%llu,\"queue_calls\":%u}\n",
             U64(key.world), U64(key.config), U64(key.history), U64(key.root), U64(key.membership),
             U64(f.frame), U64(f.begin), U64(f.end), U64(f.endImplUs),
             U64(f.reporting.ticks), f.reporting.calls, U64(f.queue.ticks), f.queue.calls);
  }
  for (unsigned i = 0; i < r.backCount; ++i) {
    const auto &b = r.backend[i];
    const auto &key = b.root;
    const auto &s = b.spans;
    const auto &p = s[static_cast<unsigned>(Phase::Present)];
    const auto &e = emissionSamples[i];
    const auto &q = quotaSamples[i];
    out.Line("{\"type\":\"backend\",\"backend_frame\":%llu,\"begin_qpc\":%llu,"
             "\"receipt_qpc\":%llu,\"root\":[%llu,%llu,%llu,%llu,%llu],\"receipt_serial\":%llu,"
             "\"capture_profile\":%s,\"capture_us\":%llu,\"record_us\":%llu,\"submit_us\":%llu,"
             "\"fetch_ticks\":%llu,\"fetch_calls\":%u,\"acquire_slot_ticks\":%llu,\"acquire_slot_calls\":%u,"
             "\"acquire_image_ticks\":%llu,\"acquire_image_calls\":%u,"
             "\"present_ticks\":%llu,\"present_calls\":%u,\"present_from_qpc\":%llu,\"present_until_qpc\":%llu,"
             "\"present_wait_ticks\":%llu,\"present_wait_calls\":%u,"
             "\"rebuilds\":%u,\"acquire_results\":%u,\"first_acquire_result\":%d,\"last_acquire_result\":%d,"
             "\"present_results\":%u,\"present_result\":%d,"
             "\"timer_slot\":%u,\"timer_generation\":%llu,\"gpu_state\":\"%s\","
             "\"gpu_read_qpc\":%llu,\"gpu_read_backend_frame\":%llu,\"gpu_us\":%.9g,"
             "\"gpu_pass_us\":[%.9g,%.9g,%.9g,%.9g,%.9g],"
             "\"spatial_present_us\":%.9g,\"optics_us\":%.9g,"
             "\"posed_us\":%llu,\"projected_us\":%llu,\"screens_us\":%llu,\"cards_us\":%llu,\"lights_us\":%llu,"
             "\"effect_lights_us\":%llu,\"effect_lights\":%u,\"card_draws\":%u,"
             "\"em_mode\":%u,\"em_calls\":%u,\"em_exact\":%u,\"em_packed\":%u,"
             "\"em_attempt\":[%llu,%llu,%llu,%llu,%llu],\"em_prev\":[%llu,%llu,%llu,%llu,%llu],"
             "\"em_prev_serial\":%llu,\"em_n\":%llu,\"em_old_n\":%llu,\"em_begin\":%llu,\"em_end\":%llu,"
             "\"quota_calls\":%u,\"quota_route\":%u,\"quota_begin\":%llu,\"quota_end\":%llu}\n",
             U64(b.frame), U64(b.begin), U64(b.submitted),
             U64(key.world), U64(key.config), U64(key.history), U64(key.root), U64(key.membership), U64(b.serial),
             b.captureProfile ? "true" : "false", U64(b.captureUs), U64(b.recordUs), U64(b.submitUs),
             U64(s[0].ticks), s[0].calls, U64(s[1].ticks), s[1].calls, U64(s[2].ticks), s[2].calls,
             U64(p.ticks), p.calls, U64(p.first), U64(p.last), U64(s[4].ticks), s[4].calls,
             b.rebuilds, b.acquireResults, b.firstAcquireResult, b.acquireResult, b.presentResults, b.presentResult,
             b.timer.slot, U64(b.timer.generation), GpuStatus(b.gpuState), U64(b.gpuReadQpc),
             U64(b.gpuReadFrame), b.gpuUs,
             b.compiledGpuUs[0], b.compiledGpuUs[1], b.compiledGpuUs[2], b.compiledGpuUs[3], b.compiledGpuUs[4],
             b.compiledGpuUs[5], b.compiledGpuUs[6], U64(b.slices.posed), U64(b.slices.projected),
             U64(b.slices.screens), U64(b.slices.cards), U64(b.slices.lights),
             U64(b.slices.effectLights), b.slices.effectCount, b.slices.cardDraws,
             e.mode,e.calls,unsigned(e.exact),unsigned(e.packed),
             U64(e.attempted.world),U64(e.attempted.config),U64(e.attempted.history),U64(e.attempted.root),U64(e.attempted.membership),
             U64(e.previous.world),U64(e.previous.config),U64(e.previous.history),U64(e.previous.root),U64(e.previous.membership),
             U64(e.previousSerial),U64(e.currentCount),U64(e.previousCount),U64(e.begin),U64(e.end),
             q.calls,q.route,U64(q.begin),U64(q.end));
  }
  out.Line("{\"type\":\"end\",\"frontend_count\":%u,\"backend_count\":%u,"
           "\"frontend_overflow\":%llu,\"backend_overflow\":%llu,\"missing_timers\":%llu,"
           "\"stale_timers\":%llu,\"report_capacity\":%u,\"report_scheduled\":%u,"
           "\"report_overflow\":%llu,\"report_synchronous_exceptions\":%llu,\"report_emitted\":%u}\n",
           r.frontCount, r.backCount,
           U64(r.frontOverflow), U64(r.backOverflow), U64(r.missingTimers), U64(r.staleTimers),
           reports.capacity, reports.scheduled, U64(reports.overflow), U64(reports.synchronousExceptions), reports.emitted);
  fileSystem->CloseFile(file);
  if (!out.ok) common->Printf("Warm Stage127 timing dump did not finish writing\n");
  if (hadAreaProof) {
    idFile* areaFile=fileSystem->OpenFileWrite("clean-area-proof127.jsonl","fs_savepath");
    if(!areaFile) { common->Printf("Area proof evidence file unavailable\n"); }
    else {
      Output proof{*areaFile};
      proof.Line("{\"type\":\"header\",\"schema\":1,\"window_from_qpc\":%llu,\"window_until_qpc\":%llu,"
                 "\"anchor_serial\":%llu,\"window_elapsed\":%s,\"capacity\":%u,\"typed_interactions\":%s,\"typed_model_trace\":%s}\n",
                 U64(r.from),U64(r.until),U64(r.anchorSerial),elapsed?"true":"false",area_proof127::Capacity,
                 cvarSystem->GetCVarBool("r_cleanAreaInteractionIndices127")?"true":"false",
                 cvarSystem->GetCVarBool("r_cleanAreaModelTrace127")?"true":"false");
      for(size_t i=0;i<areaProof.count;++i) {
        const auto& row=areaProof.rows[i];
        const auto& key=row.root;
        for(unsigned j=0;j<2;++j) {
          const auto& a=row.sites[j];
          proof.Line("{\"type\":\"site\",\"site\":\"%s\",\"root\":[%llu,%llu,%llu,%llu,%llu],\"frontend_frame\":%llu,"
                     "\"begin_qpc\":%llu,\"seen_mask\":[%llu,%llu],\"reused_mask\":[%llu,%llu],"
                     "\"calls\":%llu,\"reused\":%llu,\"initial_full\":%llu,\"witness_hit\":%llu,"
                     "\"direct_full\":%llu,\"witness_then_full\":%llu,\"failed_checks\":%llu,"
                     "\"domain_vertex_bytes\":%llu,\"reused_vertex_bytes\":%llu,\"reused_indices\":%llu,"
                     "\"witness_requested_bytes\":%llu,\"first_refusal\":[%llu,%llu,%llu,%llu,%llu]}\n",
                     j?"current":"guard",U64(key.world),U64(key.config),U64(key.history),U64(key.root),U64(key.membership),
                     U64(row.frame),U64(row.begin),U64(a.seen[0]),U64(a.seen[1]),U64(a.reusedMask[0]),U64(a.reusedMask[1]),
                     U64(a.calls),U64(a.reused),U64(a.initial),U64(a.witness),U64(a.direct),U64(a.retry),U64(a.failed),
                     U64(a.domainBytes),U64(a.reusedBytes),U64(a.reusedIndices),U64(a.requested),
                     U64(a.refused[0]),U64(a.refused[1]),U64(a.refused[2]),U64(a.refused[3]),U64(a.refused[4]));
        }
      }
      proof.Line("{\"type\":\"end\",\"frames\":%llu,\"overflow\":%llu,\"missing\":%llu,\"unclassified_area\":%llu,\"failed_frames\":%llu}\n",
                 U64(areaProof.count),U64(areaProof.overflow),U64(areaProof.missing),U64(areaProof.unknown),U64(areaProof.failedFrames));
      fileSystem->CloseFile(areaFile);
      if(!proof.ok)common->Printf("Area proof dump incomplete\n");
    }
  }
  if (elapsed && captureDiagnosis.clock) WriteCaptureDiagnosis();
  if (elapsed && portalEligibility.clock) WritePortalEligibility();
}

} // namespace


Tick Clock() noexcept {
#ifdef _WIN32
  LARGE_INTEGER value;
  if (QueryPerformanceCounter(&value) && value.QuadPart > 0) return Tick(value.QuadPart);
#endif
  clockFailed = true;
  return 0;
}

void Arm(Root root, uint64_t serial, bool immediate) noexcept {
#ifdef _WIN32
  if (!r_cleanWarmTiming127.GetBool() || recorder.anchor || dumped ||
      !idLib::IsMainThread() || !inventory_paths::Enabled()) return;
  LARGE_INTEGER frequency;
  if (!QueryPerformanceFrequency(&frequency) || frequency.QuadPart <= 0) {
    clockFailed = true;
    return;
  }
  if (!recorder.Arm(Clock(), Tick(frequency.QuadPart), root, serial, immediate)) clockFailed = true;
  else {
    if (r_cleanWarmAreaProof127.GetBool()) area_proof127::active=&areaProof;
    deferRoutineReports = r_cleanWarmDeferReports127.GetBool();
    if (cvarSystem->GetCVarBool("r_cleanWarmPortalEligibility127")) {
      portalEligibility.from = recorder.from;
      portalEligibility.until = recorder.until;
      portalEligibility.clock = Clock;
      eligibility::active = &portalEligibility;
    }
    if (r_cleanWarmCaptureDiagnosis127.GetBool()) {
      captureDiagnosis.from = recorder.from;
      captureDiagnosis.until = recorder.until;
      captureDiagnosis.clock = Clock;
      diagnosis::active = &captureDiagnosis;
    }
  }
#endif
}

bool DeferRoutineReports() noexcept { return deferRoutineReports; }
bool AreaFailureInWindow() noexcept { return Ready() && recorder.InWindow(Clock()); }

bool BeginFront(Front &row, Root root, uint64_t frame) noexcept {
  if (!Ready()) return false;
  const Tick now = Clock();
  if (!recorder.InWindow(now)) return false;
  row.root = root;
  row.frame = frame;
  row.begin = now;
  return true;
}

void EndFront(const Front &row) noexcept { recorder.AddFront(row); }

void BeginBackend() noexcept {
  if (!r_cleanWarmTiming127.GetBool() || dumped || !idLib::IsMainThread()) return;
  recorder.BeginBackend(recorder.anchor ? Clock() : 0);
  if (recorder.recording) {
    emissionSamples[recorder.recording-1] = {};
    quotaSamples[recorder.recording-1] = {};
  }
}

int EmissionMeasurementMode() noexcept { return r_cleanEmissionMeasure127.GetInteger(); }

EmissionSample *EmissionForBackend() noexcept {
  return Ready() && recorder.recording ? &emissionSamples[recorder.recording-1] : nullptr;
}

QuotaSample *QuotaForBackend() noexcept {
  return Ready() && recorder.recording ? &quotaSamples[recorder.recording-1] : nullptr;
}

void Commit(Root root, uint64_t serial, uint64_t captureUs, uint64_t recordUs,
            uint64_t submitUs, bool captureProfile, CaptureSlices slices) noexcept {
  if (!Ready()) return;
  if (auto *row = recorder.At(recorder.recording)) {
    row->root = root;
    row->serial = serial;
    row->submitted = Clock();
    row->captureUs = captureUs;
    row->recordUs = recordUs;
    row->submitUs = submitUs;
    row->captureProfile = captureProfile;
    row->slices = slices;
  }
}

void FinishBackend() noexcept { if (Ready()) recorder.FinishBackend(); }
void BeginPresent() noexcept { if (Ready()) recorder.BeginPresent(); }
void FinishPresent() {
  if (!Ready()) return;
  recorder.FinishPresent();
  const Tick now = Clock();
  if (now >= recorder.drainUntil) Dump("drained", now);
}

BackendSpan::BackendSpan(Phase phase) noexcept : interval(nullptr), start(0) {
  if (Ready()) {
    if (auto *row = recorder.For(phase)) {
      interval = &row->spans[static_cast<unsigned>(phase)];
      start = Clock();
    }
  }
}

bool CompiledGpuPassConfigured() noexcept { return r_cleanCompiledGpuBreakdown.GetBool(); }

bool RecordCompiledGpuPasses() noexcept {
  return CompiledGpuPassConfigured() && Ready() && recorder.recording;
}

void ReadCompiledGpuPass(unsigned slot, unsigned pass, double usec) noexcept {
  if (!Ready() || slot >= recorder.slots.size() || pass >= CompiledGpuPassCount) return;
  const auto token = recorder.slots[slot];
  if (auto* row = recorder.At(token.row);
      row && row->gpuState == GpuState::Pending && recorder.Matches(*row, token) &&
      recorder.backendSequence > token.frame && std::isfinite(usec) && usec >= 0)
    row->compiledGpuUs[pass] = usec;
}

void OpenTimer(unsigned slot) noexcept { if (Ready()) recorder.OpenTimer(slot); }
void CloseTimer(unsigned slot) noexcept { if (Ready()) recorder.CloseTimer(slot); }
void ReadTimer(unsigned slot, bool hadResult, double usec) noexcept {
  if (Ready() && slot < recorder.slots.size() && recorder.slots[slot].row)
    recorder.ReadTimer(slot, hadResult, usec, Clock());
}

void AcquireResult(int result) noexcept {
  if (Ready()) {
    if (auto *row = recorder.At(recorder.recording)) {
      if (!row->acquireResults++) row->firstAcquireResult = result;
      row->acquireResult = result;
    }
  }
}
void PresentResult(int result) noexcept {
  if (Ready()) {
    if (auto *row = recorder.At(recorder.presenting)) {
      ++row->presentResults;
      row->presentResult = result;
    }
  }
}
void SwapchainRebuild() noexcept {
  if (Ready()) {
    if (auto *row = recorder.At(recorder.recording)) ++row->rebuilds;
  }
}

void Shutdown() {
  if (r_cleanWarmTiming127.GetBool() && !dumped && idLib::IsMainThread() &&
      inventory_paths::Enabled() && fileSystem->IsInitialized())
    Dump(recorder.anchor ? "shutdown" : "no_anchor", Clock());
}

} // namespace renderer_clean::warm_timing
