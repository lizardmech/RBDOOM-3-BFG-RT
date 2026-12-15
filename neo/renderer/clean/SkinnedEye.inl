// SPDX-License-Identifier: GPL-3.0-or-later
// Included inside UnifiedSkinnedScene's private namespace. As in native
// R_EyeballDeform, two disconnected triangles define aim and roll. They are
// controls, not surfaces. A surface ordinal is *not* a corner offset.
bool PrepareSkinnedEye(const idMaterial &material, NativeTriangleView mesh, uint32_t jointCount,
                       uint32_t firstVertex, UnifiedShadingCache &shading, UnifiedShadingAppend &append,
                       SkinnedVariantEntry::Eye &eye, std::vector<uint32_t> &aperture,
                       uint32_t &materialIndex, uint32_t &candidateFlags) {
  if (!material.CleanMutationComplete() || material.GetState() != DS_PARSED ||
      material.TestMaterialFlag(MF_DEFAULTED) || !material.IsDrawn() ||
      material.Coverage() != MC_TRANSLUCENT || material.GetCullType() != CT_FRONT_SIDED ||
      material.SurfaceCastsShadow() || material.HasGui() || material.GetEntityGui() ||
      material.HasSubview() || !mesh || !mesh.Vertices() || !mesh.Indices() ||
      mesh.NumIndexes() < 12 || mesh.NumIndexes() > 36 || mesh.NumIndexes() % 3 ||
      mesh.NumVerts() <= 0 || mesh.NumVerts() > 64) return false;

  // Only a single RGB stage. An alpha-only prelude cannot affect either
  // DST_COLOR,ZERO or ONE,ONE. Reject other composites instead of guessing.
  bool add = false;
  ClassifiedSurfaceMaterial iris;
  for (int i = 0; i < material.GetNumStages(); ++i) {
    const auto &s = *material.GetStage(i);
    if (s.newStage || s.stencilStage || s.lighting != SL_AMBIENT || s.hasAlphaTest) return false;
    if ((s.drawStateBits & GLS_COLORMASK) == GLS_COLORMASK) continue;
    const auto blend = s.drawStateBits & (GLS_SRCBLEND_BITS | GLS_DSTBLEND_BITS);
    add = blend == (GLS_SRCBLEND_ONE | GLS_DSTBLEND_ONE);
    if (eye.stage >= 0 || (!add && blend != (GLS_SRCBLEND_DST_COLOR | GLS_DSTBLEND_ZERO)) ||
        (s.drawStateBits & GLS_COLORMASK) || s.vertexColor != SVC_IGNORE ||
        !s.texture.image || s.texture.texgen != TG_EXPLICIT || s.texture.cinematic ||
        s.texture.dynamic != DI_STATIC) return false;
    for (int c = 0; c < 3; ++c) {
      float tint;
      if (!material.ReadLiteralRegister(s.color.registers[c], tint) ||
          !std::isfinite(tint) || !(tint > 0.0f) || tint > 1.0f) return false;
      eye.tint[c] = tint;
      if (add) iris.emissiveColor[c] = tint;
      else iris.diffuseTint[c] = tint;
    }
    eye.stage = i;
  }
  if (eye.stage < 0) return false;

  // Cold vertex-connected components, independent of source triangle order.
  const auto *index = mesh.Indices();
  const auto *vertex = mesh.Vertices();
  int group[64];
  for (int i = 0; i < mesh.NumVerts(); ++i) group[i] = i;
  for (int i = 0; i < mesh.NumIndexes(); ++i) {
    if (index[i] >= mesh.NumVerts()) return false;
    for (int k = 0; k < 4; ++k)
      if (vertex[index[i]].color[k] >= jointCount) return false;
    const int from = group[index[i]], to = group[index[i - i % 3]];
    if (from != to)
      for (int v = 0; v < mesh.NumVerts(); ++v) if (group[v] == from) group[v] = to;
  }
  int counts[64]{};
  for (int i = 0; i < mesh.NumIndexes(); i += 3) ++counts[group[index[i]]];
  int controls = 0, body = -1;
  for (int i = 0; i < mesh.NumIndexes(); i += 3) {
    const int part = group[index[i]];
    if (counts[part] == 1) {
      if (controls >= 2) return false;
      for (int k = 0; k < 3; ++k) eye.controls[controls][k] = vertex[index[i+k]];
      ++controls;
    } else {
      if (body != -1 && body != part) return false;
      body = part;
      eye.faces.push_back({vertex[index[i]],vertex[index[i+1]],vertex[index[i+2]]});
      for (int k = 0; k < 3; ++k) aperture.push_back(firstVertex + index[i+k]);
    }
  }
  if (controls != 2 || body == -1) return false;
  for (int v = 0; v < mesh.NumVerts(); ++v)
    if (group[v] == body) eye.aperture.push_back(vertex[v]);
  eye.add = add;
  eye.material = &material;
  eye.revision = material.CleanMutationVersion();

  // Keep the keyed geometry as a fallback for unsupported poses, using the
  // existing RGB cutout policies instead of a second ray or a display pass.
  using Key = UnifiedShadingCache::DiffuseKey;
  const auto key = add ? Key::Black : Key::White;
  iris.surfaceClass = SurfaceClass::Cutout;
  iris.diffuse = material.GetStage(eye.stage)->texture.image;
  iris.alphaCutoff = 0.05f;
  if (add) {
    iris.emissiveEnabled = iris.pureAdditiveEmitter = true;
    iris.emissive = iris.additiveArtwork = iris.diffuse;
    iris.artworkPower = gpu::ArtworkConstantPower;
  }
  materialIndex = shading.ResolveAndEncodeSurface(iris, append, true, false, false,
      nullptr, nullptr, false, false, false, false, false, false, key);
  if (materialIndex == gpu::Absent) return false;
  // Both filter and add are native ambient stages. TD_DEFAULT is stored
  // as Emission/Rgba even for a multiply. Reuse the keyed material's exact
  // resident image for the lifetime of this variant, independent of blend.
  const auto image = shading.ResolveDiffuse(iris.diffuse, append);
  if (!image.valid || image.encoding != native_frontend::Image::Encoding::Rgba) return false;
  eye.imageIndex = image.bindlessIndex;
  candidateFlags = 1u | uint32_t(key) | gpu::CandidateNoEmitterShadow;
  if (cvarSystem->GetCVarBool("r_cleanNativeCoverage"))
    common->Printf("PT skinned iris admitted: material=%s image=%s blend=%s triangles=%u response=%u\n",
        material.GetName(), iris.diffuse->GetName(), add ? "add" : "filter",
        uint32_t(aperture.size() / 3), materialIndex);
  return true;
}

std::array<float, 8> PoseEyePlanes(const SkinnedVariantEntry::Eye &eye, const idJointMat *joints,
                                  const renderEntity_t &owner, const renderView_t &view, float time) {
  // Zero planes select the neutral corner on a collapsed or disabled rig.
  const auto &material = *eye.material;
  if (eye.revision != material.CleanMutationVersion() || !material.CleanMutationComplete() ||
      material.GetNumRegisters() > MAX_EXPRESSION_REGISTERS) return {};
  float evaluated[MAX_EXPRESSION_REGISTERS];
  const float *regs = material.ConstantRegisters();
  if (!regs) {
    if (material.CleanEvaluateRegisters(evaluated, owner.shaderParms, view.shaderParms,
        time, owner.referenceSound, 1024) != CleanMaterialEvalStatus::Complete) return {};
    regs = evaluated;
  }
  const auto &stage = *material.GetStage(eye.stage);
  if (regs[stage.conditionRegister] == 0.0f) return {};
  idBounds bounds;
  bounds.Clear();
  for (const auto &v : eye.aperture)
    bounds.AddPoint(idDrawVert::GetSkinnedDrawVertPosition(v, joints));
  const idVec3 center = bounds.GetCenter();
  idVec3 marker[2][3], mid[2];
  for (int j = 0; j < 2; ++j) {
    bounds.Clear();
    for (int i = 0; i < 3; ++i) {
      marker[j][i] = idDrawVert::GetSkinnedDrawVertPosition(eye.controls[j][i], joints);
      bounds.AddPoint(marker[j][i]);
    }
    mid[j] = bounds.GetCenter();
  }
  const int nearIndex = (mid[0]-center).LengthSqr() <= (mid[1]-center).LengthSqr() ? 0 : 1;
  const auto &p = marker[nearIndex];
  const idVec3 origin = mid[nearIndex];
  idVec3 gaze = mid[1-nearIndex] - origin;
  if (!(gaze.LengthSqr() > 1.0e-10f)) return {};
  gaze.Normalize();
  idVec3 s = (p[1]-p[0]).Cross(p[2]-p[0]);
  s -= gaze * (s * gaze);
  if (!(s.LengthSqr() > 1.0e-14f)) return {};
  s.Normalize();
  const idVec3 t = s.Cross(gaze);
  // Fold the evaluated texture matrix into two model-space affine planes.
  // Dot with posed positions, so gaze follows joints and blinking crops
  // the image instead of stretching the pupil along with the eyelids.
  std::array<float, 8> result;
  const auto &tex = stage.texture;
  for (int i = 0; i < 2; ++i) {
    const float a = tex.hasMatrix ? regs[tex.matrix[i][0]] : float(i == 0);
    const float b = tex.hasMatrix ? regs[tex.matrix[i][1]] : float(i == 1);
    const float c = tex.hasMatrix ? regs[tex.matrix[i][2]] : 0.0f;
    const idVec3 axis = s * a + t * b;
    for (int k = 0; k < 3; ++k) result[4*i+k] = axis[k];
    result[4*i+3] = 0.5f * (a+b) + c - origin * axis;
  }
  for (float x : result) if (!std::isfinite(x)) return {};
  return result;
}
