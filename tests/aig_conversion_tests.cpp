#include "aig/aig_converter.h"
#include "aig/aig_ir.h"
#include "aig/aig_stats.h"
#include "check.h"
#include "sim.h"

using namespace lf;
using namespace lf::aig;

TEST(convert_combinational_roundtrip) {
  Graph g = build(R"(
    module comb(input logic [3:0] a, b, input logic sel, output logic [4:0] sum, output logic y);
      assign sum = a + b;
      assign y = sel ? (a[0] ^ b[0]) : (a[1] | ~b[1]);
    endmodule
  )");
  AigGraph aig = to_aig(g);
  verify_aig(aig);

  auto eq1 = check_aig_vs_graph(g, aig);
  CHECK(eq1.equal);

  Graph back = from_aig(aig);
  verify(back);
  auto eq2 = check_equivalence(g, back);
  CHECK(eq2.equal);
}

TEST(convert_sequential_flops) {
  Graph g = build(R"(
    module seq(input logic clk, rst, en, input logic [3:0] d, output logic [3:0] q);
      always_ff @(posedge clk)
        if (rst) q <= 4'd0;
        else if (en) q <= d + 4'd1;
    endmodule
  )");
  AigGraph aig = to_aig(g);
  verify_aig(aig);
  CHECK_EQ(aig.flops.size(), 4u);

  auto eq = check_aig_vs_graph(g, aig);
  CHECK(eq.equal);

  Graph back = from_aig(aig);
  verify(back);
  auto eq_back = check_equivalence(g, back);
  CHECK(eq_back.equal);
}

TEST(aig_stats_measurement) {
  Graph g = build(R"(
    module m(input logic a, b, c, output logic y);
      assign y = ~(a & b) | c;
    endmodule
  )");
  AigGraph aig = to_aig(g);
  AigStats st = measure_aig(aig);
  CHECK_EQ(st.inputs, 3u);
  CHECK_EQ(st.outputs, 1u);
  CHECK(st.ands >= 2u);
  CHECK(st.depth >= 2);
}

int main() { return run_all(); }
