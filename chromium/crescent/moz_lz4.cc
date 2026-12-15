// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/moz_lz4.h"
#include <cstdint>
namespace crescent {
std::optional<std::string> DecodeMozLz4(std::string_view b) {
  constexpr size_t kLimit=64*1024*1024;
  if(b.size()<12 || b.substr(0,8)!=std::string_view("mozLz40\0",8)) return std::nullopt;
  auto byte=[&](size_t i){return static_cast<unsigned char>(b[i]);};
  uint32_t expected=0;
  for(size_t i=0;i<4;++i) expected|=static_cast<uint32_t>(byte(8+i))<<(8*i);
  if(expected>kLimit) return std::nullopt;
  std::string out; out.reserve(expected); size_t pos=12;
  auto length=[&](size_t initial)->std::optional<size_t> {
    size_t n=initial;
    if(n==15) for(;;) {
      if(pos>=b.size()) return std::nullopt;
      const size_t v=byte(pos++);
      if(n>kLimit-v) return std::nullopt;
      n+=v; if(v!=255) break;
    }
    return n;
  };
  while(pos<b.size()) {
    const unsigned token=byte(pos++);
    const auto literal=length(token>>4);
    if(!literal || *literal>b.size()-pos || *literal>expected-out.size()) return std::nullopt;
    out.append(b.substr(pos,*literal)); pos+=*literal;
    if(pos==b.size()) break;
    if(b.size()-pos<2) return std::nullopt;
    const size_t offset=byte(pos)|(static_cast<size_t>(byte(pos+1))<<8); pos+=2;
    if(!offset || offset>out.size()) return std::nullopt;
    const auto match=length(token&15);
    if(!match || *match+4>expected-out.size()) return std::nullopt;
    for(size_t i=0;i<*match+4;++i) out.push_back(out[out.size()-offset]);
  }
  if(out.size()!=expected) return std::nullopt;
  return out;
}
}
