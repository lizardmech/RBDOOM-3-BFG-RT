// SPDX-License-Identifier: GPL-3.0-or-later
#include "../../idlib/precompiled.h"
#pragma hdrstop
#include "NativeCaptureDiagnostic.h"
#include "../../d3xp/Game_local.h"
#include "../../framework/InventoryPaths.h"
#include "../Model_local.h"
#include "../RenderCommon.h"
#include "NativeFrontendController.h"
#include <algorithm>
#include <map>
#include <rapidjson/stringbuffer.h>
#include <rapidjson/writer.h>
static idCVar
    r_cleanCaptureEnpro("r_cleanCaptureEnpro", "0",
                        CVAR_SYSTEM | CVAR_INIT | CVAR_BOOL,
                        "One isolated bounded Enpro native capture/controller "
                        "diagnostic; no GPU publication");
namespace native_capture_diagnostic {
namespace {
namespace rc = renderer_clean;
bool armed = false, ready = false, attempted = false, completed = false,
     unloaded = false, quitQueued = false, cleanupSerial = false,
     bindSerial = false, beginSerial = false, endSerial = false;
int began = 0, readyAt = 0;
uint64_t begins = 0, ends = 0, views = 0, firstViewTime = 0, roots = 0,
         ownedBytes = 0;
rc::NativeFrontendController *controller = nullptr;
rc::AdmissionError firstError;
const char *errorPhase = "none";
std::string firstViewWorld;
bool activationAttempted = false;
uint64_t preloads = 0;
uint64_t manifestSources = 0;
rc::NativeFrontendFrameStatus last;
std::vector<rc::SupportedNativeSource> sources;
std::vector<std::string> events;
std::map<std::string, uint64_t> activationCounts, viewCounts;
struct Member {
  int slot;
  std::string model;
  int dynamic;
  uint64_t surfaces;
};
std::vector<Member> members;
rc::NativeFrontendConfig Profile() {
  rc::NativeFrontendConfig c;
  c.nativeSlots = 4096;
  c.epoch = c.config = c.history = 1;
  c.ownerCapacity = 1024;
  c.assets.maxSources = 2048;
  c.assets.imageSlots = 4096;
  c.assets.metadataBytes = 8 * 1024 * 1024;
  c.assets.modelFileBytes = 64 * 1024 * 1024;
  c.assets.imagePixels = 16 * 1024 * 1024;
  c.assets.imageBytes = 64 * 1024 * 1024;
  c.assets.captureScratchBytes = 32 * 1024 * 1024;
  c.assets.admission = {4096,
                        1024 * 1024,
                        3 * 1024 * 1024,
                        16 * 1024 * 1024,
                        4096,
                        512ull * 1024 * 1024,
                        0,
                        2};
  c.assets.admission.maxSurfaceBindings = 32768;
  c.assets.admission.allowOrdinaryOpaque = true;
  c.assets.admission.maxNativeLights = 1024;
  c.assets.admission.previousSphere = {4, .08f, 4, 64, 4, true, false};
  c.portal.areaCapacity = 128;
  c.portal.adjacencyCapacity = 4096;
  c.portal.scratchBytes = 65536;
  c.portal.portalSteps = 4;
  c.portal.fullMap = 0;
  return c;
}
void Event(const char *name) {
  if (events.size() < 64)
    events.emplace_back(name);
}
rc::AdmissionError Error(rc::AdmissionCode code, const char *reason,
                         const char *action, uint64_t observed = 0,
                         uint64_t limit = 0) {
  return {code, {1, 1, 1, 0, 0}, {}, observed, limit, reason, action};
}
void Counts(idRenderWorldLocal &world, std::map<std::string, uint64_t> &out) {
  out.clear();
  out["portal_areas"] = world.NumAreas();
  out["native_entity_slots"] = world.CleanEntityDefCount();
  out["native_light_slots"] = world.lightDefs.Num();
  out["native_local_models"] = world.localModels.Num();
  for (int slot=0;slot<world.CleanEntityDefCount();++slot)
    if (auto *e=world.ReadCleanEntityDef(slot)) {
      ++out["entities"];
      if (e->ReadCleanParms().callback)
        ++out["callbacks"];
      if (e->ReadCleanParms().hModel) {
        out["surfaces"] += std::max(0, e->ReadCleanParms().hModel->NumSurfaces());
        if (e->ReadCleanParms().hModel->IsDynamicModel() != DM_STATIC)
          ++out["dynamic_models"];
      }
    }
  for (auto *l : world.lightDefs)
    if (l)
      ++out["lights"];
  for (auto *p : world.envprobeDefs)
    if (p)
      ++out["environment_probes"];
}
void Save(const char *result) {
  if (!inventory_paths::Enabled() || !fileSystem->IsInitialized())
    return;
  rapidjson::StringBuffer b;
  rapidjson::Writer<rapidjson::StringBuffer> w(b);
  auto num = [&](const char *k, uint64_t v) {
    w.Key(k);
    w.Uint64(v);
  };
  auto flag = [&](const char *k, bool v) {
    w.Key(k);
    w.Bool(v);
  };
  w.StartObject();
  w.Key("result");
  w.String(result);
  w.Key("map");
  w.String("game/enpro");
  w.Key("profile");
  w.String("enpro-capture-one-v1");
  flag("capture_only", true);
  flag("activation_attempted", activationAttempted);
  num("explicit_source_preloads", preloads);
  w.Key("rejection_phase");
  w.String(errorPhase);
  w.Key("first_view_world");
  w.String(firstViewWorld.c_str());
  flag("GPU_publication", false);
  flag("graphics_initialized", renderSystem->IsInitialized());
  flag("ready", ready);
  flag("completed", completed);
  flag("unload_observed", unloaded);
  flag("quit_queued", quitQueued);
  flag("controller_released", !controller);
  flag("bind_inside_serial", bindSerial);
  flag("begin_inside_serial", beginSerial);
  flag("end_inside_serial", endSerial);
  flag("cleanup_inside_serial", cleanupSerial);
  num("begin_callbacks", begins);
  num("end_callbacks", ends);
  num("native_view_calls", views);
  num("captured_roots", roots);
  num("owned_payload_bytes", ownedBytes);
  num("wall_ms_since_begin", Sys_Milliseconds() - began);
  num("native_view_time_ms", firstViewTime);
  num("path_rejections", inventory_paths::state.rejected);
  w.Key("events");
  w.StartArray();
  for (const auto &e : events)
    w.String(e.c_str());
  w.EndArray();
  auto counts = [&](const char *name,
                    const std::map<std::string, uint64_t> &c) {
    w.Key(name);
    w.StartObject();
    for (auto &x : c) {
      w.Key(x.first.c_str());
      w.Uint64(x.second);
    }
    w.EndObject();
  };
  counts("complete_membership_before_game_run", activationCounts);
  counts("complete_membership_at_first_view", viewCounts);
  w.Key("required_members");
  w.StartArray();
  for (auto &m : members) {
    w.StartObject();
    num("native_slot", m.slot);
    w.Key("model");
    w.String(m.model.c_str());
    num("dynamic_kind", m.dynamic);
    num("surfaces", m.surfaces);
    w.EndObject();
  }
  w.EndArray();
  num("admissible_source_manifest_count", manifestSources);
  auto c = Profile();
  w.Key("explicit_diagnostic_budgets");
  w.StartObject();
  num("native_slots", c.nativeSlots);
  num("owners", c.ownerCapacity);
  num("sources", c.assets.maxSources);
  num("image_slots", c.assets.imageSlots);
  num("metadata_bytes", c.assets.metadataBytes);
  num("model_file_bytes", c.assets.modelFileBytes);
  num("image_pixels", c.assets.imagePixels);
  num("image_bytes", c.assets.imageBytes);
  num("capture_scratch_bytes", c.assets.captureScratchBytes);
  num("entities", c.assets.admission.maxEntities);
  num("vertices_per_entity", c.assets.admission.maxVertices);
  num("indices_per_entity", c.assets.admission.maxIndices);
  num("registers_per_material", c.assets.admission.maxRegisters);
  num("owned_CPU_payload_bytes", c.assets.admission.ownedPayloadLimitBytes);
  num("available_root_slots", 2);
  num("surface_bindings", c.assets.admission.maxSurfaceBindings);
  num("native_lights", c.assets.admission.maxNativeLights);
  num("portal_areas", c.portal.areaCapacity);
  num("portal_adjacencies", c.portal.adjacencyCapacity);
  num("portal_scratch_bytes", c.portal.scratchBytes);
  num("portal_steps", c.portal.portalSteps);
  num("full_map", c.portal.fullMap);
  flag("whole_game_or_VRAM_budget", false);
  w.EndObject();
  w.Key("first_rejection");
  w.StartObject();
  w.Key("code");
  w.String(rc::AdmissionCodeName(firstError.code));
  w.Key("reason");
  w.String(firstError.reason);
  w.Key("action");
  w.String(firstError.action);
  num("observed", firstError.observed);
  num("limit", firstError.limit);
  num("world_epoch", firstError.root.world);
  num("root_attempt", firstError.root.root);
  num("membership_revision", firstError.root.membership);
  num("entity_slot", firstError.entity.slot);
  num("entity_generation", firstError.entity.generation);
  w.EndObject();
  w.EndObject();
  if (auto *f = fileSystem->OpenFileWrite("enpro-clean-capture.json")) {
    f->Write(b.GetString(), int(b.GetSize()));
    fileSystem->CloseFile(f);
  }
}
rc::AdmissionError Manifest(idRenderWorldLocal &world) {
  Counts(world, activationCounts);
  sources.clear();
  members.clear();
  if (uint64_t(world.CleanEntityDefCount()) > 4096)
    return Error(rc::AdmissionCode::CapacityExceeded,
                 "Complete native slot extent exceeds diagnostic limit",
                 "Review explicit diagnostic extent", world.CleanEntityDefCount(),
                 4096);
  rc::AdmissionError error;
  std::map<const idRenderModel *, uint32_t> seen;
  for (int slot = 0; slot < world.CleanEntityDefCount(); ++slot)
    if (auto *def = world.ReadCleanEntityDef(slot)) {
      auto *model = def->ReadCleanParms().hModel;
      members.push_back(
          {slot, model ? model->Name() : "<missing>",
           model ? int(model->IsDynamicModel()) : 0,
           model ? uint64_t(std::max(0, model->NumSurfaces())) : 0});
      auto reject = [&](rc::AdmissionCode code, const char *why) {
        if (!error)
          error = Error(code, why,
                        "Represent every required native source; no partial "
                        "manifest or callback forcing",
                        slot, 4096);
      };
      if (!model) {
        reject(rc::AdmissionCode::MissingGeometry,
               "Required native entity has no model");
        continue;
      }
      auto *native = dynamic_cast<idRenderModelStatic *>(model);
      if (!native || model->IsDynamicModel() != DM_STATIC) {
        seen.emplace(model, UINT32_MAX);
        reject(rc::AdmissionCode::UnsupportedGeometry,
               "Required dynamic/non-static native model is outside the "
               "admitted source subset");
        continue;
      }
      auto found = seen.find(model);
      uint32_t index;
      if (found == seen.end()) {
        index = uint32_t(sources.size());
        seen.emplace(model, index);
        rc::SupportedNativeSource source;
        source.model = native;
        source.admittedModelName = model->Name();
        sources.push_back(std::move(source));
      } else
        index = found->second;
      auto &source = sources[index];
      if (native->IsCompletedCleanEmptyStaticArea())
        continue; // Explicit member/source retained; no render payload
                  // required.
      // Union image dependencies for every effective entity/material use of a
      // shared model, not only its first native instance. No evaluation or
      // loads.
      for (int ordinal = 0; ordinal < model->NumSurfaces(); ++ordinal) {
        auto *surface = model->Surface(ordinal);
        if (!surface || !surface->geometry) {
          reject(rc::AdmissionCode::MissingGeometry,
                 "Required native surface is incomplete");
          continue;
        }
        const auto *m =
            def->ReadCleanParms().customShader ? def->ReadCleanParms().customShader : surface->shader;
        if (!m) {
          reject(rc::AdmissionCode::MissingMaterial,
                 "Required effective native material is missing");
          continue;
        }
        for (int stage = 0; stage < m->GetNumStages(); ++stage) {
          auto *st = m->GetStage(stage);
          auto *image = st->texture.image;
          if (!image)
            continue;
          if (st->lighting == SL_DIFFUSE && !source.image)
            source.image = image;
          if (std::find(source.materialImages.begin(),
                        source.materialImages.end(),
                        image) == source.materialImages.end()) {
            if (source.materialImages.size() >= 4096) {
              reject(rc::AdmissionCode::CapacityExceeded,
                     "Required image membership exceeds diagnostic extent");
              continue;
            }
            source.materialImages.push_back(image);
          }
          if ((st->lighting == SL_DIFFUSE || st->lighting == SL_BUMP ||
               st->lighting == SL_SPECULAR) &&
              image->GetName()[0] != '_' &&
              std::find(source.packagedImages.begin(),
                        source.packagedImages.end(),
                        image) == source.packagedImages.end())
            source.packagedImages.push_back(image);
        }
      }
      if (!source.image)
        reject(rc::AdmissionCode::MissingImage,
               "Required native model has no explicit diffuse image owner");
    }
  activationCounts["unique_required_models"] = seen.size();
  if (seen.size() > 2048 && !error)
    error = Error(rc::AdmissionCode::CapacityExceeded,
                  "Complete native source set exceeds diagnostic bound",
                  "Review explicit diagnostic bounds", seen.size(), 2048);
  if (error)
    sources.clear();
  manifestSources = sources.size();
  return error;
}
rc::AdmissionError OnBegin(rc::NativeFrontendController &c, void *) noexcept {
  ++begins;
  beginSerial = rc::NativeFrontendHasSerialOwner();
  Event("controller_begin");
  try {
    if (!attempted) {
      attempted = true;
      auto *world = dynamic_cast<idRenderWorldLocal *>(gameRenderWorld);
      if (!world || world->mapName.Find("game/enpro") == -1)
        firstError = Error(rc::AdmissionCode::InvalidRoot,
                           "Current loaded native Enpro world is unavailable",
                           "Supply the actual loaded game world");
      else {
        errorPhase = "manifest";
        firstError = Manifest(*world);
        if (!firstError) {
          Event("activation");
          activationAttempted = true;
          errorPhase = "activation";
          firstError =
              c.Activate(world, Profile(), sources.data(), sources.size());
          if (!firstError)
            for (uint32_t i = 0; i < sources.size(); ++i) {
              if (sources[i].model->IsCompletedCleanEmptyStaticArea())
                continue;
              errorPhase = "preparation";
              ++preloads;
              firstError = c.Preload(i);
              if (firstError)
                break;
            }
        }
      }
    }
    if (firstError)
      return firstError;
    errorPhase = "frame_capacity";
    auto capacity = c.SetFrameCapacity({0, 2}, 1);
    if (!capacity)
      errorPhase = "none";
    return capacity;
  } catch (const std::bad_alloc &) {
    firstError = Error(rc::AdmissionCode::AllocationExhausted,
                       "Diagnostic manifest allocation unavailable",
                       "Stop; no implicit retry or partial root");
    return firstError;
  }
}
void OnEnd(const rc::NativeFrontendFrameStatus &s,
           std::shared_ptr<const rc::OwnedNativeRoot> root, void *) noexcept {
  ++ends;
  endSerial = rc::NativeFrontendHasSerialOwner();
  Event("controller_end");
  last = s;
  if (!firstError && s.error) {
    firstError = s.error;
    errorPhase = "view";
  }
  if (root) {
    ++roots;
    ownedBytes = root->ownedPayloadBytes;
    Event("owned_root_consumed");
  }
  // root is destroyed here, within the serial scope. Never a rendered frame.
}
} // namespace
void Begin(const char *map) {
  if (!r_cleanCaptureEnpro.GetBool())
    return;
  if (armed || !inventory_paths::Enabled() ||
      cvarSystem->GetCVarBool("com_smp") || idStr::Icmp(map, "game/enpro")) {
    common->Warning(
        "Capture diagnostic requires one isolated serial game/enpro load");
    cmdSystem->BufferCommandText(CMD_EXEC_APPEND, "quit\n");
    return;
  }
  armed = true;
  began = Sys_Milliseconds();
  events.reserve(64);
  Event("map_begin");
}
void Ready() {
  if (armed) {
    ready = true;
    readyAt = Sys_Milliseconds();
    Event("map_ready");
  }
}
void BeforeJoinedFrame() {
  if (!armed || !ready || completed || controller)
    return;
  if (!rc::NativeFrontendHasSerialOwner()) {
    firstError = Error(rc::AdmissionCode::InvalidRoot,
                       "Diagnostic has no joined serial owner",
                       "Use reviewed com_smp=0 invocation");
    return;
  }
  Event("joined_before_run");
  try {
    controller = new rc::NativeFrontendController;
    firstError = controller->Bind(OnBegin, OnEnd, nullptr);
    bindSerial = !firstError;
    if (firstError) {
      delete controller;
      controller = nullptr;
      completed = true;
      quitQueued = true;
      Save("bind_rejected");
      cmdSystem->BufferCommandText(CMD_EXEC_APPEND, "quit\n");
    }
  } catch (const std::bad_alloc &) {
    firstError = Error(rc::AdmissionCode::AllocationExhausted,
                       "Diagnostic owner unavailable", "Stop without retry");
    completed = true;
    quitQueued = true;
    Save("allocation_rejected");
    cmdSystem->BufferCommandText(CMD_EXEC_APPEND, "quit\n");
  }
}
void ObserveView(idRenderWorldLocal &world, const renderView_s *view) {
  if (!armed || !ready || !controller || completed)
    return;
  if (!views) {
    Event("native_view");
    firstViewWorld = world.mapName.c_str();
    Counts(world, viewCounts);
    firstViewTime = view ? view->time[0] : 0;
  }
  ++views;
}
bool NeedsCleanup() { return controller != nullptr; }
void JoinedCleanup() {
  if (!controller)
    return;
  auto e = controller->Unbind();
  if (e) {
    if (!firstError)
      firstError = e;
    return;
  }
  cleanupSerial = rc::NativeFrontendHasSerialOwner();
  Event("controller_unbound");
  delete controller;
  controller = nullptr;
  sources.clear(); // No native source pointers survive joined cleanup.
}
void AfterJoinedFrame() {
  if (!armed || !ready || completed)
    return;
  if (ends && (views || ends >= 8 || Sys_Milliseconds() - readyAt > 2000)) {
    completed = true;
    Event("joined_after_run");
    JoinedCleanup();
    quitQueued = true;
    Save(firstError ? "completed_rejection" : "completed_capture");
    cmdSystem->BufferCommandText(CMD_EXEC_APPEND, "quit\n");
  }
}
void MapUnloading() {
  if (armed && ready) {
    unloaded = true;
    Event("unload_map");
    Save(completed ? (firstError ? "completed_rejection" : "completed_capture")
                   : "unloaded_before_result");
  }
}
void Frame() {
  if (armed && !quitQueued && Sys_Milliseconds() - began > 180000) {
    quitQueued = true;
    Save("startup_timeout");
    cmdSystem->BufferCommandText(CMD_EXEC_APPEND, "quit\n");
  }
}
} // namespace native_capture_diagnostic
