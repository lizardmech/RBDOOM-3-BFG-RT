// SPDX-License-Identifier: GPL-3.0-or-later
// Included by CompiledProjectedDecals.inl. Native overlays retain the UVs
// of the pose at impact, while each published chart follows the new pose.

idVec3 PosedOverlayPoint(const idDrawVert &v,const gpu::Affine *joints,unsigned count) {
  idVec3 result(0,0,0);
  for (unsigned k=0;k<4;++k) {
    const unsigned j=v.color[k];
    if (v.color2[k] && j<count)
      result+=CardAffinePoint(v.xyz,joints[j])*(float(v.color2[k])/255.f);
  }
  return result;
}

// Only on an actual hit. Use native mesh order for the eight-surface ring,
// even if the PT variant groups cutouts after opaque surfaces.
void ProjectPosedWounds(idRenderModelOverlay &ring,const idRenderModelMD5 &model,int time,
    const SkinnedVariantEntry &variant,const gpu::Affine *joints,unsigned count) {
  std::vector<overlayPoseSurface_t> surfaces;
  std::vector<idVec3> vertices(variant.totalVertices);
  size_t first=0;
  for (const auto &range : variant.overlayReceivers) {
    const auto mesh=model.ReadCleanBindSurface(int(range.ordinal)).Geometry();
    if (!mesh || !mesh.Vertices() || !mesh.Indices() || mesh.NumVerts()<=0 ||
        mesh.NumIndexes()!=int(3*range.count) || size_t(mesh.NumVerts())>vertices.size()-first ||
        !range.permanentMaterial ||
        range.permanentMaterial->CleanMutationVersion()!=range.permanentMaterialRevision) continue;
    auto *points=vertices.data()+first;
    for (int i=0;i<mesh.NumVerts();++i)
      points[i]=PosedOverlayPoint(mesh.Vertices()[i],joints,count);
    surfaces.push_back({int(range.ordinal),points,mesh.NumVerts(),mesh.Indices(),mesh.NumIndexes()});
    first+=mesh.NumVerts();
  }
  if (surfaces.empty()) return;
  std::sort(surfaces.begin(),surfaces.end(),[](const auto &a,const auto &b){return a.surfaceId<b.surfaceId;});
  ring.CreateDeferredOverlays(nullptr,surfaces.data(),int(surfaces.size()),time);
}

ProjectedStages ReadWoundStages(const idMaterial &material,const renderEntity_t &owner,
    const renderView_t &view,UnifiedShadingCache &shading,UnifiedShadingAppend &append) {
  auto stages=ReadProjectedDecalStages(material,owner,view,shading,append);
  if (!stages.count) {
    const auto recipe=ReadLiquidPoolRecipe(material);
    if (recipe) stages=ReadProjectedDecalStages(material,owner,view,shading,append,nullptr,recipe.pigment);
  }
  // Whole native triangles keep UVs outside [0,1]. Only the clamped
  // non-emitting pigment response is defined for this path. Joint bytes
  // in MD5 vertex colours are not a depth/lifetime tint.
  if (stages.count!=1) return {};
  const auto flags=stages.rows.front().x;
  if ((flags & (ProjectedRepeat|ProjectedBlackBorder|ProjectedVertexColor)) ||
      (flags&7u)>uint32_t(ProjectedBlend::InverseRgb)) return {};
  return stages;
}

size_t ProjectedRowsWithSpill(const ProjectedCharts &charts,size_t permanentSpillCount) {
  size_t rows=1+charts.size()+5*permanentSpillCount;
  for (const auto &[key,batches] : charts) {
    bool spill=false;
    for (const auto &batch : batches) {
      rows+=1+batch.stages.rows.size()+4*batch.footprints.size();
      spill|=batch.stages.additive;
    }
    if (spill) rows+=5;
  }
  return rows;
}

// Reproject the actual aperture, never the control triangles. The admitted
// skin palette and dense instance are identical to those used for wounds.
// Multiple backing triangles may share the eye, but a second possible head
// surface, an unproven backing or a full row bank keeps the keyed iris.
void AppendPosedEyes(UnifiedSkinnedFrameUpdate &skin,const OwnedNativeRoot &root,
    ProjectedCharts &charts,std::vector<gpu::Uint4> &irisRows,size_t permanentSpillCount) {
  size_t rows=ProjectedRowsWithSpill(charts,permanentSpillCount);
  const float scale=1.75f*(root.emission.Enabled() ? root.emission.scale : 1.f);
  const uint32_t gains=F32toF16(scale*ptEmissiveViewGain) |
      (uint32_t(F32toF16(scale*ptLightScales.emissive))<<16);
  for (const auto dense : skin.eyeSlots) {
    auto &slot=skin.activeSlots[dense];
    if (!slot.variant || slot.isViewmodel || !slot.jointCount ||
        size_t(slot.currentJointOffset)+slot.jointCount>skin.currentJoints.size()) continue;
    const auto *joints=skin.currentJoints.data()+slot.currentJointOffset;
    const uint32_t instance=2u+root.preparedStatic->rigidCount+dense;
    for (size_t e=0;e<slot.variant->eyes.size();++e) {
      const auto &eye=slot.variant->eyes[e];
      const auto &planes=slot.eyePlanes[e];
      if (eye.nearby.empty() || eye.revision!=eye.material->CleanMutationVersion() ||
          !eye.material->CleanMutationComplete() || planes==std::array<float,8>{}) continue;
      const auto &stage=*eye.material->GetStage(eye.stage);
      const auto repeat=stage.texture.image->GetDeclaredRepeat();
      if (repeat!=TR_REPEAT && repeat!=TR_CLAMP && repeat!=TR_CLAMP_TO_ZERO) continue;
      const auto pose=[&](const auto &face,Triangle &triangle,uint32_t *uv) {
        for (int i=0;i<3;++i) {
          const auto p=PosedOverlayPoint(face[i],joints,slot.jointCount);
          triangle[i]=CardPoint(CardAffinePoint(p,slot.currentTransform));
          if (!uv) continue;
          const auto coord=[&](int j) {
            return p.x*planes[j]+p.y*planes[j+1]+p.z*planes[j+2]+planes[j+3];
          };
          uv[i]=F32toF16(coord(0))|(uint32_t(F32toF16(coord(4)))<<16);
        }
      };
      std::vector<decal_geometry::EyeReceiver> receivers;
      receivers.reserve(eye.nearby.size());
      for (const auto &candidate : eye.nearby) {
        Triangle triangle;
        Chart chart;
        pose(candidate.vertices,triangle,nullptr);
        if (Chart::FromTriangle(triangle,chart))
          receivers.push_back({candidate.primitive,candidate.ordinal,chart});
      }
      decal_geometry::EyeSupport support;
      std::vector<ProjectedFootprint> aperture;
      for (const auto &face : eye.faces) {
        Triangle triangle;
        uint32_t uv[3];
        pose(face,triangle,uv);
        Chart chart;
        if (!Chart::FromTriangle(triangle,chart)) break;
        support.Observe(triangle,chart,receivers);
        // The fourth row is the signed aperture plane instead of vertex
        // colour. Gains are separate from the sampler's physical decal sum.
        aperture.push_back({DecalAffineRow(chart.u,chart.origin),DecalAffineRow(chart.v,chart.origin),
            {uv[0],uv[1],uv[2],gains},DecalAffineRow(chart.normal,chart.origin),bounds_zero});
      }
      const auto surface=support.Resolve(eye.bindSurface);
      if (surface==gpu::Absent || aperture.empty() || aperture.size()!=eye.faces.size()) continue;
      std::vector<ProjectedDecalKey> keys;
      keys.reserve(receivers.size());
      size_t newKeys=0;
      for (const auto &candidate : receivers) if (candidate.ordinal==surface) {
        keys.emplace_back(instance,candidate.primitive);
        newKeys+=!charts.count(keys.back());
      }
      const decal_geometry::EyePayload payload{uint32_t(irisRows.size()),uint32_t(aperture.size())};
      if (!payload.Reserve(rows,charts.size(),keys.size(),newKeys)) continue;
      const uint32_t flags=uint32_t(eye.add ? ProjectedBlend::IrisAdd : ProjectedBlend::IrisFilter) |
          (repeat==TR_REPEAT ? uint32_t(ProjectedRepeat) : 0u) |
          (repeat==TR_CLAMP_TO_ZERO ? uint32_t(ProjectedBlackBorder) : 0u);
      irisRows.push_back({(eye.imageIndex<<ProjectedImageShift)|flags,
          DecalFloat(eye.tint[0]),DecalFloat(eye.tint[1]),DecalFloat(eye.tint[2])});
      for (const auto &face : aperture) irisRows.insert(irisRows.end(),{face.u,face.v,face.uv,face.color});
      for (const auto &key : keys) charts[key].emplace_back().iris=payload;
      slot.eyeOnReceiver[e]=1;
    }
  }
}

void AppendPosedWounds(idRenderWorldLocal &world,const renderView_t &view,
    const UnifiedSkinnedFrameUpdate &skin,uint32_t rigidCount,UnifiedShadingCache &shading,
    UnifiedShadingAppend &append,ProjectedCharts &charts,size_t permanentSpillCount) {
  if (skin.overlaySlots.empty()) return;

  // Preserve ordinary charts and the finite spill directory. Group a
  // complete native overlay before admitting it, never truncate its mesh.
  size_t rows=ProjectedRowsWithSpill(charts,permanentSpillCount);
  for (const auto dense : skin.overlaySlots) {
    const auto &slot=skin.activeSlots[dense];
    const auto *def=world.ReadCleanEntityDef(int(slot.entityHandle));
    if (!def || !def->overlays || !slot.variant) continue;
    auto &ring=*def->overlays;
    const auto &owner=def->ReadCleanParms();
    if (!owner.hModel || typeid(*owner.hModel)!=typeid(idRenderModelMD5) ||
        owner.numJoints<=0 || unsigned(owner.numJoints)>slot.jointCount ||
        size_t(slot.currentJointOffset)+slot.jointCount>skin.currentJoints.size()) continue;
    const auto &model=*static_cast<const idRenderModelMD5 *>(owner.hModel);
    const auto *joints=skin.currentJoints.data()+slot.currentJointOffset;
    const auto &ranges=slot.variant->overlayReceivers;
    const bool projected=ring.HasDeferred();
    if (projected) ProjectPosedWounds(ring,model,view.time[0],*slot.variant,joints,owner.numJoints);

    // Mirror UnifiedSkinnedGpu::PrepareAndRecord. Dense index can change
    // every frame; neither the entity handle nor the BLAS slot is the ID.
    const uint32_t instance=2u+rigidCount+dense;
    const auto before=charts.size();
    std::vector<idVec3> points;
    for (unsigned i=ring.EndEntry();i!=ring.FirstEntry();) {
      const auto &mark=ring.ReadEntry(--i);
      if (!mark.material || !mark.numVerts || !mark.numSourceTriangles ||
          mark.numSourceTriangles>int(gpu::CompiledProjectedDecalCharts)) continue;
      const auto range=std::find_if(ranges.begin(),ranges.end(),
          [&](const auto &r){return int(r.ordinal)==mark.surfaceId;});
      if (range==ranges.end() || !range->permanentMaterial ||
          range->permanentMaterial->CleanMutationVersion()!=range->permanentMaterialRevision) continue;
      const auto mesh=model.ReadCleanBindSurface(mark.surfaceId).Geometry();
      if (!mesh || !mesh.Vertices() || !mesh.Indices() || mark.maxReferencedVertex>=mesh.NumVerts() ||
          mesh.NumIndexes()!=int(3*range->count)) continue;
      const auto stages=ReadWoundStages(*mark.material,owner,view,shading,append);
      if (!stages.count) continue;
      points.resize(mark.numVerts);
      for (int j=0;j<mark.numVerts;++j) {
        const auto &v=mesh.Vertices()[mark.verts[j].vertexNum];
        points[j]=CardAffinePoint(PosedOverlayPoint(v,joints,owner.numJoints),slot.currentTransform);
      }
      size_t extra=0,newKeys=0;
      std::vector<std::pair<ProjectedDecalKey,ProjectedFootprint>> pieces;
      pieces.reserve(mark.numSourceTriangles);
      for (int t=0;t<mark.numSourceTriangles;++t) {
        const uint32_t source=uint32_t(mark.sourceTriangles[t]);
        if (source>=range->count) continue;
        Triangle triangle;
        uint32_t uv[3];
        bool valid=true;
        for (unsigned k=0;k<3;++k) {
          const auto index=mark.indexes[t*3+k];
          const auto &vert=mark.verts[index];
          if (mesh.Indices()[3*source+k]!=vert.vertexNum) { valid=false; break; }
          triangle[k]=CardPoint(points[index]);
          uv[k]=uint32_t(vert.st[0])|(uint32_t(vert.st[1])<<16);
        }
        Chart chart;
        if (!valid || !Chart::FromTriangle(triangle,chart)) continue;
        const ProjectedDecalKey key{instance,range->first+source};
        const bool newKey=!charts.count(key);
        newKeys+=newKey;
        extra+=newKey+1+stages.rows.size()+4;
        if (charts.size()+newKeys>gpu::CompiledProjectedDecalCharts ||
            rows+extra>gpu::CompiledProjectedDecalRows) { pieces.clear(); break; }
        pieces.emplace_back(key,ProjectedFootprint{
            DecalAffineRow(chart.u,chart.origin),DecalAffineRow(chart.v,chart.origin),
            {uv[0],uv[1],uv[2],56u},{~0u,~0u,~0u,0u},bounds_zero});
      }
      // Each mesh triangle has its own key. All its edges belong to the
      // hit triangle, so a shared edge never needs a second owner test.
      if (pieces.empty()) continue;
      rows+=extra;
      for (auto &[key,piece] : pieces) charts[key].push_back({stages,{piece}});
    }
    if (projected && cvarSystem->GetCVarBool("r_cleanNativeCoverage"))
      common->Printf("Compiled posed overlays: owner=%u generation=%llu instance=%u surfaces=%u charts=%u time_ms=%d\n",
          slot.entityHandle,(unsigned long long)slot.generation,instance,ring.EndEntry()-ring.FirstEntry(),
          unsigned(charts.size()-before),view.time[0]);
  }
}
