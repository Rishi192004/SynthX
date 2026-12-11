#pragma once

#include <utility>
#include <vector>

#include "aig/aig_ir.h"

namespace lf {
namespace aig {

// Open-addressing structural hash table for AIG AND nodes.
// Stores only node IDs; fanin literals (in0, in1) are read back from AigGraph.
class AigStrashTable {
 public:
  void init(size_t expected);
  Lit find_or_add(AigGraph& g, Lit a, Lit b);

 private:
  static size_t hash(Lit a, Lit b);
  void grow(const AigGraph& g);

  std::vector<uint32_t> slots_;
  size_t used_ = 0;
};

// AIG node factory supporting constant/complement folding, structural hashing,
// and De Morgan construction of OR, XOR, and MUX from AND + inverters.
struct AigBuilder {
  AigGraph& g;
  bool strash;
  AigStrashTable table;

  explicit AigBuilder(AigGraph& out, bool enable_strash = true, size_t expected = 0);

  Lit make_not(Lit a) const { return lit_not(a); }
  Lit make_and(Lit a, Lit b);
  Lit make_or(Lit a, Lit b);
  Lit make_xor(Lit a, Lit b);
  Lit make_mux(Lit s, Lit t, Lit e);
};

}  // namespace aig
}  // namespace lf
