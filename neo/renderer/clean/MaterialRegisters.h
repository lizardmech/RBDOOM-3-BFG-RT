// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstddef>
#include <initializer_list>
#include <memory>
#include <string>
#include <vector>
#include <utility>
namespace native_frontend {
// Declaration file bytes are immutable values too. Sharing never substitutes
// for native declaration identity, evaluation or image revision validation.
class MaterialDeclaration {
  std::shared_ptr<const std::string> text_;
public:
  MaterialDeclaration()=default;
  MaterialDeclaration(const char *s):text_(std::make_shared<const std::string>(s)){}
  MaterialDeclaration &operator=(const char *s){text_=std::make_shared<const std::string>(s);return *this;}
  MaterialDeclaration &operator=(std::string s){text_=std::make_shared<const std::string>(std::move(s));return *this;}
  static MaterialDeclaration Copy(const char *s,size_t n) {
    MaterialDeclaration result;if(n)result.text_=std::make_shared<const std::string>(s,n);return result;
  }
  // A const value owner may carry a retained-capture logical byte reservation.
  static MaterialDeclaration FromOwned(std::shared_ptr<const std::string> text) {
    MaterialDeclaration result; result.text_=std::move(text); return result;
  }
  const std::string &Value() const {static const std::string empty;return text_?*text_:empty;}
  const char *c_str() const {return Value().c_str();}
  const char *data() const {return Value().data();}
  size_t size() const {return Value().size();}
  bool empty() const {return Value().empty();}
  // Identity-only lifetime witness for bounded immutable-owner accounting.
  // The alias carries no payload pointer and cannot mutate the declaration.
  std::weak_ptr<const void> AllocationIdentity() const {
    return std::shared_ptr<const void>(text_,nullptr);
  }
  auto begin() const {return Value().begin();}auto end() const {return Value().end();}
  friend bool operator==(const MaterialDeclaration &a,const MaterialDeclaration &b){return a.Value()==b.Value();}
  friend bool operator!=(const MaterialDeclaration &a,const MaterialDeclaration &b){return !(a==b);}
  friend bool operator<(const MaterialDeclaration &a,const MaterialDeclaration &b){return a.Value()<b.Value();}
};
// Owned material values, never native storage. Published snapshots can share
// an immutable block. Mutable access detaches to an ordinary vector; subsequent
// copies of that mutable state are deep copies, so an outstanding mutable
// pointer/reference cannot modify a later copy. No cross-frame/native cache.
class MaterialRegisters {
  std::vector<float> local_;
  std::shared_ptr<const std::vector<float>> frozen_;
  const std::vector<float> &Read() const {return frozen_?*frozen_:local_;}
  std::vector<float> &Write() {
    if(frozen_){local_=*frozen_;frozen_.reset();}return local_;
  }
public:
  MaterialRegisters()=default;
  MaterialRegisters(std::initializer_list<float> values):local_(values){}
  MaterialRegisters(const MaterialRegisters &)=default;
  MaterialRegisters(MaterialRegisters &&) noexcept=default;
  MaterialRegisters &operator=(const MaterialRegisters &)=default;
  MaterialRegisters &operator=(MaterialRegisters &&) noexcept=default;
  MaterialRegisters &operator=(std::vector<float> values) {local_=std::move(values);frozen_.reset();return *this;}
  MaterialRegisters &operator=(std::initializer_list<float> values) {local_.assign(values);frozen_.reset();return *this;}
  static MaterialRegisters FrozenCopy(const float *values,size_t count) {
    MaterialRegisters result;
    if(count)result.frozen_=std::make_shared<const std::vector<float>>(values,values+count);
    return result;
  }
  static MaterialRegisters FromOwned(std::shared_ptr<const std::vector<float>> values) {
    MaterialRegisters result; result.frozen_=std::move(values); return result;
  }
  size_t size() const {return Read().size();}
  size_t capacity() const {return Read().capacity();}
  bool empty() const {return Read().empty();}
  // Diagnostic lifetime witness. It cannot mutate or retain the value block.
  std::weak_ptr<const std::vector<float>> FrozenWitness() const {return frozen_;}
  const float *data() const {return Read().data();}
  float *data() {return Write().data();}
  const float &operator[](size_t n) const {return Read()[n];}
  float &operator[](size_t n) {return Write()[n];}
  const float &at(size_t n) const {return Read().at(n);}
  float &at(size_t n) {return Write().at(n);}
  auto begin() const {return Read().begin();}auto end() const {return Read().end();}
  auto begin() {return Write().begin();}auto end() {return Write().end();}
  void resize(size_t n) {Write().resize(n);}
  void reserve(size_t n) {Write().reserve(n);}
  void clear() {local_.clear();frozen_.reset();}
  template<class I> void assign(I first,I last) {
    // Preserve a source range into this object's frozen block until copied.
    if(frozen_){std::vector<float> copy(first,last);local_=std::move(copy);frozen_.reset();}
    else local_.assign(first,last);
  }
  friend bool operator==(const MaterialRegisters &a,const MaterialRegisters &b) {
    return a.Read()==b.Read(); // Keep vector float equality, including NaN behavior.
  }
  friend bool operator!=(const MaterialRegisters &a,const MaterialRegisters &b) {return !(a==b);}
};
} // namespace native_frontend
