#include "aig/aig_converter.h"

#include <stdexcept>
#include <vector>

#include "aig/aig_builder.h"

namespace lf {
namespace aig {

AigGraph to_aig(const Graph& g, bool strash) {
  AigGraph aig;
  aig.module = g.module;
  aig.nets = g.nets;
  aig.nodes.reserve(g.size());

  AigBuilder b(aig, strash, g.size());
  std::vector<Lit> map(g.size(), kLitFalse);
  map[0] = kLitFalse;
  map[1] = kLitTrue;

  for (uint32_t i = 2; i < g.size(); i++) {
    const Node& n = g.nodes[i];
    switch (n.op) {
      case Op::Input:
        map[i] = make_lit(aig.add_input(), false);
        break;
      case Op::FlopQ:
        map[i] = make_lit(aig.add_flop_q(), false);
        break;
      case Op::Not:
        map[i] = b.make_not(map[n.in[0]]);
        break;
      case Op::And:
        map[i] = b.make_and(map[n.in[0]], map[n.in[1]]);
        break;
      case Op::Or:
        map[i] = b.make_or(map[n.in[0]], map[n.in[1]]);
        break;
      case Op::Xor:
        map[i] = b.make_xor(map[n.in[0]], map[n.in[1]]);
        break;
      case Op::Mux:
        map[i] = b.make_mux(map[n.in[0]], map[n.in[1]], map[n.in[2]]);
        break;
      default:
        throw std::runtime_error("to_aig: unexpected node op");
    }
  }

  for (const auto& in : g.inputs) {
    aig.inputs.push_back({in.name, in.bit, lit_node(map[in.node])});
  }
  for (const auto& out : g.outputs) {
    aig.outputs.push_back({out.name, out.bit, map[out.node]});
  }
  for (const auto& f : g.flops) {
    aig.flops.push_back({f.name, f.bit, f.clock, lit_node(map[f.q]), map[f.d]});
  }

  return aig;
}

Graph from_aig(const AigGraph& aig) {
  Graph g;
  g.module = aig.module;
  g.nets = aig.nets;

  std::vector<uint32_t> pos_node(aig.size(), 0);
  std::vector<uint32_t> neg_node(aig.size(), UINT32_MAX);
  pos_node[0] = kFalse;
  neg_node[0] = kTrue;

  auto get_lit = [&](Lit l) -> uint32_t {
    uint32_t id = lit_node(l);
    if (!lit_inv(l)) return pos_node[id];
    if (neg_node[id] == UINT32_MAX) neg_node[id] = g.add(Op::Not, pos_node[id]);
    return neg_node[id];
  };

  for (uint32_t i = 1; i < aig.size(); i++) {
    const AigNode& n = aig.nodes[i];
    switch (n.op) {
      case AigOp::Input:
        pos_node[i] = g.add(Op::Input);
        break;
      case AigOp::FlopQ:
        pos_node[i] = g.add(Op::FlopQ);
        break;
      case AigOp::And: {
        uint32_t a = get_lit(n.in0);
        uint32_t b = get_lit(n.in1);
        pos_node[i] = g.add(Op::And, a, b);
        break;
      }
      default:
        throw std::runtime_error("from_aig: unexpected Const0");
    }
  }

  for (const auto& in : aig.inputs) {
    g.inputs.push_back({in.name, in.bit, pos_node[in.node]});
  }
  for (const auto& out : aig.outputs) {
    g.outputs.push_back({out.name, out.bit, get_lit(out.lit)});
  }
  for (const auto& f : aig.flops) {
    g.flops.push_back({f.name, f.bit, f.clock, pos_node[f.q], get_lit(f.d)});
  }

  return g;
}

}  // namespace aig
}  // namespace lf
