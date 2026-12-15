// SPDX-License-Identifier: GPL-3.0-or-later
namespace {
bool ReadSpectrumLobes(const idMaterial &material, const renderEntity_t &owner,
    const renderView_t &view, UnifiedShadingCache &cache, UnifiedShadingAppend &append,
    SpectrumLobe &diffuse, SpectrumLobe &specular) {
  if (owner.timeGroup < 0 || owner.timeGroup > 1 || owner.referenceShader ||
      !material.CleanTablesReady(1024)) return false;
  float values[MAX_EXPRESSION_REGISTERS];
  const auto *regs = material.ConstantRegisters();
  if (!regs) {
    if (material.CleanEvaluateRegisters(values, owner.shaderParms, view.shaderParms,
            view.time[owner.timeGroup] * .001f, owner.referenceSound, 1024) !=
        CleanMaterialEvalStatus::Complete) return false;
    regs = values;
  }
  bool bump = false;
  for (int i = 0; i < material.GetNumStages(); ++i) {
    const auto &stage = *material.GetStage(i);
    if (!regs[stage.conditionRegister]) continue;
    if (stage.newStage || stage.stencilStage || stage.privatePolygonOffset || stage.hasAlphaTest ||
        !stage.texture.image || stage.texture.cinematic || stage.texture.dynamic != DI_STATIC ||
        stage.texture.texgen != TG_EXPLICIT) return false;
    if (stage.lighting == SL_BUMP) {
      if (bump || stage.texture.image != globalImages->flatNormalMap ||
          diffuse.image[0] != gpu::Absent || specular.image[0] != gpu::Absent) return false;
      bump = true;
      continue;
    }
    if (stage.lighting != SL_DIFFUSE && stage.lighting != SL_SPECULAR) return false;
    const bool isDiffuse = stage.lighting == SL_DIFFUSE;
    auto &out = isDiffuse ? diffuse : specular;
    if (out.image[0] != gpu::Absent) return false;
    using I = native_frontend::Image;
    auto img = isDiffuse
        ? cache.ResolveImage(stage.texture.image, I::Usage::Diffuse, I::Encoding::YCoCg, append, true)
        : cache.ResolveImage(stage.texture.image, I::Usage::Specular, I::Encoding::Rgba, append, true);
    if (!img.valid && isDiffuse)
      img = cache.ResolveImage(stage.texture.image, I::Usage::Diffuse, I::Encoding::Rgba, append, true);
    if (!img.valid) return false;
    const auto repeat = stage.texture.image->GetDeclaredRepeat();
    if (repeat != TR_REPEAT && repeat != TR_CLAMP && repeat != TR_CLAMP_TO_ZERO) return false;
    out.image[0] = img.bindlessIndex;
    out.image[1] = uint32_t(img.encoding == I::Encoding::YCoCg);
    out.image[2] = repeat == TR_REPEAT ? 0u : repeat == TR_CLAMP ? 1u : 2u;
    out.image[3] = stage.vertexColor == SVC_MODULATE ? 1u :
        stage.vertexColor == SVC_INVERSE_MODULATE ? 2u : 0u;
    for (int c = 0; c < 3; ++c) {
      const float value = regs[stage.color.registers[c]];
      if (!std::isfinite(value)) return false;
      out.rgb[c] = std::clamp(value, 0.f, 1.f);
    }
    if (stage.texture.hasMatrix) {
      for (int c = 0; c < 3; ++c) {
        out.s[c] = regs[stage.texture.matrix[0][c]];
        out.t[c] = regs[stage.texture.matrix[1][c]];
        if (!std::isfinite(out.s[c]) || !std::isfinite(out.t[c])) return false;
      }
      if (std::abs(out.s[2]) > 40.f) out.s[2] -= std::trunc(out.s[2]);
      if (std::abs(out.t[2]) > 40.f) out.t[2] -= std::trunc(out.t[2]);
    }
  }
  return bump && (diffuse.image[0] != gpu::Absent || specular.image[0] != gpu::Absent);
}

struct SpectrumSpillDraw {
  gpu::Affine transform;
  SpectrumLobe diffuse;
  gpu::Uint4 address; // Triangle start, count, light stage, authored cull
  std::array<float,4> distribution; // Cumulative weight, area, incident peak, reserved
};
static_assert(sizeof(SpectrumSpillDraw) == gpu::SpectrumSpillDrawRows*sizeof(gpu::Uint4));
static_assert(sizeof(SpectrumLightBinding) == gpu::SpectrumSpillLightRows*sizeof(gpu::Uint4));

template<class T>
void AppendSpectrumSpillRows(std::vector<gpu::Uint4> &rows, const T *data, size_t count) {
  static_assert(sizeof(T)%sizeof(gpu::Uint4)==0);
  const size_t start = rows.size();
  rows.resize(start+count*(sizeof(T)/sizeof(gpu::Uint4)));
  if (count) std::memcpy(rows.data()+start,data,count*sizeof(T));
}

void CaptureSpectrumSpill(SpectrumFrame &frame, const std::vector<SpectrumLight> &lights, float gain) {
  if (!(gain>0.f)) return;
  std::vector<SpectrumSpillDraw> draws;
  std::vector<SpectrumSpillTriangle> triangles;
  std::map<const SpectrumMesh *,uint32_t> positions;
  float totalWeight = 0.f;
  for (const auto &draw : frame.draws) {
    const auto &mesh = *draw.mesh;
    if (draw.diffuse.image[0]==gpu::Absent || mesh.spillTriangles.empty() ||
        std::max({draw.diffuse.rgb[0],draw.diffuse.rgb[1],draw.diffuse.rgb[2]})<=0.f) continue;
    // The proposal uses the cached local triangle areas. Render entity
    // axes are rigid; decline a scaled/sheared matrix rather than change
    // the area measure used by the estimator.
    const auto &transform = draw.transform;
    const idVec3 r0(transform.row0[0],transform.row0[1],transform.row0[2]);
    const idVec3 r1(transform.row1[0],transform.row1[1],transform.row1[2]);
    const idVec3 r2(transform.row2[0],transform.row2[1],transform.row2[2]);
    const auto unit = [](const idVec3 &row) { return std::abs(row.LengthSqr()-1.f)<1e-3f; };
    if (!(unit(r0) && unit(r1) && unit(r2) && std::abs(r0*r1)<1e-3f &&
          std::abs(r0*r2)<1e-3f && std::abs(r1*r2)<1e-3f)) continue;

    const auto &rgb = lights[draw.light].binding.rgb;
    const float peak = std::max({rgb[0],rgb[1],rgb[2]});
    const float area = mesh.spillTriangles.back().cumulativeArea;
    const float next = totalWeight+area*peak;
    if (!(next>totalWeight) || !std::isfinite(next)) continue;
    const auto [slot,added] = positions.try_emplace(&mesh,uint32_t(triangles.size()));
    if (added) {
      if (mesh.spillTriangles.size()>gpu::SpectrumSpillMaxTriangles-triangles.size()) {
        // Reject the overflowed publication as a unit. The independent
        // picture retains its original coverage and budget.
        return;
      }
      triangles.insert(triangles.end(),mesh.spillTriangles.begin(),mesh.spillTriangles.end());
    }
    draws.push_back({transform,draw.diffuse,
        {slot->second,uint32_t(mesh.spillTriangles.size()),draw.light,draw.cull},
        {next,area,peak,0.f}});
    totalWeight = next;
  }
  if (draws.empty()) return;
  auto &rows = frame.spillRows;
  rows.reserve(1+lights.size()*gpu::SpectrumSpillLightRows+
      draws.size()*gpu::SpectrumSpillDrawRows+triangles.size()*gpu::SpectrumSpillTriangleRows);
  rows.emplace_back();
  for (const auto &light : lights) AppendSpectrumSpillRows(rows,&light.binding,1);
  const auto drawBase = uint32_t(rows.size());
  AppendSpectrumSpillRows(rows,draws.data(),draws.size());
  const auto triangleBase = uint32_t(rows.size());
  AppendSpectrumSpillRows(rows,triangles.data(),triangles.size());
  uint32_t gainBits;
  std::memcpy(&gainBits,&gain,sizeof(gainBits));
  rows[0] = {uint32_t(draws.size()),drawBase,triangleBase,gainBits};
}

std::shared_ptr<const SpectrumFrame> PrepareSpectrumWriting(idRenderWorldLocal &world,
    const renderView_t &view, const CompiledWorldPublication &map,
    const UnifiedRigidRuntime &rigid, const std::vector<SpectrumLight> &lights,
    UnifiedShadingCache &cache, UnifiedShadingAppend &append) {
  if (lights.empty() || r_skipDecals.GetBool() ||
      (map.spectrumAreas.empty() && rigid.table.SpectrumOwners().empty())) return {};
  auto frame = std::make_shared<SpectrumFrame>();
  uint32_t indices = 0;
  auto add = [&](const SpectrumMeshes &meshes, const renderEntity_t &owner,
                 const gpu::Affine &transform) {
    struct Lobes { SpectrumLobe diffuse, specular; bool valid = false; };
    std::map<const idMaterial *, Lobes> stages;
    for (const auto &mesh : meshes) {
      const auto &material = *mesh->material;
      if (frame->draws.size() == SpectrumFrame::MaxDraws ||
          mesh->revision != material.CleanMutationVersion()) continue;
      const float *rows[]{transform.row0, transform.row1, transform.row2};
      std::array<float, 3> lo{}, hi{};
      for (int i = 0; i < 3; ++i) {
        lo[i] = hi[i] = rows[i][3];
        for (int j = 0; j < 3; ++j) {
          const float a = rows[i][j] * mesh->mins[j], b = rows[i][j] * mesh->maxs[j];
          lo[i] += std::min(a,b);
          hi[i] += std::max(a,b);
        }
      }
      for (uint32_t i = 0; i < lights.size(); ++i) {
        const auto &light = lights[i];
        if (light.spectrum != material.Spectrum() ||
            lo[0] > light.maxs[0] || hi[0] < light.mins[0] ||
            lo[1] > light.maxs[1] || hi[1] < light.mins[1] ||
            lo[2] > light.maxs[2] || hi[2] < light.mins[2]) continue;
        auto [entry, inserted] = stages.try_emplace(&material);
        auto &lobes = entry->second;
        if (inserted) lobes.valid = ReadSpectrumLobes(material, owner, view, cache, append,
            lobes.diffuse, lobes.specular);
        if (!lobes.valid) break;
        if (frame->draws.size() == SpectrumFrame::MaxDraws ||
            mesh->indices.size() > SpectrumFrame::MaxIndices - indices) return;
        const auto cull = material.GetCullType();
        const SpectrumDraw draw{mesh, transform, lobes.diffuse,
            light.specular ? lobes.specular : SpectrumLobe{},
            i, cull == CT_FRONT_SIDED ? 0u : cull == CT_BACK_SIDED ? 1u : 2u};
        frame->draws.push_back(draw);
        indices += uint32_t(mesh->indices.size());
      }
    }
  };
  const gpu::Affine identity{{1,0,0,0},{0,1,0,0},{0,0,1,0}};
  for (const auto &[slot, area] : map.spectrumAreas) {
    const auto *def = world.ReadCleanEntityDef(int(slot));
    if (def == area.owner && def->CleanOwnedAreaInputs() && def->ReadCleanParms().hModel == area.model)
      add(area.meshes, def->ReadCleanParms(), identity);
  }
  for (const auto slot : rigid.table.SpectrumOwners()) {
    const auto *def = world.ReadCleanEntityDef(int(slot));
    if (!def) continue;
    const auto &owner = def->ReadCleanParms();
    gpu::Affine transform{};
    if (const auto *model = rigid.table.FindSpectrumOwner(int(slot), owner.hModel, rigid.cache, transform))
      add(model->spectrumMeshes, owner, transform);
  }
  if (frame->draws.empty()) return {};
  CaptureSpectrumSpill(*frame,lights,CurrentPtLightScales().emissive);
  return frame;
}
} // namespace
