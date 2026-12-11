#include "aig/aig_builder.h"

namespace lf {
namespace aig {

void AigStrashTable::init(size_t expected) {
  size_t n = 64;
  while (n < expected * 2) n <<= 1;
  slots_.assign(n, kNoAigNode);
  used_ = 0;
}

size_t AigStrashTable::hash(Lit a, Lit b) {
  uint64_t h = uint64_t(a) * 0x9E3779B97F4A7C15ull;
  h = (h ^ b) * 0xBF58476D1CE4E5B9ull;
  return size_t(h ^ (h >> 29));
}

void AigStrashTable::grow(const AigGraph& g) {
  std::vector<uint32_t> old;
  old.swap(slots_);
  slots_.assign(old.size() * 2, kNoAigNode);
  size_t mask = slots_.size() - 1;
  for (uint32_t id : old) {
    if (id == kNoAigNode) continue;
    const AigNode& n = g.nodes[id];
    size_t h = hash(n.in0, n.in1) & mask;
    while (slots_[h] != kNoAigNode) h = (h + 1) & mask;
    slots_[h] = id;
  }
}

Lit AigStrashTable::find_or_add(AigGraph& g, Lit a, Lit b) {
  if (slots_.empty()) init(64);
  size_t mask = slots_.size() - 1;
  for (size_t h = hash(a, b) & mask;; h = (h + 1) & mask) {
    uint32_t id = slots_[h];
    if (id == kNoAigNode) {
      id = g.add_and(a, b);
      slots_[h] = id;
      if (++used_ * 2 > slots_.size()) grow(g);
      return make_lit(id, false);
    }
    const AigNode& n = g.nodes[id];
    if (n.in0 == a && n.in1 == b) return make_lit(id, false);
  }
}

AigBuilder::AigBuilder(AigGraph& out, bool enable_strash, size_t expected)
    : g(out), strash(enable_strash) {
  if (strash) table.init(expected);
}

Lit AigBuilder::make_and(Lit a, Lit b) {
  if (a == kLitFalse || b == kLitFalse) return kLitFalse;
  if (a == kLitTrue) return b;
  if (b == kLitTrue) return a;
  if (a == b) return a;
  if (a == lit_not(b)) return kLitFalse;
  if (a > b) std::swap(a, b);
  if (!strash) return make_lit(g.add_and(a, b), false);
  return table.find_or_add(g, a, b);
}

Lit AigBuilder::make_or(Lit a, Lit b) {
  return lit_not(make_and(lit_not(a), lit_not(b)));
}

Lit AigBuilder::make_xor(Lit a, Lit b) {
  // a ^ b = (a & ~b) | (~a & b)
  return make_or(make_and(a, lit_not(b)), make_and(lit_not(a), b));
}

Lit AigBuilder::make_mux(Lit s, Lit t, Lit e) {
  // s ? t : e = (s & t) | (~s & e)
  return make_or(make_and(s, t), make_and(lit_not(s), e));
}

}  // namespace aig
}  // namespace lf
