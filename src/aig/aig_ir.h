#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "ir.h"

namespace lf {
namespace aig {

// AIG literal: bit 0 is the complement flag, bits [31:1] are the node index.
// Node 0 is always Const0, so Lit 0 = false (1'b0) and Lit 1 = true (1'b1).
using Lit = uint32_t;

constexpr Lit kLitFalse = 0;
constexpr Lit kLitTrue = 1;
constexpr uint32_t kNoAigNode = UINT32_MAX;

inline constexpr Lit make_lit(uint32_t node, bool inv = false) {
  return (node << 1) | uint32_t(inv);
}
inline constexpr uint32_t lit_node(Lit l) { return l >> 1; }
inline constexpr bool lit_inv(Lit l) { return (l & 1u) != 0; }
inline constexpr Lit lit_not(Lit l) { return l ^ 1u; }
inline constexpr bool lit_is_const(Lit l) { return l <= 1u; }

enum class AigOp : uint8_t { Const0, Input, FlopQ, And };

inline bool is_aig_source(AigOp op) { return op != AigOp::And; }

struct AigNode {
  AigOp op;
  Lit in0;
  Lit in1;
};

struct AigInputRef {
  std::string name;
  int bit;
  uint32_t node;
};

struct AigBitRef {
  std::string name;
  int bit;
  Lit lit;
};

struct AigFlop {
  std::string name;
  int bit;
  std::string clock;
  uint32_t q;
  Lit d;
};

struct AigGraph {
  std::string module;
  std::vector<NetDecl> nets;
  std::vector<AigNode> nodes;
  std::vector<AigInputRef> inputs;
  std::vector<AigBitRef> outputs;
  std::vector<AigFlop> flops;

  AigGraph();

  uint32_t add_input();
  uint32_t add_flop_q();
  uint32_t add_and(Lit a, Lit b);

  size_t size() const { return nodes.size(); }
  const AigNode& at(uint32_t i) const { return nodes[i]; }
  AigGraph empty_like() const;
};

// Structural sanity check (Const0 at 0, topological order, valid indices).
// Throws std::runtime_error on violation.
void verify_aig(const AigGraph& g);

std::string dump_aig(const AigGraph& g);

// Bit-parallel simulation (64 patterns per machine word).
// values[node * words + w] holds the non-inverted value of node `node`.
std::vector<uint64_t> simulate_aig(const AigGraph& g, const std::vector<uint64_t>& source_words, size_t words);

struct AigEquivResult {
  bool equal = true;
  bool exhaustive = false;
  uint64_t patterns = 0;
  std::string detail;
};

// Equivalence check between a reference lf::Graph and an AigGraph.
AigEquivResult check_aig_vs_graph(const Graph& ref, const AigGraph& impl, size_t random_words = 256,
                                  uint64_t seed = 1);

// Equivalence check between two AigGraphs.
AigEquivResult check_aig_equivalence(const AigGraph& ref, const AigGraph& impl, size_t random_words = 256,
                                     uint64_t seed = 1);

}  // namespace aig
}  // namespace lf
