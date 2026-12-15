// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "NativeWriterEndpoint121.h"
#include <atomic>
#include <cstdint>
#include <memory>
#include <new>
namespace renderer_clean {
enum class NativeWriterInboxDomain121 : uint8_t { Entity, Source };
// No native pointers or scene mirror. Producers touch fixed atomic cells only.
// Creation/registration/peek/ack belong to the joined owner; Notify may run on
// jobs. Successful-prefix ack clears only an exact version and rechecks, so newer work is kept.
class NativeWriterInbox121 {
  friend class NativeWorldMembership;
  friend class NativeRetainedScene;
  friend class NativeWriterSignal121;
  friend struct NativeWriterInbox121TestAccess;
  struct Cell {
    std::atomic<uint64_t> incarnation{0},version{0},recordedVersion{0},aliasVersion{0},acknowledged{0};
    uint64_t mirrored=0;
  };
  struct Bank {
    uint32_t count=0,words=0;
    std::unique_ptr<Cell[]> cells;
    std::unique_ptr<std::atomic<uint64_t>[]> pending;
    explicit Bank(uint32_t n):count(n),words((uint64_t(n)+63)/64),
      cells(new Cell[n]),pending(new std::atomic<uint64_t>[words]) {
      for(uint32_t i=0;i<words;++i)pending[i].store(0,std::memory_order_relaxed);
    }
  } entities_,sources_;
  std::atomic<bool> valid_{true};
  std::atomic<uint64_t> sequence_{1},writers_{0};
  static void PublishMax(std::atomic<uint64_t> &cell,uint64_t value) noexcept {
    auto old=cell.load(std::memory_order_relaxed);
    while(old<value && !cell.compare_exchange_weak(old,value,std::memory_order_release,std::memory_order_relaxed)){}
  }
  Bank &Get(NativeWriterInboxDomain121 d) noexcept {return d==NativeWriterInboxDomain121::Entity?entities_:sources_;}
  const Bank &Get(NativeWriterInboxDomain121 d) const noexcept {return d==NativeWriterInboxDomain121::Entity?entities_:sources_;}
public:
  struct Event {NativeWriterInboxDomain121 domain;uint32_t slot;uint64_t incarnation=0,version=0,recordedVersion=0,aliasVersion=0,acknowledged=0;};
  NativeWriterInbox121(uint32_t entities,uint32_t sources):entities_(entities),sources_(sources){}
  static uint64_t RequiredBytes(uint32_t entities,uint32_t sources) noexcept {
    return sizeof(NativeWriterInbox121)+256+(uint64_t(entities)+sources)*sizeof(Cell)+
      ((uint64_t(entities)+63)/64+(uint64_t(sources)+63)/64)*sizeof(std::atomic<uint64_t>);
  }
  void Revoke() noexcept {valid_.store(false,std::memory_order_release);}
  uint64_t Sequence() const noexcept {
    if(writers_.load(std::memory_order_acquire))return 0;
    const auto value=sequence_.load(std::memory_order_acquire);
    return Valid() && !writers_.load(std::memory_order_acquire) && sequence_.load(std::memory_order_acquire)==value?value:0;
  }
  bool Valid() const noexcept {return valid_.load(std::memory_order_acquire);}
  uint32_t Capacity(NativeWriterInboxDomain121 d) const noexcept {return Get(d).count;}
private:
  void Register(NativeWriterInboxDomain121 d,uint32_t slot,uint64_t incarnation) noexcept {
    auto &b=Get(d);if(slot>=b.count || !incarnation){Revoke();return;}
    b.cells[slot].incarnation.store(incarnation,std::memory_order_release);
  }
public:
  void Notify(NativeWriterInboxDomain121 d,uint32_t slot,uint64_t incarnation,bool nativeRecord=false,
      WriterCall121 call=WriterCall121::Unspecified) noexcept {
    struct Publish {
      NativeWriterInbox121 &q;
      WriterEndpoint121 endpoint;
      Publish(NativeWriterInbox121 &owner,WriterEndpoint121 value):q(owner),endpoint(value) {
        if(q.writers_.fetch_add(1,std::memory_order_acq_rel)==UINT64_MAX)q.Revoke();
      }
      ~Publish() {
        const auto before=q.sequence_.fetch_add(1,std::memory_order_acq_rel);
        if(before==UINT64_MAX)q.Revoke();
        q.writers_.fetch_sub(1,std::memory_order_release);
        if(before!=UINT64_MAX) {
          endpoint.sequence=before+1;
          RecordWriterEndpoint121(&q, endpoint);
        }
      }
    } publish(*this, {0,incarnation,0,0,slot,
        call==WriterCall121::LegacyMd5Pose?writerPoseGameEntity121:-1,d,call,false});
    if(!Valid())return;auto &b=Get(d);
    if(slot>=b.count){Revoke();return;}
    auto &c=b.cells[slot];
    if(!incarnation || c.incarnation.load(std::memory_order_acquire)!=incarnation)return;
    auto v=c.version.load(std::memory_order_relaxed);
    for(;;){if(v==UINT64_MAX){Revoke();return;}
      if(c.version.compare_exchange_weak(v,v+1,std::memory_order_release,std::memory_order_relaxed))break;}
    if(nativeRecord)PublishMax(c.recordedVersion,v+1);
    else PublishMax(c.aliasVersion,v+1);
    b.pending[slot/64].fetch_or(uint64_t(1)<<(slot%64),std::memory_order_release);
    publish.endpoint.cellPublished=true;
  }
  uint32_t Next(NativeWriterInboxDomain121 d,uint32_t first) const noexcept {
    const auto &b=Get(d);if(!Valid() || first>=b.count)return b.count;
    uint32_t word=first/64;auto bits=b.pending[word].load(std::memory_order_acquire)&(~uint64_t(0)<<(first%64));
    for(;;){if(bits){uint32_t bit=0;while(!(bits&1)){bits>>=1;++bit;}const auto slot=word*64+bit;return slot<b.count?slot:b.count;}
      if(++word>=b.words)return b.count;bits=b.pending[word].load(std::memory_order_acquire);}
  }
  bool Peek(NativeWriterInboxDomain121 d,uint32_t slot,Event &out) const noexcept {
    const auto &b=Get(d);out={d,slot};if(!Valid() || slot>=b.count)return false;
    if(!(b.pending[slot/64].load(std::memory_order_acquire)&(uint64_t(1)<<(slot%64))))return false;
    out.incarnation=b.cells[slot].incarnation.load(std::memory_order_acquire);
    out.version=b.cells[slot].version.load(std::memory_order_acquire);
    out.recordedVersion=b.cells[slot].recordedVersion.load(std::memory_order_acquire);
    out.aliasVersion=b.cells[slot].aliasVersion.load(std::memory_order_acquire);
    out.acknowledged=b.cells[slot].acknowledged.load(std::memory_order_acquire);return out.incarnation && out.version;
  }
  bool Matches(const Event &e) const noexcept {
    const auto &b=Get(e.domain);return Valid() && e.slot<b.count &&
      b.cells[e.slot].incarnation.load(std::memory_order_acquire)==e.incarnation &&
      b.cells[e.slot].version.load(std::memory_order_acquire)==e.version;
  }
private:
  bool Mirrored(const Event &e) const noexcept {return Matches(e) && Get(e.domain).cells[e.slot].mirrored==e.version;}
  void MarkMirrored(const Event &e) noexcept {if(Matches(e))Get(e.domain).cells[e.slot].mirrored=e.version;}
  bool Acknowledge(const Event &e) noexcept {
    auto &b=Get(e.domain);
    if(!Valid() || e.slot>=b.count || !e.incarnation || !e.version)return false;
    auto &cell=b.cells[e.slot];
    if(cell.incarnation.load(std::memory_order_acquire)!=e.incarnation ||
        cell.version.load(std::memory_order_acquire)<e.version)return false;
    // Called ONLY after successful CPU publication. A notification may arrive
    // after the final fence: acknowledge precisely the published prefix, never
    // the newer event. Version counters are monotonic across slot incarnations;
    // generation still has to match before touching this owner's cursor.
    PublishMax(cell.acknowledged,e.version);
    const auto bit=uint64_t(1)<<(e.slot%64);
    if(cell.version.load(std::memory_order_acquire)==e.version) {
      b.pending[e.slot/64].fetch_and(~bit,std::memory_order_acq_rel);
      if(!Matches(e))b.pending[e.slot/64].fetch_or(bit,std::memory_order_release);
    }
    return cell.incarnation.load(std::memory_order_acquire)==e.incarnation;
  }
};
class NativeWriterSignal121 {
  friend class NativeSourceProvider;
  friend class NativeWorldMembership;
  std::weak_ptr<NativeWriterInbox121> inbox_;
  NativeWriterInboxDomain121 domain_=NativeWriterInboxDomain121::Entity;
  uint32_t slot_=0;uint64_t incarnation_=0;
private:
  // Only the joined owner installs a signal while native producer jobs are
  // joined. Native object destruction likewise follows the existing join.
  void Attach(const std::shared_ptr<NativeWriterInbox121> &inbox,NativeWriterInboxDomain121 domain,
      uint32_t slot,uint64_t incarnation) noexcept {
    inbox_=inbox;domain_=domain;slot_=slot;incarnation_=incarnation;
    if(inbox)inbox->Register(domain,slot,incarnation);
  }
public:
  void Notify(bool nativeRecord=false, WriterCall121 call=WriterCall121::Unspecified) const noexcept {
    if(auto p=inbox_.lock())p->Notify(domain_,slot_,incarnation_,nativeRecord,call);
  }
};
} // namespace renderer_clean
