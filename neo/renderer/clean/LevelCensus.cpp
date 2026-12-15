// SPDX-License-Identifier: GPL-3.0-or-later
#include "../../idlib/precompiled.h"
#pragma hdrstop
#include "LevelCensus.h"
#include "../../framework/InventoryPaths.h"
#include "../RenderCommon.h"
#include "../RenderWorld_local.h"
#include <map>
#include <rapidjson/stringbuffer.h>
#include <rapidjson/writer.h>
#include <set>
#include <vector>

static idCVar r_inventoryEnpro(
    "r_inventoryEnpro", "0", CVAR_SYSTEM | CVAR_INIT | CVAR_BOOL,
    "One bounded native Enpro requirements census; never clean RT admission");
namespace level_census {
namespace {
bool active = false, ready = false, finished = false;
int began = 0, started = 0, firstTime = -1, lastTime = -1;
uint64_t samples = 0;
uint64_t previousCamera = 0, cameraChanges = 0;
std::map<std::string, uint64_t> events, maximum, observations;
struct Model {
  std::string type;
  uint64_t surfaces = 0, vertices = 0, indices = 0;
  int dynamic = 0;
  bool world = false;
};
struct Material {
  uint64_t stages = 0;
  int coverage = 0, deform = 0;
  bool gui = false, subview = false, implicit = false;
  std::set<std::string> features, images;
};
struct Image {
  int usage = 0, filter = 0, repeat = 0;
  bool loaded = false, defaulted = false;
};
std::map<std::string, Model> models;
std::map<std::string, Material> materials;
std::map<std::string, Image> images;
std::set<int> changedTransforms, changedJoints;
std::map<int, std::pair<uint64_t, uint64_t>> previous;
uint64_t Hash(const void *p, size_t n) {
  auto *b = static_cast<const byte *>(p);
  uint64_t h = 1469598103934665603ull;
  for (size_t i = 0; i < n; ++i)
    h = (h ^ b[i]) * 1099511628211ull;
  return h;
}
void End(const char *reason) {
  if (finished)
    return;
  active = false;
  finished = true;
  rapidjson::StringBuffer buffer;
  rapidjson::Writer<rapidjson::StringBuffer> w(buffer);
  auto key = [&](const char *s) { w.Key(s); };
  auto number = [&](const char *s, uint64_t n) {
    key(s);
    w.Uint64(n);
  };
  w.StartObject();
  key("result");
  w.String(reason);
  key("map");
  w.String("game/enpro");
  key("inventory_only_not_clean_RT_admission");
  w.Bool(true);
  key("native_renderer_used_for_observation");
  w.Bool(true);
  number("samples", samples);
  number("wall_milliseconds_since_load_begin", Sys_Milliseconds() - began);
  number("wall_milliseconds_after_ready",
         started ? Sys_Milliseconds() - started : 0);
  key("first_view_time_ms");
  w.Int(firstTime);
  key("last_view_time_ms");
  w.Int(lastTime);
  number("requested_view_time_window_ms", 15000);
  number("maximum_wall_window_ms", 30000);
  number("path_rejections", inventory_paths::state.rejected);
  auto counts = [&](const char *name,
                    const std::map<std::string, uint64_t> &c) {
    key(name);
    w.StartObject();
    for (const auto &x : c) {
      w.Key(x.first.c_str());
      w.Uint64(x.second);
    }
    w.EndObject();
  };
  counts("native_lifecycle_events_since_load_begin", events);
  counts("peak_complete_membership", maximum);
  counts("entity_observations_not_unique_counts", observations);
  number("slots_with_transform_change", changedTransforms.size());
  number("slots_with_joint_pose_change", changedJoints.size());
  number("observed_camera_pose_changes", cameraChanges);
  key("models");
  w.StartObject();
  for (const auto &x : models) {
    w.Key(x.first.c_str());
    w.StartObject();
    key("native_type");
    w.String(x.second.type.c_str());
    number("max_surfaces", x.second.surfaces);
    number("max_vertices", x.second.vertices);
    number("max_indices", x.second.indices);
    key("dynamic_kind");
    w.Int(x.second.dynamic);
    key("static_world");
    w.Bool(x.second.world);
    w.EndObject();
  }
  w.EndObject();
  key("materials");
  w.StartObject();
  for (const auto &x : materials) {
    w.Key(x.first.c_str());
    w.StartObject();
    number("stages", x.second.stages);
    key("coverage");
    w.Int(x.second.coverage);
    key("deform");
    w.Int(x.second.deform);
    key("gui");
    w.Bool(x.second.gui);
    key("subview");
    w.Bool(x.second.subview);
    key("implicit");
    w.Bool(x.second.implicit);
    key("requirements");
    w.StartArray();
    for (const auto &s : x.second.features)
      w.String(s.c_str());
    w.EndArray();
    key("images");
    w.StartArray();
    for (const auto &s : x.second.images)
      w.String(s.c_str());
    w.EndArray();
    w.EndObject();
  }
  w.EndObject();
  key("images");
  w.StartObject();
  for (const auto &x : images) {
    w.Key(x.first.c_str());
    w.StartObject();
    key("native_usage");
    w.Int(x.second.usage);
    key("filter");
    w.Int(x.second.filter);
    key("repeat");
    w.Int(x.second.repeat);
    key("observed_loaded");
    w.Bool(x.second.loaded);
    key("defaulted");
    w.Bool(x.second.defaulted);
    w.EndObject();
  }
  w.EndObject();
  w.EndObject();
  idFile *file = fileSystem->OpenFileWrite("enpro-inventory.json");
  if (file) {
    file->Write(buffer.GetString(), int(buffer.GetSize()));
    fileSystem->CloseFile(file);
  }
  common->Printf("Bounded Enpro inventory finished: %s, %llu samples\n", reason,
                 (unsigned long long)samples);
  cmdSystem->BufferCommandText(CMD_EXEC_APPEND, "quit\n");
}
void MaterialRecord(const idMaterial *m, const renderEntity_t &e,
                    const renderView_s &view) {
  if (!m) {
    ++observations["missing_material"];
    return;
  }
  auto &v = materials[m->GetName()];
  v.stages = m->GetNumStages();
  v.coverage = m->Coverage();
  v.deform = m->Deform();
  v.gui = m->HasGui();
  v.subview = m->HasSubview();
  v.implicit = m->IsImplicit() || m->TestMaterialFlag(MF_DEFAULTED);
  if (m->TestMaterialFlag(MF_UNLIT))
    v.features.insert("unlit");
  if (m->TestMaterialFlag(MF_NOSHADOWS))
    v.features.insert("no_shadows");
  if (m->TestMaterialFlag(MF_NOSELFSHADOW))
    v.features.insert("no_self_shadow");
  if (m->Spectrum())
    v.features.insert("spectrum");
  if (m->GetCullType() != CT_FRONT_SIDED)
    v.features.insert("non_front_sided");
  std::vector<float> registers;
  if (m->GetNumRegisters() > 0 && m->GetNumRegisters() <= 4096) {
    registers.resize(m->GetNumRegisters());
    m->EvaluateRegisters(registers.data(), e.shaderParms, view.shaderParms,
                         view.time[0] * .001f, e.referenceSound);
  } else
    v.features.insert("register_capacity_or_missing");
  for (int i = 0; i < m->GetNumStages(); ++i) {
    const auto *s = m->GetStage(i);
    if (s->lighting == SL_BUMP)
      v.features.insert("bump");
    else if (s->lighting == SL_DIFFUSE)
      v.features.insert("diffuse");
    else if (s->lighting == SL_SPECULAR)
      v.features.insert("specular");
    else
      v.features.insert("ambient_additive_or_other_stage");
    if (s->hasAlphaTest)
      v.features.insert("alpha_test");
    if (s->newStage)
      v.features.insert("programmable_stage");
    if (s->vertexColor != SVC_IGNORE)
      v.features.insert("vertex_color");
    if (s->texture.hasMatrix)
      v.features.insert("texture_matrix");
    if (s->texture.texgen != TG_EXPLICIT)
      v.features.insert("texgen");
    if (s->texture.cinematic)
      v.features.insert("cinematic");
    if (s->texture.dynamic)
      v.features.insert("dynamic_image");
    if (!registers.empty() && s->conditionRegister >= 0 &&
        size_t(s->conditionRegister) < registers.size() &&
        registers[s->conditionRegister] != 1)
      v.features.insert("nonunit_or_disabled_condition_observed");
    if (auto *image = s->texture.image) {
      const std::string n = image->GetName();
      v.images.insert(n);
      auto &im = images[n];
      im.usage = image->GetUsage();
      im.filter = image->GetDeclaredFilter();
      im.repeat = image->GetDeclaredRepeat();
      im.loaded = im.loaded || image->IsLoaded();
      im.defaulted = im.defaulted || image->IsDefaulted();
    } else
      v.features.insert("missing_image");
  }
}
void ModelRecord(idRenderModel *model, const renderEntity_t &e,
                 const renderView_s &view) {
  if (!model) {
    ++observations["missing_model"];
    return;
  }
  auto &m = models[std::string(model->Name()) + " | " + typeid(*model).name()];
  m.type = typeid(*model).name();
  m.dynamic = model->IsDynamicModel();
  m.world = model->IsStaticWorldModel();
  m.surfaces = (std::max)(m.surfaces, uint64_t(model->NumSurfaces()));
  uint64_t vertices = 0, indices = 0;
  for (int s = 0; s < model->NumSurfaces(); ++s) {
    const auto *surface = model->Surface(s);
    if (!surface)
      continue;
    if (surface->geometry) {
      vertices += surface->geometry->numVerts;
      indices += surface->geometry->numIndexes;
    }
    const idMaterial *material =
        e.customShader ? e.customShader : surface->shader;
    if (e.customSkin && !e.customShader)
      material = e.customSkin->RemapShaderBySkin(material);
    MaterialRecord(material, e, view);
  }
  m.vertices = (std::max)(m.vertices, vertices);
  m.indices = (std::max)(m.indices, indices);
}
} // namespace
void Begin(const char *map) {
  if (!r_inventoryEnpro.GetBool())
    return;
  if (!inventory_paths::Enabled() || idStr::Icmp(map, "game/enpro") ||
      cvarSystem->GetCVarBool("com_smp"))
    common->FatalError(
        "Inventory requires isolated paths, serial frontend, and game/enpro");
  if (active || finished)
    common->FatalError("Inventory permits one level load only");
  active = true;
  began = Sys_Milliseconds();
  common->Printf(
      "Bounded Enpro census armed (15s view time /30s wall after load)\n");
}
void Ready() {
  if (active) {
    ready = true;
    started = Sys_Milliseconds();
  }
}
void Event(const char *kind) {
  if (active)
    ++events[kind];
}
void Observe(idRenderWorldLocal *world, const renderView_s &view) {
  if (!active || !ready)
    return;
  if (world->mapName.Find("game/enpro") == -1)
    return;
  if (samples >= 1800 || models.size() > 8192 || materials.size() > 16384 ||
      images.size() > 32768) {
    End("inventory_capacity_exhausted");
    return;
  }
  ++samples;
  const uint64_t camera = Hash(&view.vieworg, sizeof(view.vieworg)) ^
                          Hash(&view.viewaxis, sizeof(view.viewaxis));
  if (samples > 1 && camera != previousCamera)
    ++cameraChanges;
  previousCamera = camera;
  if (view.globalMaterial)
    ++observations["view_global_material"];
  if (view.rdflags)
    ++observations["view_render_flags"];
  if (view.cramZNear || view.flipProjection || view.viewEyeBuffer ||
      view.stereoScreenSeparation)
    ++observations["view_projection_or_stereo_override"];
  if (firstTime < 0)
    firstTime = view.time[0];
  lastTime = view.time[0];
  std::map<std::string, uint64_t> count;
  for (int slot = 0; slot < world->CleanEntityDefCount(); ++slot) {
    auto *d = world->ReadCleanEntityDef(slot);
    if (!d)
      continue;
    ++count["entityDefs"];
    const auto &e = d->ReadCleanParms();
    if (e.callback)
      ++observations["callback"];
    if (e.numJoints || e.joints)
      ++observations["skinning"];
    if (e.customSkin)
      ++observations["custom_skin"];
    if (e.weaponDepthHack || e.modelDepthHack)
      ++observations["depth_hack"];
    if (e.noShadow || e.noSelfShadow || e.suppressShadowInViewID ||
        e.suppressShadowInLightID)
      ++observations["shadow_restriction"];
    if (e.suppressSurfaceInViewID || e.allowSurfaceInViewID)
      ++observations["view_restriction"];
    if (e.remoteRenderView)
      ++observations["remote_view"];
    if (e.gui[0] || e.gui[1] || e.gui[2])
      ++observations["entity_GUI"];
    if (d->decals || d->overlays)
      ++observations["decals_overlays"];
    const uint64_t transform =
        Hash(&e.origin, sizeof(e.origin)) ^ Hash(&e.axis, sizeof(e.axis));
    const uint64_t joints =
        e.joints && e.numJoints > 0 && e.numJoints < 8192
            ? Hash(e.joints, size_t(e.numJoints) * sizeof(idJointMat))
            : 0;
    auto p = previous.find(slot);
    if (p != previous.end()) {
      if (p->second.first != transform)
        changedTransforms.insert(slot);
      if (p->second.second && joints && p->second.second != joints)
        changedJoints.insert(slot);
    }
    previous[slot] = {transform, joints};
    if (e.hModel && e.hModel->IsStaticWorldModel())
      ++count["area_world_entities"];
    if (e.hModel && e.hModel->IsDynamicModel() != DM_STATIC)
      ++count["dynamic_entities"];
    ModelRecord(e.hModel, e, view);
    if (d->dynamicModel && d->dynamicModel != e.hModel) {
      ++count["resolved_dynamic_models"];
      ModelRecord(d->dynamicModel, e, view);
    }
  }
  for (auto *l : world->lightDefs)
    if (l) {
      ++count["lightDefs"];
      renderEntity_t evaluation{};
      memcpy(evaluation.shaderParms, l->parms.shaderParms,
             sizeof(evaluation.shaderParms));
      MaterialRecord(l->lightShader, evaluation, view);
      if (l->parms.parallel)
        ++count["parallel_lights"];
      if (l->parms.noShadows)
        ++count["no_shadow_lights"];
      if (l->lightShader->IsFogLight())
        ++count["fog_lights"];
      if (l->lightShader->IsBlendLight())
        ++count["blend_lights"];
      if (l->lightShader->IsAmbientLight())
        ++count["ambient_lights"];
      if (l->parms.pointLight)
        ++count["point_lights"];
      else
        ++count["projected_or_parallel_lights"];
    }
  for (auto *p : world->envprobeDefs)
    if (p)
      ++count["envprobeDefs"];
  count["local_model_owners"] = world->localModels.Num();
  count["portal_areas"] = world->numPortalAreas;
  for (auto &x : count)
    maximum[x.first] = (std::max)(maximum[x.first], x.second);
}
void Frame() {
  if (!active)
    return;
  if (ready && (lastTime - firstTime >= 15000 ||
                Sys_Milliseconds() - started >= 30000)) {
    End(lastTime - firstTime >= 15000 ? "completed_window"
                                      : "wall_window_limit");
  } else if (Sys_Milliseconds() - began > 180000)
    End("load_or_observation_timeout");
}
} // namespace level_census
