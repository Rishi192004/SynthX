#include "aig/aig_optimizer.h"

#include <algorithm>
#include <chrono>
#include <iterator>
#include <queue>

#include "aig/aig_builder.h"
#include "aig/aig_stats.h"

namespace lf {
namespace aig {

namespace {

inline Lit remap_lit(const std::vector<Lit>& map, Lit l) {
  Lit base = map[lit_node(l)];
  return lit_inv(l) ? lit_not(base) : base;
}

template <class Fn>
void rebuild_aig(const AigGraph& g, AigGraph& out, std::vector<Lit>& map, Fn&& fn) {
  map.assign(g.size(), kLitFalse);
  map[0] = kLitFalse;
  for (uint32_t i = 1; i < g.size(); i++) {
    const AigNode& n = g.nodes[i];
    if (n.op == AigOp::Input) {
      map[i] = make_lit(out.add_input(), false);
    } else if (n.op == AigOp::FlopQ) {
      map[i] = make_lit(out.add_flop_q(), false);
    } else {
      Lit a = remap_lit(map, n.in0);
      Lit b = remap_lit(map, n.in1);
      map[i] = fn(i, a, b);
    }
  }
  for (const auto& in : g.inputs) out.inputs.push_back({in.name, in.bit, lit_node(map[in.node])});
  for (const auto& o : g.outputs) out.outputs.push_back({o.name, o.bit, remap_lit(map, o.lit)});
  for (const auto& f : g.flops) out.flops.push_back({f.name, f.bit, f.clock, lit_node(map[f.q]), remap_lit(map, f.d)});
}

std::vector<uint32_t> aig_fanout_counts(const AigGraph& g) {
  std::vector<uint32_t> fo(g.size(), 0);
  for (uint32_t i = 1; i < g.size(); i++) {
    const AigNode& n = g.nodes[i];
    if (n.op == AigOp::And) {
      fo[lit_node(n.in0)]++;
      fo[lit_node(n.in1)]++;
    }
  }
  for (const auto& o : g.outputs) fo[lit_node(o.lit)]++;
  for (const auto& f : g.flops) fo[lit_node(f.d)]++;
  return fo;
}

uint64_t splitmix(uint64_t& s) {
  uint64_t z = (s += 0x9E3779B97F4A7C15ull);
  z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
  z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
  return z ^ (z >> 31);
}

uint64_t var_word(int k, size_t w) {
  static const uint64_t low[6] = {0xAAAAAAAAAAAAAAAAull, 0xCCCCCCCCCCCCCCCCull, 0xF0F0F0F0F0F0F0F0ull,
                                  0xFF00FF00FF00FF00ull, 0xFFFF0000FFFF0000ull, 0xFFFFFFFF00000000ull};
  if (k < 6) return low[k];
  return (w >> (k - 6)) & 1 ? ~0ull : 0ull;
}

uint64_t fnv_hash(const uint64_t* v, int W, bool invert) {
  uint64_t h = 1469598103934665603ull;
  uint64_t mask = invert ? ~0ull : 0ull;
  for (int w = 0; w < W; w++) {
    h = (h ^ (v[w] ^ mask)) * 1099511628211ull;
  }
  return h;
}

// 2-level algebraic AIG rewrite on candidate AND(a, b) in `out`.
Lit rewrite_and(AigBuilder& mk, Lit a, Lit b) {
  const AigGraph& g = mk.g;
  auto try_one = [&](Lit x, Lit y) -> Lit {
    const AigNode& ny = g.nodes[lit_node(y)];
    if (ny.op != AigOp::And) return kNoAigNode;
    if (!lit_inv(y)) {
      // x & (x & z) = x & z;  x & (~x & z) = 0
      if (ny.in0 == x || ny.in1 == x) return y;
      if (ny.in0 == lit_not(x) || ny.in1 == lit_not(x)) return kLitFalse;
    } else {
      // x & ~(x & z) = x & ~z;  x & ~(~x & z) = x
      if (ny.in0 == x) return mk.make_and(x, lit_not(ny.in1));
      if (ny.in1 == x) return mk.make_and(x, lit_not(ny.in0));
      if (ny.in0 == lit_not(x) || ny.in1 == lit_not(x)) return x;
    }
    return kNoAigNode;
  };

  if (Lit r = try_one(a, b); r != kNoAigNode) return r;
  if (Lit r = try_one(b, a); r != kNoAigNode) return r;

  // Consensus: ~(x & y) & ~(x & ~y) = ~x
  if (lit_inv(a) && lit_inv(b)) {
    const AigNode& na = g.nodes[lit_node(a)];
    const AigNode& nb = g.nodes[lit_node(b)];
    if (na.op == AigOp::And && nb.op == AigOp::And) {
      Lit a0 = na.in0, a1 = na.in1;
      Lit b0 = nb.in0, b1 = nb.in1;
      if (a0 == b0 && a1 == lit_not(b1)) return lit_not(a0);
      if (a0 == b1 && a1 == lit_not(b0)) return lit_not(a0);
      if (a1 == b0 && a0 == lit_not(b1)) return lit_not(a1);
      if (a1 == b1 && a0 == lit_not(b0)) return lit_not(a1);
    }
  }
  return mk.make_and(a, b);
}

}  // namespace

void aig_strash(AigGraph& g) {
  AigGraph out = g.empty_like();
  out.nodes.reserve(g.size());
  AigBuilder mk(out, true, g.size());
  std::vector<Lit> map;
  rebuild_aig(g, out, map, [&](uint32_t, Lit a, Lit b) { return mk.make_and(a, b); });
  g = std::move(out);
}

void aig_dce(AigGraph& g) {
  std::vector<char> live(g.size(), 0);
  std::vector<int> flop_of(g.size(), -1);
  for (size_t f = 0; f < g.flops.size(); f++) flop_of[g.flops[f].q] = (int)f;

  std::vector<uint32_t> stack;
  for (const auto& o : g.outputs) stack.push_back(lit_node(o.lit));
  while (!stack.empty()) {
    uint32_t x = stack.back();
    stack.pop_back();
    if (x == 0 || live[x]) continue;
    live[x] = 1;
    const AigNode& n = g.nodes[x];
    if (n.op == AigOp::FlopQ) {
      stack.push_back(lit_node(g.flops[flop_of[x]].d));
    } else if (n.op == AigOp::And) {
      stack.push_back(lit_node(n.in0));
      stack.push_back(lit_node(n.in1));
    }
  }

  AigGraph out = g.empty_like();
  std::vector<Lit> map(g.size(), kLitFalse);
  map[0] = kLitFalse;
  for (uint32_t i = 1; i < g.size(); i++) {
    const AigNode& n = g.nodes[i];
    if (n.op == AigOp::Input) {
      map[i] = make_lit(out.add_input(), false);
    } else if (!live[i]) {
      continue;
    } else if (n.op == AigOp::FlopQ) {
      map[i] = make_lit(out.add_flop_q(), false);
    } else {
      Lit a = remap_lit(map, n.in0);
      Lit b = remap_lit(map, n.in1);
      map[i] = make_lit(out.add_and(a, b), false);
    }
  }
  for (const auto& in : g.inputs) out.inputs.push_back({in.name, in.bit, lit_node(map[in.node])});
  for (const auto& o : g.outputs) out.outputs.push_back({o.name, o.bit, remap_lit(map, o.lit)});
  for (const auto& f : g.flops) {
    if (live[f.q]) out.flops.push_back({f.name, f.bit, f.clock, lit_node(map[f.q]), remap_lit(map, f.d)});
  }
  g = std::move(out);
}

void aig_balance(AigGraph& g) {
  auto fo = aig_fanout_counts(g);
  // A non-inverted AND child with single fanout can be absorbed into its parent's tree.
  std::vector<char> inner(g.size(), 0);
  for (uint32_t i = 1; i < g.size(); i++) {
    const AigNode& n = g.nodes[i];
    if (n.op != AigOp::And) continue;
    if (!lit_inv(n.in0)) {
      uint32_t c0 = lit_node(n.in0);
      if (g.nodes[c0].op == AigOp::And && fo[c0] == 1) inner[c0] = 1;
    }
    if (!lit_inv(n.in1)) {
      uint32_t c1 = lit_node(n.in1);
      if (g.nodes[c1].op == AigOp::And && fo[c1] == 1) inner[c1] = 1;
    }
  }

  AigGraph out = g.empty_like();
  out.nodes.reserve(g.size());
  AigBuilder mk(out, true, g.size());
  std::vector<int> lv;
  auto level = [&](Lit l) {
    while (lv.size() < out.size()) {
      const AigNode& n = out.nodes[lv.size()];
      if (n.op != AigOp::And) lv.push_back(0);
      else lv.push_back(1 + std::max(lv[lit_node(n.in0)], lv[lit_node(n.in1)]));
    }
    return lv[lit_node(l)];
  };

  std::vector<Lit> map;
  std::vector<Lit> leaves, stack;
  using Item = std::pair<int, Lit>;
  rebuild_aig(g, out, map, [&](uint32_t i, Lit a, Lit b) -> Lit {
    if (inner[i]) return kLitFalse;  // built as part of its parent
    const AigNode& orig = g.nodes[i];
    bool has_inner = (!lit_inv(orig.in0) && inner[lit_node(orig.in0)]) ||
                     (!lit_inv(orig.in1) && inner[lit_node(orig.in1)]);
    if (!has_inner) return mk.make_and(a, b);

    leaves.clear();
    stack.assign({orig.in1, orig.in0});
    while (!stack.empty()) {
      Lit f = stack.back();
      stack.pop_back();
      if (!lit_inv(f) && inner[lit_node(f)]) {
        const AigNode& cn = g.nodes[lit_node(f)];
        stack.push_back(cn.in1);
        stack.push_back(cn.in0);
      } else {
        leaves.push_back(remap_lit(map, f));
      }
    }
    if (leaves.size() == 2) return mk.make_and(leaves[0], leaves[1]);

    std::priority_queue<Item, std::vector<Item>, std::greater<Item>> pq;
    for (Lit l : leaves) pq.push({level(l), l});
    while (pq.size() > 1) {
      Lit x = pq.top().second;
      pq.pop();
      Lit y = pq.top().second;
      pq.pop();
      Lit z = mk.make_and(x, y);
      pq.push({level(z), z});
    }
    return pq.top().second;
  });
  g = std::move(out);
}

void aig_rewrite(AigGraph& g) {
  AigGraph out = g.empty_like();
  out.nodes.reserve(g.size());
  AigBuilder mk(out, true, g.size());
  std::vector<Lit> map;
  rebuild_aig(g, out, map, [&](uint32_t, Lit a, Lit b) { return rewrite_and(mk, a, b); });
  g = std::move(out);
}

void aig_sweep(AigGraph& g, int max_support) {
  if (max_support < 1) return;
  const size_t n = g.size();
  constexpr int W = 4;
  std::vector<uint64_t> sim(n * W, 0);
  uint64_t seed = 0x5eed;
  for (uint32_t i = 1; i < n; i++) {
    const AigNode& nd = g.nodes[i];
    uint64_t* v = &sim[size_t(i) * W];
    if (is_aig_source(nd.op)) {
      for (int w = 0; w < W; w++) v[w] = splitmix(seed);
    } else {
      const uint64_t* a = &sim[size_t(lit_node(nd.in0)) * W];
      const uint64_t* b = &sim[size_t(lit_node(nd.in1)) * W];
      uint64_t m0 = lit_inv(nd.in0) ? ~0ull : 0ull;
      uint64_t m1 = lit_inv(nd.in1) ? ~0ull : 0ull;
      for (int w = 0; w < W; w++) v[w] = (a[w] ^ m0) & (b[w] ^ m1);
    }
  }

  const int K = max_support;
  std::vector<uint32_t> sup(n * size_t(K), 0);
  std::vector<int8_t> len(n, 0);
  std::vector<uint32_t> tmp;
  for (uint32_t i = 1; i < n; i++) {
    const AigNode& nd = g.nodes[i];
    if (is_aig_source(nd.op)) {
      sup[size_t(i) * K] = i;
      len[i] = 1;
      continue;
    }
    tmp.clear();
    uint32_t n0 = lit_node(nd.in0), n1 = lit_node(nd.in1);
    bool too_big = len[n0] < 0 || len[n1] < 0;
    if (!too_big) {
      tmp.insert(tmp.end(), &sup[size_t(n0) * K], &sup[size_t(n0) * K] + len[n0]);
      tmp.insert(tmp.end(), &sup[size_t(n1) * K], &sup[size_t(n1) * K] + len[n1]);
      std::sort(tmp.begin(), tmp.end());
      tmp.erase(std::unique(tmp.begin(), tmp.end()), tmp.end());
      too_big = (int)tmp.size() > K;
    }
    if (too_big) {
      len[i] = -1;
      continue;
    }
    std::copy(tmp.begin(), tmp.end(), &sup[size_t(i) * K]);
    len[i] = int8_t(tmp.size());
  }

  std::vector<uint32_t> stamp(n, 0), local(n, 0), cone, vars, st;
  std::vector<uint64_t> val;
  uint32_t epoch = 0;

  auto prove = [&](Lit lx, Lit ly) -> bool {
    uint32_t x = lit_node(lx), y = lit_node(ly);
    vars.clear();
    const uint32_t* sx = &sup[size_t(x) * K];
    const uint32_t* sy = &sup[size_t(y) * K];
    std::set_union(sx, sx + len[x], sy, sy + len[y], std::back_inserter(vars));
    if ((int)vars.size() > K) return false;
    size_t words = vars.size() <= 6 ? 1 : size_t(1) << (vars.size() - 6);
    epoch++;
    cone.clear();
    st.assign({x, y});
    while (!st.empty()) {
      uint32_t v = st.back();
      st.pop_back();
      if (v == 0 || stamp[v] == epoch) continue;
      stamp[v] = epoch;
      cone.push_back(v);
      const AigNode& nd = g.nodes[v];
      if (nd.op == AigOp::And) {
        st.push_back(lit_node(nd.in0));
        st.push_back(lit_node(nd.in1));
      }
    }
    std::sort(cone.begin(), cone.end());
    val.assign((cone.size() + 1) * words, 0);
    auto slot = [&](uint32_t v) -> size_t { return v == 0 ? 0 : local[v]; };
    for (size_t k = 0; k < cone.size(); k++) local[cone[k]] = uint32_t(k + 1);
    for (size_t k = 0; k < cone.size(); k++) {
      uint32_t v = cone[k];
      const AigNode& nd = g.nodes[v];
      uint64_t* out = &val[(k + 1) * words];
      if (is_aig_source(nd.op)) {
        int var = int(std::lower_bound(vars.begin(), vars.end(), v) - vars.begin());
        for (size_t w = 0; w < words; w++) out[w] = var_word(var, w);
        continue;
      }
      const uint64_t* a = &val[slot(lit_node(nd.in0)) * words];
      const uint64_t* b = &val[slot(lit_node(nd.in1)) * words];
      uint64_t m0 = lit_inv(nd.in0) ? ~0ull : 0ull;
      uint64_t m1 = lit_inv(nd.in1) ? ~0ull : 0ull;
      for (size_t w = 0; w < words; w++) out[w] = (a[w] ^ m0) & (b[w] ^ m1);
    }
    const uint64_t* ax = &val[slot(x) * words];
    const uint64_t* ay = &val[slot(y) * words];
    uint64_t inv_diff = (lit_inv(lx) != lit_inv(ly)) ? ~0ull : 0ull;
    for (size_t w = 0; w < words; w++) {
      if ((ax[w] ^ ay[w]) != inv_diff) return false;
    }
    return true;
  };

  size_t cap = 64;
  while (cap < n * 2) cap <<= 1;
  std::vector<uint64_t> keys(cap, 0);
  std::vector<uint32_t> reps(cap, kNoAigNode);
  auto find_slot = [&](uint64_t h) -> uint32_t& {
    size_t s = h & (cap - 1);
    while (reps[s] != kNoAigNode && keys[s] != h) s = (s + 1) & (cap - 1);
    keys[s] = h;
    return reps[s];
  };

  std::vector<Lit> repl(n, kNoAigNode);
  for (uint32_t i = 1; i < n; i++) {
    const AigNode& nd = g.nodes[i];
    if (len[i] < 0) continue;
    const uint64_t* v = &sim[size_t(i) * W];
    bool zero = true, ones = true;
    for (int w = 0; w < W; w++) {
      zero &= (v[w] == 0);
      ones &= (v[w] == ~0ull);
    }
    if (!is_aig_source(nd.op)) {
      if (zero && prove(make_lit(i, false), kLitFalse)) {
        repl[i] = kLitFalse;
        continue;
      }
      if (ones && prove(make_lit(i, false), kLitTrue)) {
        repl[i] = kLitTrue;
        continue;
      }
    }

    uint64_t h_pos = fnv_hash(v, W, false);
    uint32_t& rep_pos = find_slot(h_pos);
    if (rep_pos != kNoAigNode) {
      if (!is_aig_source(nd.op) && std::equal(v, v + W, &sim[size_t(rep_pos) * W]) &&
          prove(make_lit(i, false), make_lit(rep_pos, false))) {
        repl[i] = make_lit(rep_pos, false);
      }
      continue;
    }

    // Check complement signature before inserting as a new representative.
    uint64_t h_neg = fnv_hash(v, W, true);
    size_t s_neg = h_neg & (cap - 1);
    while (reps[s_neg] != kNoAigNode && keys[s_neg] != h_neg) s_neg = (s_neg + 1) & (cap - 1);
    if (reps[s_neg] != kNoAigNode) {
      uint32_t rep_neg = reps[s_neg];
      bool match_neg = true;
      const uint64_t* rv = &sim[size_t(rep_neg) * W];
      for (int w = 0; w < W; w++) match_neg &= (v[w] == ~rv[w]);
      if (!is_aig_source(nd.op) && match_neg && prove(make_lit(i, false), make_lit(rep_neg, true))) {
        repl[i] = make_lit(rep_neg, true);
      }
      continue;
    }

    rep_pos = i;
  }

  AigGraph out = g.empty_like();
  out.nodes.reserve(g.size());
  AigBuilder mk(out, true, g.size());
  std::vector<Lit> map;
  rebuild_aig(g, out, map, [&](uint32_t i, Lit a, Lit b) {
    if (repl[i] != kNoAigNode) return remap_lit(map, repl[i]);
    return mk.make_and(a, b);
  });
  g = std::move(out);
}

void optimize_aig(AigGraph& g, const AigOptOptions& opts, std::vector<AigPassLog>* log) {
  std::vector<AigPassLog> local;
  auto count_ands = [&]() -> long {
    long c = 0;
    for (const AigNode& n : g.nodes) c += (n.op == AigOp::And);
    return c;
  };
  auto merge_log = [&](const char* name, long removed, double ms) {
    auto it = std::find_if(local.begin(), local.end(), [&](const AigPassLog& p) { return p.name == name; });
    if (it == local.end()) local.push_back({name, removed, ms, 1});
    else {
      it->ands_removed += removed;
      it->ms += ms;
      it->runs++;
    }
  };
  auto run = [&](const char* name, auto&& fn) {
    auto t0 = std::chrono::steady_clock::now();
    long before = count_ands();
    fn();
    if (opts.verify_each) verify_aig(g);
    double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    merge_log(name, before - count_ands(), ms);
  };

  for (int it = 0; it < opts.max_iters; it++) {
    AigStats before = measure_aig(g);
    run("aig_strash", [&] { aig_strash(g); });
    if (opts.rewrite) run("aig_rewrite", [&] { aig_rewrite(g); });
    run("aig_dce", [&] { aig_dce(g); });
    if (opts.balance) run("aig_balance", [&] { aig_balance(g); });
    if (opts.sweep) run("aig_sweep", [&] { aig_sweep(g, opts.sweep_support); });
    run("aig_dce", [&] { aig_dce(g); });
    AigStats after = measure_aig(g);
    if (after.ands >= before.ands && after.depth >= before.depth) break;
  }

  if (log) {
    for (const auto& p : local) {
      auto it = std::find_if(log->begin(), log->end(), [&](const AigPassLog& q) { return q.name == p.name; });
      if (it == log->end()) log->push_back(p);
      else {
        it->ands_removed += p.ands_removed;
        it->ms += p.ms;
        it->runs += p.runs;
      }
    }
  }
}

}  // namespace aig
}  // namespace lf
