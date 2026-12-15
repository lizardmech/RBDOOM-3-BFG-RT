// SPDX-License-Identifier: GPL-3.0-or-later
// Optional frame readbacks. Submission and retirement remain with the frame owner.
// Included by ConnectedStaticRenderer.cpp in its private implementation context.

void DiagnosticOutput(nvrhi::IDevice *device, nvrhi::ICommandList *commands,
                      nvrhi::ITexture *ldr) {
  if (!r_cleanStaticEnpro.GetBool() || diagnosticSaved || !diagnosticReceiver || CompiledWarmTiming())
    return;
  if (CompiledMuzzleProbe()) {
    auto &witness = compiledMuzzleWitness;
    if (witness.sampled || !witness.direct || !(witness.stamp == compiledRecordedStamp))
      return;
    auto desc = diagnosticIdentity->getDesc();
    witness.identity = device->createStagingTexture(desc,nvrhi::CpuAccessMode::Read);
    if (!witness.identity) {
      diagnosticReadbackError = "Muzzle receiver staging allocation failed";
      DiagnosticStop("first_error");
      return;
    }
    commands->copyTexture(witness.identity,nvrhi::TextureSlice(),diagnosticIdentity,nvrhi::TextureSlice());
    commands->setTextureState(diagnosticIdentity,nvrhi::AllSubresources,nvrhi::ResourceStates::UnorderedAccess);
    commands->commitBarriers();
    diagnosticDevice = device;
    diagnosticCopy = true;
    return;
  }
  if(r_cleanCompiledWorldOnly.GetBool() && !compiledAccepted && !compiledFirstLdr && ldr) {
    compiledFirstLdr=device->createStagingTexture(ldr->getDesc(),nvrhi::CpuAccessMode::Read);
    if(compiledFirstLdr)commands->copyTexture(compiledFirstLdr,nvrhi::TextureSlice(),ldr,nvrhi::TextureSlice());
    commands->setTextureState(ldr,nvrhi::AllSubresources,nvrhi::ResourceStates::RenderTarget);
    commands->commitBarriers();
  }
  try {
    if(false && compiledAccepted==1 && !compiledClosedDoorIdentity) {
      if(!diagnosticIdentity)throw std::runtime_error("Compiled door receiver identity is unavailable");
      auto desc=diagnosticIdentity->getDesc();
      compiledClosedDoorIdentity=device->createStagingTexture(desc,nvrhi::CpuAccessMode::Read);
      if(!compiledClosedDoorIdentity)throw std::runtime_error("Compiled door closed readback allocation failed");
      commands->copyTexture(compiledClosedDoorIdentity,nvrhi::TextureSlice(),diagnosticIdentity,nvrhi::TextureSlice());
      if(CompiledSkinDoorProbe()) {
        auto position = diagnosticReceiver->getDesc();
        position.arraySize=1;
        position.dimension=nvrhi::TextureDimension::Texture2D;
        position.isUAV=false;
        compiledClosedDoorPosition=device->createStagingTexture(position,nvrhi::CpuAccessMode::Read);
        if(!compiledClosedDoorPosition)throw std::runtime_error("Closed skin door position staging allocation failed");
        commands->copyTexture(compiledClosedDoorPosition,nvrhi::TextureSlice(),diagnosticReceiver,nvrhi::TextureSlice());
      }
    }
    const auto target = uint32_t(r_cleanStaticEnproFrames.GetInteger());
    if(compiledSkinViewsReady && compiledAccepted+2==target && !compiledRedReadback.stamp.Valid()) {
      if(!diagnosticIdentity || !compiledSkinRecordedMovers || !compiledRecordedStamp.Valid())
        throw std::runtime_error("Red skin witness has no recorded scene");
      auto copy = [&](nvrhi::ITexture* input, uint32_t plane) {
        auto desc=input->getDesc();
        desc.arraySize=1;
        desc.dimension=nvrhi::TextureDimension::Texture2D;
        desc.isUAV=false;
        auto output=device->createStagingTexture(desc,nvrhi::CpuAccessMode::Read);
        if(!output)throw std::runtime_error("Red skin witness staging allocation failed");
        auto slice=nvrhi::TextureSlice();
        slice.arraySlice=plane;
        commands->copyTexture(output,nvrhi::TextureSlice(),input,slice);
        return output;
      };
      compiledRedReadback.identity=copy(diagnosticIdentity,0);
      compiledRedReadback.position=copy(diagnosticReceiver,0);
      compiledRedReadback.flags=copy(diagnosticReceiver,3);
      compiledRedReadback.albedo=copy(diagnosticReceiver,4);
      compiledRedReadback.movers=compiledSkinRecordedMovers;
      compiledRedReadback.stamp=compiledRecordedStamp;
      compiledRedReadback.camera=compiledRecordedCamera;
    }
    if (SubmittedGpuFrames() + 1 < target) return;
    if (diagnosticCopy) {
      if (diagnosticScene) {
        // Only the explicit diagnostic display omits these overlays; do not
        // alter native fade state, game state, camera or normal composition.
        commands->copyTexture(ldr, nvrhi::TextureSlice(), diagnosticScene,
                              nvrhi::TextureSlice());
        diagnosticOverlayOmitted = true;
      }
      if (!diagnosticDisplayed) {
        diagnosticDisplayed = device->createStagingTexture(
            ldr->getDesc(), nvrhi::CpuAccessMode::Read);
        if (!diagnosticDisplayed)
          throw std::runtime_error(
              "Displayed diagnostic staging allocation failed");
        commands->copyTexture(diagnosticDisplayed, nvrhi::TextureSlice(), ldr,
                              nvrhi::TextureSlice());
      }
      // The pinned NVRHI tracks graphics binding states only when binding sets
      // change. A cached final blit binding cannot restore this copy's layout.
      commands->setTextureState(ldr, nvrhi::AllSubresources,
                                nvrhi::ResourceStates::ShaderResource);
      commands->commitBarriers();
      return;
    }
    const auto &d = ldr->getDesc();
    if (d.format != nvrhi::Format::RGBA8_UNORM &&
        d.format != nvrhi::Format::SRGBA8_UNORM &&
        d.format != nvrhi::Format::BGRA8_UNORM &&
        d.format != nvrhi::Format::SBGRA8_UNORM) {
      diagnosticReadbackError = "Unsupported actual LDR readback format";
      DiagnosticStop("first_error");
      return;
    }
    diagnosticLdr = device->createStagingTexture(d, nvrhi::CpuAccessMode::Read);
    if (r_cleanStaticEnproSceneOnly.GetBool()) {
      auto scene = d;
      scene.debugName = "explicit diagnostic pre-GUI scene";
      scene.keepInitialState = false;
      scene.initialState = nvrhi::ResourceStates::Common;
      diagnosticScene = device->createTexture(scene);
      if (!diagnosticScene)
        throw std::runtime_error("Diagnostic scene display allocation failed");
      commands->copyTexture(diagnosticScene, nvrhi::TextureSlice(), ldr,
                            nvrhi::TextureSlice());
    }
    auto flags = diagnosticReceiver->getDesc();
    flags.arraySize = 1;
    flags.dimension = nvrhi::TextureDimension::Texture2D;
    flags.isUAV = false;
    diagnosticFlags =
        device->createStagingTexture(flags, nvrhi::CpuAccessMode::Read);
    if (!diagnosticLdr || !diagnosticFlags) {
      diagnosticReadbackError = "Diagnostic readback allocation failed";
      DiagnosticStop("first_error");
      return;
    }
    commands->copyTexture(diagnosticLdr, nvrhi::TextureSlice(), ldr,
                          nvrhi::TextureSlice());
    nvrhi::TextureSlice source;
    source.arraySlice = 3;
    commands->copyTexture(diagnosticFlags, nvrhi::TextureSlice(),
                          diagnosticReceiver, source);
    if(r_cleanCompiledWorldOnly.GetBool()) {
      if(!diagnosticIdentity)throw std::runtime_error("Compiled world material identity is unavailable");
      auto identityDesc=diagnosticIdentity->getDesc();
      identityDesc.arraySize=1;
      identityDesc.dimension=nvrhi::TextureDimension::Texture2D;
      identityDesc.isUAV=false;
      diagnosticIdentityReadback=device->createStagingTexture(identityDesc,nvrhi::CpuAccessMode::Read);
      compiledAlbedoReadback=device->createStagingTexture(flags,nvrhi::CpuAccessMode::Read);
      if(!diagnosticIdentityReadback || !compiledAlbedoReadback)
        throw std::runtime_error("Compiled world surface readback allocation failed");
      commands->copyTexture(diagnosticIdentityReadback,nvrhi::TextureSlice(),diagnosticIdentity,nvrhi::TextureSlice());
      auto albedo=nvrhi::TextureSlice();
      albedo.arraySlice=4;
      commands->copyTexture(compiledAlbedoReadback,nvrhi::TextureSlice(),diagnosticReceiver,albedo);
      if(compiledWorld && (compiledWorld->cutoutWitness || compiledWorld->propProbe || CompiledSkinDoorProbe())) {
        diagnosticPositionReadback=device->createStagingTexture(flags,nvrhi::CpuAccessMode::Read);
        if(!diagnosticPositionReadback)throw std::runtime_error("Compiled witness position staging allocation failed");
        commands->copyTexture(diagnosticPositionReadback,nvrhi::TextureSlice(),diagnosticReceiver,nvrhi::TextureSlice());
      }
      if(r_cleanCompiledEmission.GetBool()) {
        if(!compiledEmissionOutput)throw std::runtime_error("Compiled primary emission output is unavailable");
        auto desc=compiledEmissionOutput->getDesc();
        desc.isUAV=false;
        compiledEmissionReadback=device->createStagingTexture(desc,nvrhi::CpuAccessMode::Read);
        if(!compiledEmissionReadback)throw std::runtime_error("Compiled primary emission staging allocation failed");
        commands->copyTexture(compiledEmissionReadback,nvrhi::TextureSlice(),compiledEmissionOutput,nvrhi::TextureSlice());
      }
    }
    if (r_cleanStaticEnproHistoryProbe.GetBool() || r_cleanCompiledAuthoredLights.GetBool()) {
      if (!diagnosticHdr) throw std::runtime_error("HDR probe has no current publication");
      diagnosticHdrReadback = device->createStagingTexture(
          diagnosticHdr->getDesc(), nvrhi::CpuAccessMode::Read);
      if (!diagnosticHdrReadback)
        throw std::runtime_error("HDR probe staging allocation failed");
      commands->copyTexture(diagnosticHdrReadback, nvrhi::TextureSlice(),
                            diagnosticHdr, nvrhi::TextureSlice());
    }
    if (r_cleanStaticEnproHistoryProbe.GetBool()) {
      if (!diagnosticHistory || !diagnosticNee)
        throw std::runtime_error("History probe has no current publication");
      auto copy = [&](nvrhi::IBuffer *src, nvrhi::BufferHandle &dst) {
        const uint64_t bytes = src->getDesc().byteSize;
        if (bytes > 128ull * 1024 * 1024)
          throw std::runtime_error(
              "Final diagnostic buffer exceeds 128 MiB probe bound");
        nvrhi::BufferDesc desc;
        desc.byteSize = bytes;
        desc.cpuAccess = nvrhi::CpuAccessMode::Read;
        desc.initialState = nvrhi::ResourceStates::CopyDest;
        desc.keepInitialState = true;
        desc.debugName = "bounded final native history probe";
        dst = device->createBuffer(desc);
        if (!dst)
          throw std::runtime_error("History probe staging allocation failed");
        commands->copyBuffer(dst, 0, src, 0, bytes);
      };
      copy(diagnosticHistory, diagnosticHistoryReadback);
      copy(diagnosticNee, diagnosticNeeReadback);
      copy(diagnosticResponse,diagnosticResponseReadback);copy(diagnosticCoverage,diagnosticCoverageReadback);
      for(size_t i=0;i<diagnosticSkin.size();++i)if(diagnosticSkin[i])copy(diagnosticSkin[i],diagnosticSkinReadback[i]);
      auto receiverDesc=diagnosticReceiver->getDesc();receiverDesc.arraySize=1;receiverDesc.dimension=nvrhi::TextureDimension::Texture2D;receiverDesc.isUAV=false;
      diagnosticPositionReadback=device->createStagingTexture(receiverDesc,nvrhi::CpuAccessMode::Read);
      diagnosticIdentityReadback=device->createStagingTexture(receiverDesc,nvrhi::CpuAccessMode::Read);
      if(!diagnosticPositionReadback || !diagnosticIdentityReadback || !diagnosticIdentity)throw std::runtime_error("Cutout receiver readback allocation failed");
      commands->copyTexture(diagnosticPositionReadback,nvrhi::TextureSlice(),diagnosticReceiver,nvrhi::TextureSlice());
      commands->copyTexture(diagnosticIdentityReadback,nvrhi::TextureSlice(),diagnosticIdentity,nvrhi::TextureSlice());
    }
    diagnosticDevice = device;
    diagnosticCopy = true;
    // First invocation is before native GUI composition into this target.
    commands->setTextureState(ldr, nvrhi::AllSubresources,
                              nvrhi::ResourceStates::RenderTarget);
    commands->commitBarriers();
  } catch (const std::exception &e) {
    diagnosticReadbackError = e.what();
    DiagnosticStop("first_error");
  }
}
