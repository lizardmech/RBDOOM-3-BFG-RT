// SPDX-License-Identifier: GPL-3.0-or-later
// Included inside renderer_clean after MarkerView. Editor state and render
// snapshots share the same lock as the existing single-light preview.
namespace {
bool DrawFixturePresets(const renderView_t &view,bool &finder) {
  using namespace fixture::match;
  using fixture::preset::Status;
  using fixture::preset::SavedKind;
  std::lock_guard<std::mutex> lock(fixture::fixtureMutex);
  auto &panel=fixture::match::ui;
  if (!panel.open) return false;
  const MarkerView marker{view};
  const auto mouse=ImGui::GetMousePos();
  auto pick=[&](bool center) {
    Invalidate();
    panel.selecting=false;
    panel.eye=P(view.vieworg);
    const float x=center?0:1-2*(mouse.x-marker.vp->Pos.x)/marker.vp->Size.x;
    const float y=center?0:1-2*(mouse.y-marker.vp->Pos.y)/marker.vp->Size.y;
    panel.ray=P(view.viewaxis[0]+view.viewaxis[1]*(x*marker.tx)+view.viewaxis[2]*(y*marker.ty));
    panel.request=Request::Pick;
  };
  const bool waiting=panel.request!=Request::None;
  bool open=true;
  ImGui::SetNextWindowSize(ImVec2(442,565),ImGuiCond_FirstUseEver);
  if (ImGui::Begin("PT texture presets",&open)) {
    if (ImGui::Button("Back to finder")) open=false;
    if (!panel.readable) ImGui::TextWrapped("Cannot read pt/lights/presets.txt. Saving disabled.");
    if (waiting) ImGui::TextDisabled("Scanning at the next scene capture...");
    if (panel.updates) {
      int replacing=0;
      for (const auto &item:*panel.updates) if (panel.before->count(item.first)) ++replacing;
      if (panel.previewLinksOnly) ImGui::TextWrapped("Linking panels to %d existing lights. Settings unchanged. Outlines show the original panels.",replacing);
      else ImGui::Text("Previewing %d new lights and %d replacements",int(panel.updates->size())-replacing,replacing);
      if (panel.updates->size()==1) {
        const auto &name=panel.updates->begin()->first;
        ImGui::TextWrapped("%s %s",panel.previewLinksOnly?"Link only for":panel.before->count(name)?"Replacing saved override for":"New override for",name.c_str());
      }
      if (panel.expected) {
        ImGui::Text("Linked panels in submitted scene: %d / %d",int(panel.resolved),int(panel.expected));
        if (panel.captured && !panel.received) ImGui::TextDisabled("Waiting for scene submission...");
        if (panel.captured && panel.received && !panel.CanApply()) {
          int verified=0;
          for (const auto &item:panel.links) if (item.second.Complete()) ++verified;
          ImGui::TextWrapped("%d of %d lights fully linked. An array needs every panel.",verified,int(panel.updates->size()));
          if (ImGui::BeginChild("##unmatched",ImVec2(0,95),true)) {
            for (const auto &item:*panel.updates) {
              const auto it=panel.links.find(panel.proposals.at(item.first).spawn);
              if (it==panel.links.end() || it->second.Complete()) continue;
              const auto &p=it->second;
              ImGui::TextWrapped("%s (%d/%d)  %s",item.first.c_str(),int(p.resolved),int(p.expected),IssueName(p.issue));
            }
          }
          ImGui::EndChild();
          if (verified && ImGui::Button("Preview verified lights only")) Refine(false);
          else if (!panel.previewLinksOnly && ImGui::Button("Preview all, keep unmatched panels lit")) Refine(true);
        }
      }
      if (panel.keptLit)
        ImGui::TextWrapped("%d lights keep their original panel emission as well. This can increase brightness.",int(panel.keptLit));
      ImGui::BeginDisabled(!panel.CanApply());
      if (ImGui::Button("Apply to map") && panel.CanApply()) Commit();
      ImGui::EndDisabled();
      ImGui::SameLine();
      if (ImGui::Button("Discard preview")) { Discard(); panel.status="Preview discarded."; }
    } else if (!waiting) {
      ImGui::SameLine();
      if (ImGui::Button("Pick center")) pick(true);
      ImGui::SameLine();
      if (ImGui::Button(panel.selecting?"Cancel pick":"Pick in world")) panel.selecting=!panel.selecting;
      if (InspectionButton()) {finder=false;open=false;panel.selecting=false;}
      if (panel.selecting) ImGui::TextWrapped("Click an emissive surface outside this window.");
      int available=0;
      for (const auto &item:panel.library) if (panel.catalog.count(item.first)) ++available;
      ImGui::BeginDisabled(!available || !panel.readable);
      if (ImGui::Button("Preview level presets")) QueueScan(Request::Level);
      ImGui::EndDisabled();
      ImGui::SameLine();
      ImGui::TextDisabled("%d saved materials here",available);
      if (ImGui::Checkbox("Suppress linked panel lighting",&panel.linkArtwork)) Invalidate();
      if (ImGui::IsItemHovered()) ImGui::SetTooltip("Keep the visible surface. Let the analytic light supply illumination.");
      if (ImGui::Checkbox("Skip lights saved as off",&panel.skipOff)) Invalidate();
      if (ImGui::IsItemHovered()) ImGui::SetTooltip("Rescan past disabled or zero-intensity PT overrides. Check the next light before applying.");
      ImGui::SetNextItemWidth(-1);
      ImGui::InputTextWithHint("##presetfilter","Filter by material or emissive image",panel.filter,sizeof(panel.filter));
      if (ImGui::BeginChild("##materials",ImVec2(0,132),true,ImGuiWindowFlags_HorizontalScrollbar)) {
        auto list=[&](const std::string &key,int count,bool saved) {
          if (*panel.filter && idStr::FindText(key.c_str(),panel.filter,false)<0) return;
          const auto material=key.substr(0,key.find('@'));
          const auto label=(saved?"* ":"  ")+std::to_string(count)+"  "+material.substr(material.rfind('/')+1)+"  |  "+key;
          if (ImGui::Selectable(label.c_str(),key==panel.key)) {Select(key);panel.selecting=false;}
          if (panel.scrollToPick && key==panel.key) {ImGui::SetScrollHereY(.5f);panel.scrollToPick=false;}
        };
        for (const auto &[key,r]:panel.library) {
          const auto it=panel.catalog.find(key);
          list(key,it==panel.catalog.end()?0:it->second,true);
        }
        for (const auto &[key,count]:panel.catalog) if (!panel.library.count(key)) list(key,count,false);
      }
      ImGui::EndChild();
      ImGui::TextDisabled("* Saved    %d materials    %d unsupported layouts",int(panel.catalog.size()),panel.rejected);
      if (panel.key.empty()) ImGui::TextWrapped("Select a material above. The number counts matching faces on this map.");
      if (!panel.key.empty()) {
        ImGui::TextWrapped("%s",panel.key.c_str());
        auto &r=panel.rule;
        bool changed=false;
        if (ImGui::RadioButton("Disc",r.disc)) {r.disc=true;changed=true;}
        ImGui::SameLine();
        if (ImGui::RadioButton("Rectangle",!r.disc)) {r.disc=false;changed=true;}
        ImGui::SameLine();
        changed|=ImGui::Checkbox("Flip normal",&r.flip);
        ImGui::PushItemWidth(146);
        auto edit=[&](const char *label,float &v,float lo,float hi,float speed=.25f) {
          changed|=ImGui::DragFloat(label,&v,speed,lo,hi,"%.2f",ImGuiSliderFlags_AlwaysClamp);
        };
        edit(r.disc?"Diameter (% of short side)":"Width (% of U)",r.widthPercent,1,200);
        if (!r.disc) edit("Height (% of V)",r.heightPercent,1,200);
        edit("Surface clearance",r.clearance,0,64,.05f);
        edit("Max light distance",r.distance,1,2048,1);
        edit("Intensity",r.power,.01f,64,.05f);
        edit("Recess",r.recess,0,1024);
        edit("Beam (50%)",r.beam,PtBeam::Narrow,PtBeam::Wide,.1f);
        bool automatic=r.field==0;
        if (ImGui::Checkbox("Auto field",&automatic)) {
          r.field=automatic?0:PtBeam::MinField(r.beam)+5;changed=true;
        }
        if (!automatic) {
          r.beam=PtBeam::Tick(r.beam);
          r.field=std::max(r.field,PtBeam::MinField(r.beam));
          edit("Field (10%)",r.field,PtBeam::MinField(r.beam),PtBeam::MaxField,.5f);
          r.field=PtBeam::Tick(r.field);
        }
        edit("Recovery (%)",r.recovery,0,100);
        ImGui::PopItemWidth();
        changed|=ImGui::Checkbox("Group regular arrays",&r.arrays);
        if (r.arrays) { ImGui::SameLine();changed|=ImGui::Checkbox("Per cell",&r.perLight); }
        if (changed) {Invalidate();panel.status="Settings changed. Scan again.";}
        ImGui::BeginDisabled(!fixture::preset::ValidRule(r));
        if (ImGui::Button("Preview material")) QueueScan(Request::Quick);
        ImGui::SameLine();
        ImGui::BeginDisabled(!panel.readable);
        if (ImGui::Button("Save preset + preview") && Store(false)) QueueScan(Request::Quick);
        ImGui::EndDisabled();
        if (panel.picked) {
          if (ImGui::Button("Scan picked panel only")) QueueScan(Request::PickedOnly);
          if (ImGui::IsItemHovered()) ImGui::SetTooltip("Review this one face without grouping nearby panels. Check that the light is not shared.");
        }
        if (ImGui::Button("Scan map")) QueueScan(Request::Scan);
        ImGui::SameLine();
        ImGui::BeginDisabled(!panel.readable);
        if (ImGui::Button("Save global preset")) Store(false);
        if (panel.library.count(panel.key)) {
          ImGui::SameLine();
          if (ImGui::Button("Delete preset")) ImGui::OpenPopup("Remove preset?");
          if (ImGui::BeginPopupModal("Remove preset?",nullptr,ImGuiWindowFlags_AlwaysAutoResize)) {
            ImGui::TextUnformatted("Keep applied lights and delete only this preset?");
            if (ImGui::Button("Delete")) {Store(true);ImGui::CloseCurrentPopup();}
            ImGui::SameLine();
            if (ImGui::Button("Cancel")) ImGui::CloseCurrentPopup();
            ImGui::EndPopup();
          }
        }
        ImGui::EndDisabled();
        ImGui::EndDisabled();
      }
    }
    if (!panel.status.empty()) ImGui::TextWrapped("%s",panel.status.c_str());
    if (panel.updates) ImGui::TextWrapped("Only previewed lights will be saved. Closing cancels the preview.");
    if (!panel.results.empty()) {
      int count=0,reviewable=0;
      for (const auto &item:panel.proposals) {
        if (item.second.saved==SavedKind::New) ++count;
        if (fixture::preset::Reviewable(item.second.saved)) ++reviewable;
      }
      ImGui::Text("%d faces   %d new lights   %d saved",int(panel.results.size()),count,int(panel.proposals.size())-count);
      if (reviewable) {
        if (ImGui::Button("Review saved lights")) {
          panel.checked.clear();panel.includeNew=false;panel.linkOnly=panel.previewLinksOnly;
          if (panel.updates) for (const auto &item:*panel.updates) {
            if (!panel.before->count(item.first)) panel.includeNew=true;
            else if (fixture::preset::Reviewable(panel.proposals.at(item.first).saved)) panel.checked.insert(item.first);
          }
          ImGui::OpenPopup("Rebuild saved lights");
        }
        ImGui::SameLine();ImGui::TextDisabled("%d available",reviewable);
        ImGui::SetNextWindowSize(ImVec2(560,480),ImGuiCond_Appearing);
        if (ImGui::BeginPopupModal("Rebuild saved lights")) {
          ImGui::TextWrapped("Old automatic placements and manual edits can both be unlinked. Check the lights to replace. Each array stays together.");
          if (panel.linkArtwork && ImGui::Checkbox("Link panels only (keep existing light settings)",&panel.linkOnly))
            panel.checked.clear();
          auto eligible=[&](const std::string &name,const Proposal &p) {
            if (!panel.linkOnly) return fixture::preset::Reviewable(p.saved);
            return p.saved==SavedKind::Unlinked && fixture::preset::CanLinkOnly(panel.scanned->at(name),p.edit);
          };
          if (ImGui::Button("Select unlinked")) {
            panel.checked.clear();
            for (const auto &item:panel.proposals)
              if (item.second.saved==SavedKind::Unlinked && eligible(item.first,item.second)) panel.checked.insert(item.first);
          }
          ImGui::SameLine();
          if (ImGui::Button("Select all listed")) {
            for (const auto &item:panel.proposals)
              if (eligible(item.first,item.second)) panel.checked.insert(item.first);
          }
          ImGui::SameLine();
          if (ImGui::Button("Clear")) panel.checked.clear();
          if (ImGui::BeginChild("##review",ImVec2(0,-ImGui::GetFrameHeightWithSpacing()*3),true)) {
            for (const auto &[name,p]:panel.proposals) {
              if (!eligible(name,p)) continue;
              const auto &old=panel.scanned->at(name);
              const auto &next=p.edit;
              bool checked=panel.checked.count(name)!=0;
              ImGui::PushID(name.c_str());
              if (ImGui::Checkbox("##replace",&checked)) {
                if (checked) panel.checked.insert(name); else panel.checked.erase(name);
              }
              ImGui::SameLine();
              ImGui::Text("%s   %s",name.c_str(),p.saved==SavedKind::Unlinked?"Unlinked":"Same material");
              ImGui::TextDisabled("%s",p.key.substr(0,p.key.find('@')).c_str());
              if (panel.linkOnly) ImGui::Text("Keep %dx %s %.1fx%.1f at %.2fx intensity",old.Count(),old.Disc()?"disc":"rect",old.width,old.Height(),old.intensity);
              else ImGui::TextWrapped("%dx %s %.1fx%.1f (%.1f)  ->  %dx %s %.1fx%.1f (%.1f)",
                  old.Count(),old.Disc()?"disc":"rect",old.width,old.Height(),old.intensity,
                  next.Count(),next.Disc()?"disc":"rect",next.width,next.Height(),next.intensity);
              ImGui::PopID();
              ImGui::Separator();
            }
          }
          ImGui::EndChild();
          if (count && !panel.linkOnly) ImGui::Checkbox("Also include all new matches",&panel.includeNew);
          ImGui::TextDisabled(panel.linkOnly?"Only unlinked lights with matching panel counts.":"Current size (intensity) -> proposed size (intensity)");
          ImGui::BeginDisabled(panel.checked.empty());
          if (ImGui::Button("Preview checked")) { Preview(false,false,true);ImGui::CloseCurrentPopup(); }
          ImGui::EndDisabled();
          ImGui::SameLine();ImGui::Text("%d selected",int(panel.checked.size()));
          ImGui::SameLine();
          if (ImGui::Button("Cancel")) ImGui::CloseCurrentPopup();
          ImGui::EndPopup();
        }
      }
      ImGui::TextDisabled("Green new   Blue saved   Yellow blocked");
      if (panel.picked && !panel.level && panel.results.size()>1)
        ImGui::TextWrapped("Overlapping groups? Scan picked panel only to review one face.");
      if (!panel.updates) {
        ImGui::BeginDisabled(!count);
        if (ImGui::Button("Preview all new")) Preview(false,false);
        ImGui::EndDisabled();
        if (!panel.selected.empty() && panel.proposals.count(panel.selected)) {
          const auto &edit=panel.proposals.at(panel.selected).edit;
          ImGui::Text("%s   %.2f x %.2f   %d cells",panel.selected.c_str(),edit.width,edit.Height(),edit.Count());
          const auto saved=panel.proposals.at(panel.selected).saved;
          if (saved==SavedKind::New) {
            if (ImGui::Button("Preview selected")) Preview(true,false);
          } else if (saved!=SavedKind::Locked) {
            if (saved==SavedKind::OtherBinding) ImGui::TextWrapped("This replaces a different material link.");
            if (ImGui::Button("Preview replacing selected")) Preview(true,true);
          } else if (panel.scanned->count(panel.selected) && panel.scanned->at(panel.selected).Off())
            ImGui::TextWrapped("Saved as off. Enable Skip lights saved as off and scan again to check the next match.");
          else ImGui::TextWrapped("Protected sphere or manual pair. Review in the light editor.");
        }
      }
      if (ImGui::BeginChild("##presetMatches",ImVec2(0,150),true)) {
        int index=0;
        for (const auto &result:panel.results) {
          const auto &m=result.match;
          const std::string name=m.owner<0?"":panel.sources[m.owner].name;
          const char *state=m.state==Status::Ready?"New":m.state==Status::Saved?
              (panel.sources[m.owner].off?"Saved off":"Saved"):
              m.state==Status::Ambiguous?"Two lights too close":
              m.state==Status::Blocked?"World geometry blocks path":
              m.state==Status::Missing?"Check distance or flip normal":
              m.state==Status::Conflict?"Two materials share light":
              m.state==Status::Contested?"Other panel has a tie":
              m.state==Status::Rectangle?"Use Rectangle":
              m.state==Status::Array?"Enable group arrays":
              m.state==Status::Placement?"Invalid light transform":"Not a regular grid";
          char line[384];
          const auto it=panel.proposals.find(name);
          if (it!=panel.proposals.end())
            std::snprintf(line,sizeof(line),"%s  %s   %.1f units   %d cells##%d",state,name.c_str(),
                m.distance,it->second.edit.Count(),index++);
          else std::snprintf(line,sizeof(line),"%s  %s   %.1fx%.1f##%d",state,name.c_str(),result.face.w,result.face.h,index++);
          if (ImGui::Selectable(line,!name.empty() && panel.selected==name)) panel.selected=name;
          if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s",result.key.c_str());
        }
      }
      ImGui::EndChild();
    }
    ImGui::TextWrapped("Each disconnected single-tile panel is checked separately. Native colour and scripts are preserved.");
    if (ImGui::IsWindowFocused() && ImGui::IsKeyPressed(ImGuiKey_Escape)) open=false;
  }
  ImGui::End();
  if (!open) {Discard();fixture::ResetMatch();return true;}
  if (panel.selecting && !ImGui::IsWindowHovered(ImGuiHoveredFlags_AnyWindow) &&
      !ImGui::IsAnyItemActive() && ImGui::IsMouseClicked(0)) pick(false);
  for (const auto &r:panel.results) {
    const auto &m=r.match;
    const auto *src=m.owner>=0?&panel.sources[m.owner]:nullptr;
    if (panel.updates && (!src || !panel.updates->count(src->name))) continue;
    const bool selected=src && panel.selected==src->name;
    const auto color=selected?IM_COL32_WHITE:m.state==Status::Ready?IM_COL32(80,255,155,245):
        m.state==Status::Saved?IM_COL32(88,170,255,235):IM_COL32(255,185,60,230);
    if (panel.previewLinksOnly) {
      for (int i=0;i<4;++i)
        marker.Line(marker.Camera(V(r.face.artwork[i])),marker.Camera(V(r.face.artwork[(i+1)%4])),color);
      if (src && selected) marker.Line(marker.Camera(V(r.face.center)),marker.Camera(V(src->origin)),color);
      continue;
    }
    const auto &rule=r.rule;
    const auto &f=r.face;
    const auto n=V(f.n)*(rule.flip?-1.f:1.f),o=V(f.center)+n*rule.clearance;
    if (!selected && (o-view.vieworg).LengthSqr()>768.f*768.f) continue;
    const auto u=V(f.u)*((rule.disc?std::min(f.w,f.h):f.w)*rule.widthPercent*.005f);
    const auto v=V(f.v)*(rule.disc?u.Length():f.h*rule.heightPercent*.005f);
    const int segments=rule.disc?24:4;
    auto edge=[&](int i) {
      if (!rule.disc) return o+u*((i+1)&2?1.f:-1.f)+v*(i&2?1.f:-1.f);
      const float a=idMath::TWO_PI*i/segments;
      return o+u*idMath::Cos(a)+v*idMath::Sin(a);
    };
    for (int i=0;i<segments;++i) marker.Line(marker.Camera(edge(i)),marker.Camera(edge(i+1)),color);
    marker.Line(marker.Camera(o),marker.Camera(o+n*8),color);
    if (src && selected) marker.Line(marker.Camera(o),marker.Camera(V(src->origin)),color);
  }
  return true;
}
}
