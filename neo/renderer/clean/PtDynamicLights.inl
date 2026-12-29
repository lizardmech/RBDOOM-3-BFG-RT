// SPDX-License-Identifier: GPL-3.0-or-later
// Shares the PT profile's checked read and compare-and-rename save path.
namespace renderer_clean::dynamic_light {
namespace {
struct Editor : Selection {
  std::string root;
  std::optional<std::string> disk;
  bool open=false, readable=false, showEffects=false, effectsReadable=false;
  effects::Draft effect;
  effects::History history;
  std::optional<std::string> effectsDisk;
};
Editor editor;
std::mutex editorMutex;
uint64_t version=0;

void Load(const char *root) {
  editor={};
  ++version;
  if (!root || !*root) return;
  editor.root=root;
  editor.effectsDisk=connected::ReadMaterialFile(effects::Path,65536);
  auto rows=std::make_shared<effects::Rows>();
  editor.effectsReadable=!editor.effectsDisk || effects::Parse(*editor.effectsDisk,*rows);
  if (editor.effectsReadable) editor.effect.saved=rows;
  else common->Warning("Invalid or unreadable PT preset file %s",effects::Path);
  editor.effect.Select(effects::Roles[0]);
  editor.disk=connected::ReadMaterialFile(Path,65536);
  editor.readable=!editor.disk || Parse(*editor.disk,editor.saved);
  if (!editor.readable) common->Warning("Invalid or unreadable PT preset file %s",Path);
}

bool Save() {
  if (!editor.readable || editor.root!=cvarSystem->GetCVarString("fs_savepath")) return false;
  return editor.Save([](const std::string &bytes) {
    if (!connected::WriteMaterialText(Path,editor.disk,bytes)) return false;
    editor.disk=bytes;
    return true;
  });
}

void DiscardEffects() {
  auto &e=editor.effect;
  if (e.active!=e.saved) ++version;
  e.Select(e.key);
}

void DrawEffects() {
  auto &e=editor.effect;
  const auto &history=editor.history;
  if (!editor.effectsReadable)
    ImGui::TextWrapped("Cannot read pt/lights/effects.txt. Saving is disabled.");
  ImGui::TextWrapped("Equip a weapon or encounter an effect, then pick its light below. Visual cards stay unchanged.");
  const auto choose=[&](const std::string &key) {
    if (e.key==key) return;
    if (e.active!=e.saved) ++version;
    e.Select(key);
  };
  const auto weapon=history.equipped.substr(0,7)=="muzzle/"?history.equipped.substr(7):std::string{};
  const auto glows=effects::Key("glow",weapon.c_str());
  const auto display=effects::Key("display",weapon.c_str());
  if (!weapon.empty()) {
    if (ImGui::Button("Equipped muzzle")) choose(history.equipped);
    ImGui::SameLine();
    if (ImGui::Button("Equipped glows")) choose(glows);
  }
  ImGui::SetNextItemWidth(-1);
  if (ImGui::BeginCombo("##effectSource",e.key.c_str())) {
    ImGui::TextDisabled("Category defaults");
    for (size_t i=0;i<std::size(effects::Roles);++i)
      if (ImGui::Selectable(effects::Labels[i],e.key==effects::Roles[i]))
        choose(effects::Roles[i]);
    ImGui::Separator();
    if (!weapon.empty()) {
      ImGui::TextDisabled("Seen on %s",weapon.c_str());
      ImGui::PushID("equipped");
      bool any=false;
      for (const auto &key:history.recent) {
        if (key!=display && key.find(glows+"/")!=0) continue;
        any=true;
        if (ImGui::Selectable(key.c_str(),key==e.key)) choose(key);
      }
      if (!any) ImGui::TextDisabled("No glow or display light seen yet");
      ImGui::PopID();
      ImGui::Separator();
    }
    ImGui::TextDisabled("Recently seen lights");
    if (history.recent.empty()) ImGui::TextDisabled("None yet");
    for (const auto &key:history.recent)
      if (ImGui::Selectable(key.c_str(),key==e.key)) choose(key);
    ImGui::Separator();
    ImGui::TextDisabled("Saved definitions");
    ImGui::PushID("saved");
    for (const auto &[key,settings]:*e.saved)
      if (key.find('/')!=key.npos && ImGui::Selectable(key.c_str(),key==e.key)) choose(key);
    ImGui::PopID();
    ImGui::EndCombo();
  }
  const bool changed=e.active!=e.saved;
  const auto role=e.key.substr(0,e.key.find('/'));
  const bool group=role==e.key;
  if (role=="glow")
    ImGui::TextWrapped("Nozzles and named attachments only. Individual lights override the weapon, then the category. Reduce intensity to lower power.");
  if (role=="display")
    ImGui::TextWrapped("Light cast by the weapon display. The screen itself stays visible.");
  if (role=="ai_muzzle")
    ImGui::TextWrapped("Gun flash only. Select a separate attached spotlight in the PT light finder.");
  if (role=="flight")
    ImGui::TextWrapped("Includes a projectile glowing in a monster's hand before launch. Impact uses the explosion preset.");
  ImGui::TextWrapped("%s  /  %s",e.key.c_str(),changed?"Preview":
      e.saved->count(e.key)?"Saved":group?"Stock":"Inherited");
  ImGui::TextWrapped(group?"Affects every matching definition without its own preset.":
      "Applies across maps. Reset to inherit again.");
  auto p=e.edit;
  const auto clamp=ImGuiSliderFlags_AlwaysClamp;
  bool edited=ImGui::Combo("Output",&p.mode,"Stock PT\0Custom\0Disabled\0");
  if (p.mode==effects::Custom) {
    ImGui::TextDisabled("Ctrl-click to type. Intensity follows native fades.");
    edited|=ImGui::DragFloat("Intensity",&p.intensity,.02f,0,64,"%.3fx",clamp);
    edited|=ImGui::ColorEdit3("Tint",p.tint.data(),ImGuiColorEditFlags_Float);
    edited|=ImGui::DragFloat("Temperature",&p.kelvin,10,2000,12000,"%.0f K",clamp);
    bool inherit=p.diameter==0;
    if (ImGui::Checkbox(role=="display"?"Use stock projection size":"Use stock emitter size",&inherit)) {
      p.diameter=inherit?0.f:(role=="display"?6.f:8.f);
      edited=true;
    }
    if (!inherit) edited|=ImGui::DragFloat(role=="display"?"Projection width":"Diameter",&p.diameter,.1f,.5f,128,"%.2f",clamp);
  }
  if (edited && p.Valid()) {
    const auto previous=e.edit;
    e.edit=p;
    if (e.Preview(false)) ++version;
    else e.edit=previous;
  }
  ImGui::Separator();
  ImGui::BeginDisabled(!editor.effectsReadable || e.active==e.saved);
  if (ImGui::Button(e.reset?"Save reset":"Save preset")) {
    const bool ok=e.Save([](const std::string &text) {
      if (editor.root!=cvarSystem->GetCVarString("fs_savepath") ||
          !connected::WriteMaterialText(effects::Path,editor.effectsDisk,text)) return false;
      editor.effectsDisk=text;
      return true;
    });
    e.message=ok?"Saved for all maps":"Save failed. Check disk changes or write access.";
  }
  ImGui::EndDisabled();
  ImGui::SameLine();
  if (ImGui::Button("Revert")) DiscardEffects();
  ImGui::SameLine();
  if (ImGui::Button(group?"Reset to stock":"Reset to inherited") && e.Preview(true)) ++version;
  if (e.message) ImGui::TextWrapped("%s",e.message);
  ImGui::TextDisabled("pt/lights/effects.txt");
  ImGui::TextWrapped("Save before changing source or leaving the panel. The next occurrence uses the saved settings.");
}

void Close() {
  std::lock_guard<std::mutex> lock(editorMutex);
  editor.open=false;
  DiscardEffects();
  if (editor.preview) ++version;
  editor.Revert();
}
void Clear() {
  std::lock_guard<std::mutex> lock(editorMutex);
  editor={};
  ++version;
}
void Open() {
  std::lock_guard<std::mutex> lock(editorMutex);
  editor.open=true;
}

bool DrawProfile(Preset &p) {
  const auto clamp=ImGuiSliderFlags_AlwaysClamp;
  auto &f=p.profile;
  bool changed=ImGui::DragFloat("Spill angle",&p.degrees,.2f,5,150,"%.2f deg",clamp);
  // Narrowing the flood must leave room for a distinct center.
  f.hotspot=std::min(f.hotspot,p.degrees-1.f);
  changed|=ImGui::DragFloat("Hotspot angle",&f.hotspot,.1f,2,p.degrees-1.f,"%.2f deg",clamp);
  changed|=ImGui::SliderFloat("Spill level",&f.spill,0,100,"%.1f%%",clamp);
  changed|=ImGui::SliderFloat("Hotspot softness",&f.softness,0,1,"%.3f",clamp);
  changed|=ImGui::SliderFloat("Spill softness",&p.edge,0,1,"%.3f",clamp);

  if (p.Valid()) {
    PtProjector packed;
    packed.slope=std::tan(p.degrees*.00872664626f);
    f.Pack(p.edge,packed);
    float plot[401], high=100.f;
    for (int i=0;i<401;++i) {
      plot[i]=100.f*radial::PtRadialProfile(std::fabs(float(i-200)) / 200.f,
          packed.lens,packed.textures,packed.right);
      high=std::max(high,plot[i]);
    }
    ImGui::TextDisabled("Beam cross-section (center = 100%%)");
    ImGui::PlotLines("##profile",plot,401,0,nullptr,0,high,ImVec2(-1,72));
  }
  if (ImGui::Button("Bright + dark rings")) {
    f.rings[0]={54,7,65};
    f.rings[1]={68,6,-50};
    changed=true;
  }
  ImGui::SameLine();
  if (ImGui::Button("Clear rings")) {
    for (auto &r:f.rings) r.contrast=0;
    changed=true;
  }
  ImGui::TextWrapped("Ring radius and half-width are relative to the spill radius. Negative contrast darkens the spill.");
  for (int i=0;i<2;++i) {
    auto &ring=f.rings[i];
    ImGui::PushID(i);
    ImGui::Text("Ring %d",i+1);
    changed|=ImGui::SliderFloat("Contrast",&ring.contrast,-100,150,"%+.0f%%",clamp);
    changed|=ImGui::SliderFloat("Radius",&ring.center,0,100,"%.1f%%",clamp);
    changed|=ImGui::SliderFloat("Half-width",&ring.halfWidth,1,50,"%.1f%%",clamp);
    ImGui::PopID();
  }
  ImGui::Separator();
  return changed;
}

bool DrawLens(Preset &p,bool player=false) {
  const auto clamp=ImGuiSliderFlags_AlwaysClamp;
  bool changed=false;
  ImGui::TextDisabled("Ctrl-click a value to type.");
  changed|=ImGui::DragFloat("Intensity",&p.intensity,.01f,0,64,"%.3fx",clamp);
  changed|=ImGui::DragFloat("Diameter",&p.diameter,.05f,.5f,32,"%.2f",clamp);
  if (p.mode==Focused) changed|=DrawProfile(p);
  else {
    changed|=ImGui::DragFloat("Full angle",&p.degrees,.2f,5,150,"%.2f deg",clamp);
    changed|=ImGui::SliderFloat("Edge softness",&p.edge,0,1,"%.3f",clamp);
  }
  changed|=ImGui::DragFloat("Temperature",&p.kelvin,10,2000,12000,"%.0f K",clamp);
  changed|=ImGui::ColorEdit3("Tint",p.tint.data(),ImGuiColorEditFlags_Float);
  if (player) ImGui::SeparatorText("Shoulder mount only");
  ImGui::TextUnformatted("Offset   /   right, up, forward");
  ImGui::SetNextItemWidth(-1.f);
  changed|=ImGui::DragFloat3("##offset",p.offset.data(),.05f,-32,32,"%.3f",clamp);
  ImGui::TextUnformatted("Aim   /   yaw right, pitch up, roll (degrees)");
  ImGui::SetNextItemWidth(-1.f);
  changed|=ImGui::DragFloat3("##aim",p.angles.data(),.1f,-180,180,"%.2f",clamp);
  return changed;
}

bool Draw() {
  std::lock_guard<std::mutex> lock(editorMutex);
  if (!editor.open) return false;
  ImGui::SetNextWindowSize(ImVec2(475,620),ImGuiCond_FirstUseEver);
  if (ImGui::Begin("PT dynamic lights",&editor.open)) {
    if (ImGui::Button("Back to finder")) editor.open=false;
    ImGui::SameLine();
    if (ImGui::RadioButton("Flashlight",!editor.showEffects) && editor.showEffects) {
      DiscardEffects();
      editor.showEffects=false;
    }
    ImGui::SameLine();
    if (ImGui::RadioButton("Combat / FX",editor.showEffects) && !editor.showEffects) {
      if (editor.preview) ++version;
      editor.Revert();
      editor.showEffects=true;
    }
    ImGui::Separator();
    if (!editor.showEffects && !editor.readable)
      ImGui::TextWrapped("Check pt/lights/dynamic.txt. Saving is disabled.");
    if (editor.showEffects) {
      DrawEffects();
    } else if (editor.key.empty()) {
      ImGui::TextWrapped("No player flashlight definition loaded. Equip the flashlight in a playable map.");
    } else {
      ImGui::TextDisabled("Shared lens. Classic uses native position and aim.");
      ImGui::Text("%s  [%s]",editor.key.c_str(),editor.preview?"Preview":
                  editor.saved.count(editor.key)?"Saved":"Default");
      ImGui::TextWrapped("%s",editor.status ? editor.status : "Waiting for PT capture");
      ImGui::Separator();
      ImGui::BeginChild("##beamControls",ImVec2(0,-4.f*ImGui::GetFrameHeightWithSpacing()));
      auto p=editor.draft;
      bool changed=ImGui::Combo("Lens",&p.mode,"Native texture\0Circular\0Legacy PT sphere\0Disabled\0Hotspot + spill\0");
      if (p.mode==Texture || p.mode==Circular || p.mode==Focused) changed|=DrawLens(p,true);
      ImGui::EndChild();
      if (changed && p.Valid()) {
        editor.draft=p;
        editor.preview=true;
        editor.reset=false;
        editor.feedback=nullptr;
        ++version;
      }
      ImGui::Separator();
      ImGui::BeginDisabled(!editor.preview || !editor.readable);
      if (ImGui::Button(editor.reset?"Save reset":"Save preset"))
        editor.feedback=Save()?"Saved for all maps":"Save failed. Check disk changes or write access.";
      ImGui::EndDisabled();
      ImGui::SameLine();
      if (ImGui::Button("Revert")) { editor.Revert(); ++version; }
      ImGui::SameLine();
      if (ImGui::Button("Reset to default")) {
        editor.draft={};
        editor.preview=editor.reset=true;
        editor.feedback=nullptr;
        ++version;
      }
      if (editor.feedback) ImGui::TextWrapped("%s",editor.feedback);
      ImGui::TextDisabled("pt/lights/dynamic.txt");
      ImGui::TextWrapped("Edits preview live. Leaving this panel discards unsaved changes. Gameplay and battery stay native.");
    }
  }
  ImGui::End();
  if (!editor.open) {
    DiscardEffects();
    if (editor.preview) ++version;
    editor.Revert();
  }
  return true;
}
} // namespace

Snapshot Capture(const char *definition,bool classic) {
  std::lock_guard<std::mutex> lock(editorMutex);
  const auto *root=cvarSystem->GetCVarString("fs_savepath");
  if (editor.root!=(root?root:"")) Load(root);
  if (editor.Select(definition?definition:"")) ++version;
  Snapshot result;
  result.effectsFrame.rows=editor.effect.active;
  result.selected=!editor.key.empty();
  result.preset=editor.PlayerBeam(classic);
  result.revision=version;
  return result;
}
void Report(const Snapshot &s) {
  std::lock_guard<std::mutex> lock(editorMutex);
  if (s.revision==version) {
    editor.status=s.status;
    editor.history.Record(s.effectsFrame);
  }
}
} // namespace renderer_clean::dynamic_light
