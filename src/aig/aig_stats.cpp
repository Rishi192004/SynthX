#include "aig/aig_stats.h"

#include <algorithm>
#include <sstream>

namespace lf {
namespace aig {

std::vector<int> aig_levels(const AigGraph& g) {
  std::vector<int> lv(g.size(), 0);
  for (uint32_t i = 1; i < g.size(); i++) {
    const AigNode& n = g.nodes[i];
    if (n.op != AigOp::And) continue;
    lv[i] = 1 + std::max(lv[lit_node(n.in0)], lv[lit_node(n.in1)]);
  }
  return lv;
}

AigStats measure_aig(const AigGraph& g) {
  AigStats s;
  for (uint32_t i = 1; i < g.size(); i++) {
    const AigNode& n = g.nodes[i];
    if (n.op != AigOp::And) continue;
    s.ands++;
    if (lit_inv(n.in0)) s.inverters++;
    if (lit_inv(n.in1)) s.inverters++;
  }
  for (const auto& o : g.outputs) {
    if (lit_inv(o.lit)) s.inverters++;
  }
  for (const auto& f : g.flops) {
    if (lit_inv(f.d)) s.inverters++;
  }
  s.inputs = g.inputs.size();
  s.outputs = g.outputs.size();
  s.flops = g.flops.size();

  auto lv = aig_levels(g);
  for (const auto& o : g.outputs) s.depth = std::max(s.depth, lv[lit_node(o.lit)]);
  for (const auto& f : g.flops) s.depth = std::max(s.depth, lv[lit_node(f.d)]);
  return s;
}

std::string format_aig_stats(const std::string& module, const AigStats& before, const AigStats& after) {
  auto pct = [](size_t a, size_t b) { return a ? 100.0 * (double(b) - double(a)) / double(a) : 0.0; };
  std::ostringstream os;
  os << module << " (AIG): " << before.inputs << " inputs, " << before.outputs << " outputs\n";
  os << "  initial    ands " << before.ands << "  depth " << before.depth << "  flops " << before.flops
     << "  (inv edges " << before.inverters << ")\n";
  os << "  optimized  ands " << after.ands << "  depth " << after.depth << "  flops " << after.flops
     << "  (inv edges " << after.inverters << ")\n";
  char buf[128];
  std::snprintf(buf, sizeof(buf), "  ands %+.1f%%, depth %d -> %d\n", pct(before.ands, after.ands),
                before.depth, after.depth);
  os << buf;
  return os.str();
}

}  // namespace aig
}  // namespace lf
