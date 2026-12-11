#include "aig/aig_ir.h"
#include "sim.h"

#include <algorithm>
#include <map>
#include <sstream>
#include <stdexcept>

namespace lf {
namespace aig {

AigGraph::AigGraph() {
  nodes.push_back({AigOp::Const0, 0, 0});
}

uint32_t AigGraph::add_input() {
  nodes.push_back({AigOp::Input, 0, 0});
  return uint32_t(nodes.size() - 1);
}

uint32_t AigGraph::add_flop_q() {
  nodes.push_back({AigOp::FlopQ, 0, 0});
  return uint32_t(nodes.size() - 1);
}

uint32_t AigGraph::add_and(Lit a, Lit b) {
  nodes.push_back({AigOp::And, a, b});
  return uint32_t(nodes.size() - 1);
}

AigGraph AigGraph::empty_like() const {
  AigGraph g;
  g.module = module;
  g.nets = nets;
  return g;
}

void verify_aig(const AigGraph& g) {
  auto fail = [&](const std::string& msg) {
    throw std::runtime_error("AIG verify (" + g.module + "): " + msg);
  };
  if (g.size() < 1 || g.nodes[0].op != AigOp::Const0) {
    fail("node 0 must be Const0");
  }
  size_t n_in = 0, n_q = 0;
  for (uint32_t i = 1; i < g.size(); i++) {
    const AigNode& n = g.nodes[i];
    if (n.op == AigOp::Const0) fail("Const0 at non-zero id " + std::to_string(i));
    if (n.op == AigOp::Input) n_in++;
    if (n.op == AigOp::FlopQ) n_q++;
    if (n.op == AigOp::And) {
      if (lit_node(n.in0) >= i || lit_node(n.in1) >= i) {
        fail("AND node " + std::to_string(i) + " reads a later node");
      }
    }
  }
  if (n_in != g.inputs.size()) fail("input node count does not match input list");
  if (n_q != g.flops.size()) fail("flopq node count does not match flop list");
  for (const auto& b : g.inputs) {
    if (b.node >= g.size() || g.nodes[b.node].op != AigOp::Input) {
      fail("input " + b.name + " points at a non-input");
    }
  }
  for (const auto& f : g.flops) {
    if (f.q >= g.size() || g.nodes[f.q].op != AigOp::FlopQ) {
      fail("flop " + f.name + " q is not a flopq node");
    }
    if (lit_node(f.d) >= g.size()) fail("flop " + f.name + " d out of range");
  }
  for (const auto& o : g.outputs) {
    if (lit_node(o.lit) >= g.size()) fail("output " + o.name + " out of range");
  }
}

namespace {

void fmt_lit(std::ostringstream& os, Lit l) {
  if (l == kLitFalse) {
    os << "0";
    return;
  }
  if (l == kLitTrue) {
    os << "1";
    return;
  }
  if (lit_inv(l)) os << "~";
  os << "n" << lit_node(l);
}

std::string var_key(const std::string& kind, const std::string& name, int bit) {
  return kind + ":" + name + "[" + std::to_string(bit) + "]";
}

uint64_t splitmix(uint64_t& s) {
  uint64_t z = (s += 0x9E3779B97F4A7C15ull);
  z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
  z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
  return z ^ (z >> 31);
}

uint64_t eval_lit_word(const std::vector<uint64_t>& v, Lit l, size_t words, size_t w) {
  uint64_t val = v[size_t(lit_node(l)) * words + w];
  return lit_inv(l) ? ~val : val;
}

std::map<uint32_t, size_t> graph_source_slots(const Graph& g, const std::map<std::string, size_t>& vars) {
  std::map<uint32_t, size_t> slots;
  for (const auto& b : g.inputs) {
    auto it = vars.find(var_key("in", b.name, b.bit));
    if (it == vars.end()) throw std::runtime_error("input " + b.name + " missing from reference");
    slots[b.node] = it->second;
  }
  for (const auto& f : g.flops) {
    auto it = vars.find(var_key("ff", f.name, f.bit));
    if (it == vars.end()) throw std::runtime_error("flop " + f.name + " missing from reference");
    slots[f.q] = it->second;
  }
  return slots;
}

std::map<uint32_t, size_t> aig_source_slots(const AigGraph& g, const std::map<std::string, size_t>& vars) {
  std::map<uint32_t, size_t> slots;
  for (const auto& b : g.inputs) {
    auto it = vars.find(var_key("in", b.name, b.bit));
    if (it == vars.end()) throw std::runtime_error("input " + b.name + " missing from reference");
    slots[b.node] = it->second;
  }
  for (const auto& f : g.flops) {
    auto it = vars.find(var_key("ff", f.name, f.bit));
    if (it == vars.end()) continue;
    slots[f.q] = it->second;
  }
  return slots;
}

}  // namespace

std::string dump_aig(const AigGraph& g) {
  std::ostringstream os;
  os << "aig module " << g.module << "\n";
  for (const auto& b : g.inputs) os << "  n" << b.node << " = input " << b.name << "[" << b.bit << "]\n";
  for (const auto& f : g.flops) {
    os << "  n" << f.q << " = flop " << f.name << "[" << f.bit << "] d=";
    fmt_lit(os, f.d);
    os << "\n";
  }
  for (uint32_t i = 1; i < g.size(); i++) {
    const AigNode& n = g.nodes[i];
    if (n.op != AigOp::And) continue;
    os << "  n" << i << " = and ";
    fmt_lit(os, n.in0);
    os << " ";
    fmt_lit(os, n.in1);
    os << "\n";
  }
  for (const auto& o : g.outputs) {
    os << "  " << o.name << "[" << o.bit << "] <- ";
    fmt_lit(os, o.lit);
    os << "\n";
  }
  return os.str();
}

std::vector<uint64_t> simulate_aig(const AigGraph& g, const std::vector<uint64_t>& source_words, size_t words) {
  std::vector<uint64_t> v(g.size() * words, 0);
  size_t src = 0;
  for (uint32_t i = 1; i < g.size(); i++) {
    const AigNode& n = g.nodes[i];
    uint64_t* out = &v[size_t(i) * words];
    if (is_aig_source(n.op)) {
      for (size_t w = 0; w < words; w++) out[w] = source_words[src * words + w];
      src++;
      continue;
    }
    const uint64_t* a = &v[size_t(lit_node(n.in0)) * words];
    const uint64_t* b = &v[size_t(lit_node(n.in1)) * words];
    const uint64_t mask0 = lit_inv(n.in0) ? ~0ull : 0ull;
    const uint64_t mask1 = lit_inv(n.in1) ? ~0ull : 0ull;
    for (size_t w = 0; w < words; w++) {
      out[w] = (a[w] ^ mask0) & (b[w] ^ mask1);
    }
  }
  return v;
}

AigEquivResult check_aig_vs_graph(const Graph& ref, const AigGraph& impl, size_t random_words, uint64_t seed) {
  AigEquivResult res;
  std::map<std::string, size_t> vars;
  for (const auto& b : ref.inputs) vars.emplace(var_key("in", b.name, b.bit), vars.size());
  for (const auto& f : ref.flops) vars.emplace(var_key("ff", f.name, f.bit), vars.size());

  struct Probe {
    std::string name;
    uint32_t ref_node;
    Lit impl_lit;
  };
  std::vector<Probe> probes;
  std::map<std::string, Lit> impl_out;
  for (const auto& o : impl.outputs) impl_out[var_key("out", o.name, o.bit)] = o.lit;
  for (const auto& o : ref.outputs) {
    auto it = impl_out.find(var_key("out", o.name, o.bit));
    if (it == impl_out.end()) {
      res.equal = false;
      res.detail = "output " + o.name + "[" + std::to_string(o.bit) + "] missing";
      return res;
    }
    probes.push_back({o.name + "[" + std::to_string(o.bit) + "]", o.node, it->second});
  }
  if (impl_out.size() != ref.outputs.size()) {
    res.equal = false;
    res.detail = "output count differs";
    return res;
  }

  std::map<std::string, Lit> impl_ff;
  for (const auto& f : impl.flops) impl_ff[var_key("ff", f.name, f.bit)] = f.d;
  for (const auto& f : ref.flops) {
    auto it = impl_ff.find(var_key("ff", f.name, f.bit));
    if (it != impl_ff.end()) probes.push_back({f.name + "[" + std::to_string(f.bit) + "].d", f.d, it->second});
  }

  auto ref_slot = graph_source_slots(ref, vars);
  auto impl_slot = aig_source_slots(impl, vars);

  size_t nv = vars.size();
  res.exhaustive = nv <= 16;
  size_t total_words = res.exhaustive ? (nv <= 6 ? 1 : size_t(1) << (nv - 6)) : random_words;
  res.patterns = res.exhaustive ? (uint64_t(1) << nv) : uint64_t(total_words) * 64;

  const size_t chunk = 8;
  uint64_t rng = seed;
  for (size_t base = 0; base < total_words; base += chunk) {
    size_t words = std::min(chunk, total_words - base);
    std::vector<uint64_t> var_words(nv * words);
    for (size_t k = 0; k < nv; k++) {
      for (size_t w = 0; w < words; w++) {
        uint64_t x;
        if (!res.exhaustive) x = splitmix(rng);
        else if (k < 6) {
          static const uint64_t low[6] = {0xAAAAAAAAAAAAAAAAull, 0xCCCCCCCCCCCCCCCCull, 0xF0F0F0F0F0F0F0F0ull,
                                          0xFF00FF00FF00FF00ull, 0xFFFF0000FFFF0000ull, 0xFFFFFFFF00000000ull};
          x = low[k];
        } else {
          x = ((base + w) >> (k - 6)) & 1 ? ~0ull : 0;
        }
        var_words[k * words + w] = x;
      }
    }
    std::vector<uint64_t> ref_src;
    for (uint32_t i = 2; i < ref.size(); i++) {
      if (!is_source(ref.nodes[i].op)) continue;
      auto it = ref_slot.find(i);
      for (size_t w = 0; w < words; w++) ref_src.push_back(it == ref_slot.end() ? 0 : var_words[it->second * words + w]);
    }
    std::vector<uint64_t> impl_src;
    for (uint32_t i = 1; i < impl.size(); i++) {
      if (!is_aig_source(impl.nodes[i].op)) continue;
      auto it = impl_slot.find(i);
      for (size_t w = 0; w < words; w++) impl_src.push_back(it == impl_slot.end() ? 0 : var_words[it->second * words + w]);
    }
    auto va = simulate(ref, ref_src, words);
    auto vb = simulate_aig(impl, impl_src, words);
    for (const auto& p : probes) {
      for (size_t w = 0; w < words; w++) {
        uint64_t bval = eval_lit_word(vb, p.impl_lit, words, w);
        uint64_t diff = va[size_t(p.ref_node) * words + w] ^ bval;
        if (!diff) continue;
        int bit = __builtin_ctzll(diff);
        res.equal = false;
        res.detail = p.name + " differs (pattern " + std::to_string((base + w) * 64 + bit) + ")";
        return res;
      }
    }
  }
  return res;
}

AigEquivResult check_aig_equivalence(const AigGraph& ref, const AigGraph& impl, size_t random_words, uint64_t seed) {
  AigEquivResult res;
  std::map<std::string, size_t> vars;
  for (const auto& b : ref.inputs) vars.emplace(var_key("in", b.name, b.bit), vars.size());
  for (const auto& f : ref.flops) vars.emplace(var_key("ff", f.name, f.bit), vars.size());

  struct Probe {
    std::string name;
    Lit a, b;
  };
  std::vector<Probe> probes;
  std::map<std::string, Lit> impl_out;
  for (const auto& o : impl.outputs) impl_out[var_key("out", o.name, o.bit)] = o.lit;
  for (const auto& o : ref.outputs) {
    auto it = impl_out.find(var_key("out", o.name, o.bit));
    if (it == impl_out.end()) {
      res.equal = false;
      res.detail = "output " + o.name + "[" + std::to_string(o.bit) + "] missing";
      return res;
    }
    probes.push_back({o.name + "[" + std::to_string(o.bit) + "]", o.lit, it->second});
  }
  if (impl_out.size() != ref.outputs.size()) {
    res.equal = false;
    res.detail = "output count differs";
    return res;
  }

  std::map<std::string, Lit> impl_ff;
  for (const auto& f : impl.flops) impl_ff[var_key("ff", f.name, f.bit)] = f.d;
  for (const auto& f : ref.flops) {
    auto it = impl_ff.find(var_key("ff", f.name, f.bit));
    if (it != impl_ff.end()) probes.push_back({f.name + "[" + std::to_string(f.bit) + "].d", f.d, it->second});
  }

  auto ref_slot = aig_source_slots(ref, vars);
  auto impl_slot = aig_source_slots(impl, vars);

  size_t nv = vars.size();
  res.exhaustive = nv <= 16;
  size_t total_words = res.exhaustive ? (nv <= 6 ? 1 : size_t(1) << (nv - 6)) : random_words;
  res.patterns = res.exhaustive ? (uint64_t(1) << nv) : uint64_t(total_words) * 64;

  const size_t chunk = 8;
  uint64_t rng = seed;
  for (size_t base = 0; base < total_words; base += chunk) {
    size_t words = std::min(chunk, total_words - base);
    std::vector<uint64_t> var_words(nv * words);
    for (size_t k = 0; k < nv; k++) {
      for (size_t w = 0; w < words; w++) {
        uint64_t x;
        if (!res.exhaustive) x = splitmix(rng);
        else if (k < 6) {
          static const uint64_t low[6] = {0xAAAAAAAAAAAAAAAAull, 0xCCCCCCCCCCCCCCCCull, 0xF0F0F0F0F0F0F0F0ull,
                                          0xFF00FF00FF00FF00ull, 0xFFFF0000FFFF0000ull, 0xFFFFFFFF00000000ull};
          x = low[k];
        } else {
          x = ((base + w) >> (k - 6)) & 1 ? ~0ull : 0;
        }
        var_words[k * words + w] = x;
      }
    }
    auto feed = [&](const AigGraph& g, const std::map<uint32_t, size_t>& slots) {
      std::vector<uint64_t> src;
      for (uint32_t i = 1; i < g.size(); i++) {
        if (!is_aig_source(g.nodes[i].op)) continue;
        auto it = slots.find(i);
        for (size_t w = 0; w < words; w++) src.push_back(it == slots.end() ? 0 : var_words[it->second * words + w]);
      }
      return simulate_aig(g, src, words);
    };
    auto va = feed(ref, ref_slot);
    auto vb = feed(impl, impl_slot);
    for (const auto& p : probes) {
      for (size_t w = 0; w < words; w++) {
        uint64_t aval = eval_lit_word(va, p.a, words, w);
        uint64_t bval = eval_lit_word(vb, p.b, words, w);
        uint64_t diff = aval ^ bval;
        if (!diff) continue;
        int bit = __builtin_ctzll(diff);
        res.equal = false;
        res.detail = p.name + " differs (pattern " + std::to_string((base + w) * 64 + bit) + ")";
        return res;
      }
    }
  }
  return res;
}

}  // namespace aig
}  // namespace lf
