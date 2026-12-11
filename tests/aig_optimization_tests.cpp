#include "aig/aig_converter.h"
#include "aig/aig_ir.h"
#include "aig/aig_optimizer.h"
#include "aig/aig_stats.h"
#include "check.h"

using namespace lf;
using namespace lf::aig;

TEST(aig_dce_removes_dead_logic_and_flops) {
  Graph g = build(R"(
    module m(input logic clk, a, b, output logic y);
      logic dead_w;
      logic dead_r;
      assign dead_w = a & b;
      always_ff @(posedge clk) dead_r <= a ^ b;
      assign y = a & b;
    endmodule
  )");
  AigGraph aig = to_aig(g, false);
  AigStats before = measure_aig(aig);
  CHECK_EQ(before.flops, 1u);

  aig_dce(aig);
  verify_aig(aig);
  AigStats after = measure_aig(aig);
  CHECK_EQ(after.flops, 0u);
  CHECK_EQ(after.ands, 1u);
  CHECK(check_aig_vs_graph(g, aig).equal);
}

TEST(aig_balance_reduces_depth) {
  Graph g = build(R"(
    module chain(input logic [7:0] x, output logic y);
      assign y = &x;
    endmodule
  )");
  AigGraph aig = to_aig(g);
  AigStats before = measure_aig(aig);
  CHECK_EQ(before.depth, 7);

  aig_balance(aig);
  verify_aig(aig);
  AigStats after = measure_aig(aig);
  CHECK_EQ(after.ands, before.ands);
  CHECK_EQ(after.depth, 3);
  CHECK(check_aig_vs_graph(g, aig).equal);
}

TEST(aig_rewrite_simplifies_two_level_patterns) {
  Graph g = build(R"(
    module rw(input logic a, b, output logic y1, y2, y3);
      assign y1 = a & (a & b);
      assign y2 = a & ~(a & b);
      assign y3 = ~(a & b) & ~(a & ~b);
    endmodule
  )");
  AigGraph aig = to_aig(g);
  AigStats before = measure_aig(aig);
  aig_rewrite(aig);
  aig_dce(aig);
  verify_aig(aig);
  AigStats after = measure_aig(aig);
  CHECK(after.ands < before.ands);
  CHECK(check_aig_vs_graph(g, aig).equal);
}

TEST(aig_sweep_merges_equivalent_and_complement_cones) {
  Graph g = build(R"(
    module sw(input logic a, b, c, output logic y1, y2);
      // y1 = (a & b) | (a & ~b) == a
      // y2 = ~((a | c) & (a | ~c)) == ~a
      assign y1 = (a & b) | (a & ~b);
      assign y2 = ~((a | c) & (a | ~c));
    endmodule
  )");
  AigGraph aig = to_aig(g);
  AigStats before = measure_aig(aig);
  CHECK(before.ands >= 4u);

  aig_sweep(aig, 10);
  aig_dce(aig);
  verify_aig(aig);
  AigStats after = measure_aig(aig);
  CHECK_EQ(after.ands, 0u);
  CHECK(check_aig_vs_graph(g, aig).equal);
}

TEST(aig_full_pipeline_qor) {
  Graph g = build(R"(
    module tiny_like(input logic [3:0] a, b, input logic sel, output logic [3:0] y);
      logic [3:0] t1, t2;
      assign t1 = (a & 4'b0000) | (a & b);
      assign t2 = (a & b);
      assign y = sel ? t1 : t2;
    endmodule
  )");
  AigGraph aig = to_aig(g, false);
  AigStats before = measure_aig(aig);
  optimize_aig(aig);
  verify_aig(aig);
  AigStats after = measure_aig(aig);
  CHECK(after.ands < before.ands);
  CHECK(check_aig_vs_graph(g, aig).equal);
}

int main() { return run_all(); }
