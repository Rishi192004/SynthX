#include "aig/aig_builder.h"
#include "aig/aig_ir.h"
#include "check.h"

using namespace lf::aig;

TEST(lit_encoding) {
  Lit f = kLitFalse;
  Lit t = kLitTrue;
  CHECK_EQ(lit_node(f), 0u);
  CHECK_EQ(lit_node(t), 0u);
  CHECK(!lit_inv(f));
  CHECK(lit_inv(t));
  CHECK_EQ(lit_not(f), t);
  CHECK_EQ(lit_not(t), f);

  Lit n5 = make_lit(5, false);
  Lit n5_inv = make_lit(5, true);
  CHECK_EQ(lit_node(n5), 5u);
  CHECK_EQ(lit_node(n5_inv), 5u);
  CHECK(!lit_inv(n5));
  CHECK(lit_inv(n5_inv));
  CHECK_EQ(lit_not(n5), n5_inv);
  CHECK_EQ(lit_not(n5_inv), n5);
}

TEST(builder_folding_and_identities) {
  AigGraph g;
  g.module = "fold";
  uint32_t a_id = g.add_input();
  uint32_t b_id = g.add_input();
  g.inputs.push_back({"a", 0, a_id});
  g.inputs.push_back({"b", 0, b_id});
  Lit a = make_lit(a_id, false);
  Lit b = make_lit(b_id, false);

  AigBuilder mk(g, true, 16);
  CHECK_EQ(mk.make_and(a, kLitFalse), kLitFalse);
  CHECK_EQ(mk.make_and(kLitFalse, b), kLitFalse);
  CHECK_EQ(mk.make_and(a, kLitTrue), a);
  CHECK_EQ(mk.make_and(kLitTrue, b), b);
  CHECK_EQ(mk.make_and(a, a), a);
  CHECK_EQ(mk.make_and(a, lit_not(a)), kLitFalse);
  CHECK_EQ(mk.make_and(lit_not(a), a), kLitFalse);

  // No AND nodes should have been created by any of the above.
  CHECK_EQ(g.size(), 3u);
}

TEST(builder_strash_and_commutativity) {
  AigGraph g;
  g.module = "strash";
  Lit a = make_lit(g.add_input(), false);
  Lit b = make_lit(g.add_input(), false);
  g.inputs.push_back({"a", 0, lit_node(a)});
  g.inputs.push_back({"b", 0, lit_node(b)});

  AigBuilder mk(g, true, 16);
  Lit ab = mk.make_and(a, b);
  Lit ba = mk.make_and(b, a);
  CHECK_EQ(ab, ba);
  CHECK_EQ(g.size(), 4u);  // Const0, a, b, and(a,b)

  Lit o1 = mk.make_or(a, b);
  Lit o2 = mk.make_or(b, a);
  CHECK_EQ(o1, o2);
  CHECK(lit_inv(o1));  // OR is ~(~a & ~b)
  verify_aig(g);
}

TEST(builder_xor_and_mux_semantics) {
  AigGraph g;
  g.module = "ops";
  Lit s = make_lit(g.add_input(), false);
  Lit a = make_lit(g.add_input(), false);
  Lit b = make_lit(g.add_input(), false);
  g.inputs.push_back({"s", 0, lit_node(s)});
  g.inputs.push_back({"a", 0, lit_node(a)});
  g.inputs.push_back({"b", 0, lit_node(b)});

  AigBuilder mk(g, true, 32);
  Lit x = mk.make_xor(a, b);
  Lit m = mk.make_mux(s, a, b);
  g.outputs.push_back({"x", 0, x});
  g.outputs.push_back({"m", 0, m});
  verify_aig(g);

  // Exhaustive 8-pattern check via simulate_aig
  std::vector<uint64_t> src = {
      0xAAAAAAAAAAAAAAAAull,  // s: bit 0
      0xCCCCCCCCCCCCCCCCull,  // a: bit 1
      0xF0F0F0F0F0F0F0F0ull,  // b: bit 2
  };
  auto sim = simulate_aig(g, src, 1);
  uint64_t sv = src[0], av = src[1], bv = src[2];
  uint64_t x_got = lit_inv(x) ? ~sim[lit_node(x)] : sim[lit_node(x)];
  uint64_t m_got = lit_inv(m) ? ~sim[lit_node(m)] : sim[lit_node(m)];
  CHECK_EQ(x_got, av ^ bv);
  CHECK_EQ(m_got, (sv & av) | (~sv & bv));
}

int main() { return run_all(); }
