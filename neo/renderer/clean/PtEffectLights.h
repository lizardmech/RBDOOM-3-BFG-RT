// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "NativeLights.h"
#include <iomanip>
#include <locale>
#include <memory>
#include <sstream>
#include <string>
#include <string_view>

namespace renderer_clean::dynamic_light::effects {
constexpr char Path[]="pt/lights/effects.txt";
constexpr size_t MaxRows=192, MaxRecent=64;
constexpr const char *Roles[]={"muzzle","ai_muzzle","flight","explosion","barrel","fx","glow","display"};
constexpr const char *Labels[]={"Weapon fire","AI muzzle flashes","Projectiles / fireballs",
    "Projectile explosions","Exploding barrels","FX lights","Weapon glows","Weapon display lights"};

inline bool ValidKey(std::string_view key) {
  const auto slash=key.find('/');
  const auto role=key.substr(0,slash);
  for (auto known:Roles) if (role==known) {
    if (slash==key.npos) return true; // category default
    auto name=key.substr(slash+1);
    return !name.empty() && name.size()<=160 &&
        name.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789_./-")==key.npos;
  }
  return false;
}
inline std::string Key(const char *role,const char *definition) {
  if (!definition || !*definition) return {};
  std::string key=std::string(role)+"/"+definition;
  for (auto &c:key) {
    if (c>='A' && c<='Z') c=char(c-'A'+'a');
    if (c=='\\') c='/';
  }
  return ValidKey(key)?key:std::string{};
}

// Keep the nozzle distinct even if a script names an attachment "nozzle".
// A slash separates the weapon from its parts, never infer either from a material.
inline std::string GlowKey(const char *definition,const char *part) {
  auto key=Key("glow",definition);
  if (key.empty() || key.find('/',5)!=key.npos) return {};
  if (!part) key+="/nozzle";
  else {
    const auto named=Key("glow",part);
    if (named.empty()) return {};
    key+="/light/"+named.substr(5);
  }
  return ValidKey(key)?key:std::string{};
}

// A zero diameter inherits the exact native PT emitter size. All values
// operate on the current evaluated light, including native color and fade.
enum Mode { Stock, Custom, Off };
struct Settings {
  int mode=Stock;
  float intensity=1,diameter=0,kelvin=6500;
  std::array<float,3> tint{1,1,1};
  bool Valid() const {
    for (const auto f:tint) if (!(f>=0 && f<=1)) return false;
    return mode>=Stock && mode<=Off && intensity>=0 && intensity<=64 &&
        (diameter==0 || (diameter>=.5f && diameter<=128)) && kelvin>=2000 && kelvin<=12000;
  }
};
using Rows=std::map<std::string,Settings,std::less<>>;
inline std::string Encode(const Rows &rows) {
  std::ostringstream file;
  file.imbue(std::locale::classic());
  file<<"pt-effects-1\n"<<std::setprecision(9);
  for (const auto &[key,p]:rows) {
    file<<key<<' '<<p.mode<<' '<<p.intensity<<' '<<p.diameter<<' '<<p.kelvin;
    for (auto f:p.tint) file<<' '<<f;
    file<<'\n';
  }
  return file.str();
}
inline bool Parse(const std::string &bytes,Rows &rows) {
  if (bytes.size()>65536) return false;
  std::istringstream file(bytes);
  std::string line,key,extra;
  if (!std::getline(file,line) || (line!="pt-effects-1" && line!="pt-effects-1\r")) return false;
  Rows parsed;
  while (std::getline(file,line)) {
    std::istringstream row(line);
    row.imbue(std::locale::classic());
    Settings p;
    if (!(row>>key>>p.mode>>p.intensity>>p.diameter>>p.kelvin>>p.tint[0]>>p.tint[1]>>p.tint[2]) ||
        (row>>extra) || !ValidKey(key) || !p.Valid() || parsed.size()>=MaxRows ||
        !parsed.emplace(key,p).second) return false;
  }
  rows=std::move(parsed);
  return true;
}
inline Settings Resolve(const Rows &rows,std::string_view key) {
  auto it=rows.find(key);
  if (it==rows.end() && key.substr(0,5)=="glow/") {
    const auto part=key.find('/',5);
    if (part!=key.npos) it=rows.find(key.substr(0,part));
  }
  if (it==rows.end()) it=rows.find(key.substr(0,key.find('/')));
  return it==rows.end()?Settings{}:it->second;
}
struct Draft {
  std::shared_ptr<const Rows> saved=std::make_shared<Rows>(),active=saved;
  std::string key=Roles[0];
  Settings edit;
  const char *message=nullptr;
  bool reset=false;
  void Select(std::string next) {
    key=std::move(next);
    active=saved;
    edit=Resolve(*saved,key);
    reset=false;
    message=nullptr;
  }
  bool Preview(bool remove) {
    if (!ValidKey(key) || (!remove && !edit.Valid())) return false;
    auto next=std::make_shared<Rows>(*saved);
    if (remove) next->erase(key);
    else (*next)[key]=edit;
    if (next->size()>MaxRows) {
      message="Preset limit reached. Reset a saved entry first.";
      return false;
    }
    active=next;
    reset=remove;
    if (reset) edit=Resolve(*active,key);
    message=nullptr;
    return true;
  }
  template<class Writer> bool Save(Writer write) {
    if (active==saved) return false;
    const auto text=Encode(*active);
    Rows checked;
    if (!Parse(text,checked) || Encode(checked)!=text || !write(text)) return false;
    saved=active;
    reset=false;
    return true;
  }
};

struct Frame {
  std::shared_ptr<const Rows> rows;
  std::vector<std::string> seen;
  std::string equipped;
  Settings Observe(std::string_view key) {
    if (seen.size()<MaxRecent && std::find(seen.begin(),seen.end(),key)==seen.end())
      seen.emplace_back(key);
    return rows && !rows->empty()?Resolve(*rows,key):Settings{};
  }
};
struct History {
  std::vector<std::string> recent;
  std::string equipped;
  void Record(const Frame &frame) {
    equipped=frame.equipped;
    for (const auto &key:frame.seen) {
      auto it=std::find(recent.begin(),recent.end(),key);
      if (it==recent.end()) {
        if (recent.size()==MaxRecent) recent.pop_back();
        recent.push_back(key);
        it=recent.end()-1;
      }
      std::rotate(recent.begin(),it,it+1);
    }
  }
};
} // namespace renderer_clean::dynamic_light::effects
