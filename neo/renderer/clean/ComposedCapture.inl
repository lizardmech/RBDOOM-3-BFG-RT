// SPDX-License-Identifier: GPL-3.0-or-later
// F10 staging, submission receipts and presentation of the captured frame.
// Included by ConnectedStaticRenderer.cpp in its private implementation context.

// One request and one staging allocation in the foreground compiled renderer.
static idCVar r_cleanComposedCapture("r_cleanComposedCapture", "0",
    CVAR_RENDERER | CVAR_BOOL | CVAR_INIT, "Enable on-demand capture from the composed compiled frame");
static idCVar r_cleanComposedCaptureSmoke("r_cleanComposedCaptureSmoke", "0",
    CVAR_RENDERER | CVAR_BOOL | CVAR_INIT, "Owned two-capture verification");

struct ComposedCapture {
  enum class Phase { Idle, Queued, Recorded, Submitted, Presented };
  Phase phase = Phase::Idle;
  RootStamp stamp;
  NativeCameraSnapshot camera;
  nvrhi::IDevice *device = nullptr;
  nvrhi::EventQueryHandle query;
  nvrhi::StagingTextureHandle staging;
  uint64_t deadline = 0, serial = 0;
  uint32_t bank = 0;
  std::string map;
};
static ComposedCapture composedCapture;
static unsigned composedCaptureCount = 0;
static uint64_t lastComposedCaptureSerial = 0;

void CancelComposedCapture() { composedCapture = {}; }

static bool ComposedCaptureAvailable() {
  return r_cleanComposedCapture.GetBool() && inventory_paths::Enabled() &&
      ContinuousCompiledEnpro() && !cvarSystem->GetCVarBool("com_smp") && !failure;
}

void QueueComposedCapture(const idCmdArgs &) {
  auto &capture = composedCapture;
  if(!ComposedCaptureAvailable() || !registeredWorld || !compiledWorld) {
    common->Printf("Composed capture requires an active isolated compiled map.\n");
    return;
  }
  if(capture.phase != ComposedCapture::Phase::Idle) {
    common->Printf("A composed capture is already pending.\n");
    return;
  }
  capture.phase = ComposedCapture::Phase::Queued;
  capture.deadline = Sys_Microseconds() + 5000000;
}

void RecordComposedCapture(nvrhi::IDevice *device, nvrhi::ICommandList *commands,
                           nvrhi::ITexture *source) {
  auto &capture = composedCapture;
  if(capture.phase != ComposedCapture::Phase::Queued || !capture.stamp.Valid()) return;
  const auto &desc = source->getDesc();
  if(!ComposedCaptureAvailable() || !(capture.stamp == compiledRecordedStamp) || !capture.camera.valid ||
     desc.sampleCount != 1 || !desc.width || !desc.height ||
     uint64_t(desc.width) * desc.height > 4096ull * 2160 ||
     (desc.format != nvrhi::Format::RGBA8_UNORM && desc.format != nvrhi::Format::SRGBA8_UNORM)) {
    common->Printf("Composed capture refused the current frame or LDR format.\n");
    CancelComposedCapture();
    return;
  }
  auto staging = device->createStagingTexture(desc,nvrhi::CpuAccessMode::Read);
  auto query = device->createEventQuery();
  if(!staging || !query) {
    common->Printf("Composed capture staging allocation failed.\n");
    CancelComposedCapture();
    return;
  }
  capture.device = device;
  capture.staging = staging;
  capture.query = query;
  capture.map = gameLocal.GetMapName();
  commands->copyTexture(staging,nvrhi::TextureSlice(),source,nvrhi::TextureSlice());
  commands->setTextureState(source,nvrhi::AllSubresources,nvrhi::ResourceStates::ShaderResource);
  commands->commitBarriers();
  capture.phase = ComposedCapture::Phase::Recorded;
}

static void AcceptComposedCapture(uint64_t serial) {
  auto &capture = composedCapture;
  if(capture.phase != ComposedCapture::Phase::Recorded) return;
  const auto &frame = LastGpuFrame();
  if(!serial || frame.serial != serial || !(frame.stamp == capture.stamp)) {
    CancelComposedCapture();
    return;
  }
  capture.serial = serial;
  capture.bank = frame.bank;
  // Vulkan's event records the latest submitted graphics command-list ID.
  capture.device->setEventQuery(capture.query,nvrhi::CommandQueue::Graphics);
  capture.phase = ComposedCapture::Phase::Submitted;
}

static bool WriteComposedCapture(ComposedCapture &capture) {
  const auto &desc = capture.staging->getDesc();
  const auto &camera = capture.camera;
  const size_t rowBytes = size_t(desc.width) * 4;
  std::vector<byte> pixels(rowBytes * desc.height);
  size_t pitch = 0;
  const auto *mapped = static_cast<const byte*>(capture.device->mapStagingTexture(
      capture.staging,nvrhi::TextureSlice(),nvrhi::CpuAccessMode::Read,&pitch));
  if(!mapped) return false;
  if(pitch >= rowBytes)
    for(uint32_t y=0; y<desc.height; ++y)
      std::memcpy(pixels.data()+size_t(y)*rowBytes,mapped+size_t(y)*pitch,rowBytes);
  capture.device->unmapStagingTexture(capture.staging);
  if(pitch < rowBytes) return false;
  // The swapchain blit uses RGB. Keep the PNG opaque regardless of LDR alpha.
  for(size_t i=3; i<pixels.size(); i+=4) pixels[i]=255;

  const auto now = std::chrono::system_clock::now();
  const auto epoch = std::chrono::duration_cast<std::chrono::microseconds>(now.time_since_epoch()).count();
  const auto seconds = std::chrono::system_clock::to_time_t(now);
  std::tm calendar{};
#ifdef _WIN32
  if(gmtime_s(&calendar,&seconds)!=0) return false;
#else
  if(!gmtime_r(&seconds,&calendar)) return false;
#endif
  char utc[32]{};
  if(!std::strftime(utc,sizeof(utc),"%Y-%m-%dT%H:%M:%SZ",&calendar)) return false;
  const std::string stem = "screenshots/composed-" + std::to_string(epoch) + "-" +
      std::to_string(capture.stamp.world) + "-" + std::to_string(capture.serial);
  const auto image = stem + ".png", metadata = stem + ".json";
  const auto imageTemp = stem + ".png.part", metadataTemp = stem + ".json.part";

  rapidjson::StringBuffer buffer;
  rapidjson::Writer<rapidjson::StringBuffer> json(buffer);
  json.StartObject();
  json.Key("utc"); json.String(utc);
  json.Key("utc_epoch_us"); json.Int64(epoch);
  json.Key("map"); json.String(capture.map.c_str());
  json.Key("world"); json.Uint64(capture.stamp.world);
  json.Key("root"); json.Uint64(capture.stamp.root);
  json.Key("serial"); json.Uint64(capture.serial);
  json.Key("bank"); json.Uint(capture.bank);
  json.Key("width"); json.Uint(desc.width);
  json.Key("height"); json.Uint(desc.height);
  json.Key("view_id"); json.Int(camera.viewId);
  json.Key("view_time"); json.Int(camera.time[0]);
  json.Key("origin"); json.StartArray();
  for(float value:camera.origin) json.Double(value);
  json.EndArray();
  json.Key("axis"); json.StartArray();
  for(const auto &axis:camera.axes) {
    json.StartArray();
    for(float value:axis) json.Double(value);
    json.EndArray();
  }
  json.EndArray();
  json.Key("fov_x"); json.Double(camera.fovX);
  json.Key("fov_y"); json.Double(camera.fovY);
  json.EndObject();

  R_WritePNG(imageTemp.c_str(),pixels.data(),4,desc.width,desc.height,"fs_savepath");
  // Only publish complete PNG streams. The JSON is the pair's commit marker.
  const auto imageComplete = [&] {
    idFileLocal file(fileSystem->OpenFileRead(imageTemp.c_str(),false));
    byte tail[8]{};
    const byte iend[] = {0x49,0x45,0x4e,0x44,0xae,0x42,0x60,0x82};
    return file!=nullptr && file->Length()>24 && file->Seek(-8,FS_SEEK_END)==0 &&
        file->Read(tail,sizeof(tail))==sizeof(tail) && std::memcmp(tail,iend,sizeof(tail))==0;
  }();
  if(!imageComplete || fileSystem->WriteFile(metadataTemp.c_str(),buffer.GetString(),
         int(buffer.GetSize()),"fs_savepath") != int(buffer.GetSize()) ||
     !fileSystem->RenameFile(imageTemp.c_str(),image.c_str(),"fs_savepath")) {
    fileSystem->RemoveFile(imageTemp.c_str());
    fileSystem->RemoveFile(metadataTemp.c_str());
    return false;
  }
  if(!fileSystem->RenameFile(metadataTemp.c_str(),metadata.c_str(),"fs_savepath")) {
    fileSystem->RemoveFile(image.c_str());
    fileSystem->RemoveFile(metadataTemp.c_str());
    return false;
  }
  common->Printf("Composed capture saved: serial=%llu bank=%u file=%s\n",
      (unsigned long long)capture.serial,capture.bank,image.c_str());
  return true;
}

void ComposedCapturePresent(bool accepted) {
  auto &capture = composedCapture;
  if(capture.phase == ComposedCapture::Phase::Idle) return;
  if(!accepted || !ComposedCaptureAvailable() || Sys_Microseconds()>=capture.deadline) {
    CancelComposedCapture();
    return;
  }
  if(capture.phase == ComposedCapture::Phase::Submitted) capture.phase = ComposedCapture::Phase::Presented;
  if(capture.phase != ComposedCapture::Phase::Presented ||
     !capture.device->pollEventQuery(capture.query)) return;
  try {
    if(WriteComposedCapture(capture)) {
      ++composedCaptureCount;
      lastComposedCaptureSerial = capture.serial;
    } else {
      common->Printf("Composed capture could not write its image and metadata.\n");
    }
  } catch(const std::exception &error) {
    common->Printf("Composed capture failed: %s\n",error.what());
  }
  CancelComposedCapture();
}
