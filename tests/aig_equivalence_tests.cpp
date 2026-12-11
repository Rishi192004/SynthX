#include <algorithm>
#include <dirent.h>
#include <random>
#include <sstream>

#include "aig/aig_converter.h"
#include "aig/aig_ir.h"
#include "aig/aig_optimizer.h"
#include "check.h"

using namespace lf;
using namespace lf::aig;

static std::string designs_dir;

namespace {

struct Fuzz {
  std::mt19937 rng;
  explicit Fuzz(unsigned seed) : rng(seed) {}
  int pick(int n) { return int(rng() % unsigned(n)); }

  std::string leaf() {
    switch (pick(6)) {
      case 0: return "a";
      case 1: return "b";
      case 2: return "a[" + std::to_string(pick(4)) + "]";
      case 3: return "b[" + std::to_string(pick(2) + 2) + ":" + std::to_string(pick(2)) + "]";
      case 4: return "c";
      default: return std::to_string(pick(4) + 1) + "'d" + std::to_string(pick(8));
    }
  }

  std::string expr(int depth) {
    if (depth == 0 || pick(4) == 0) return pick(5) == 0 ? "s" : leaf();
    static const char* bin[] = {"&", "|", "^", "~^", "+", "-", "*", "==", "!=", "<", ">", "<=", ">=", "&&", "||"};
    static const char* un[] = {"~", "-", "&", "|", "^", "!"};
    switch (pick(6)) {
      case 0: return std::string(un[pick(6)]) + "(" + expr(depth - 1) + ")";
      case 1: return "(" + expr(depth - 1) + " ? " + expr(depth - 1) + " : " + expr(depth - 1) + ")";
      case 2: return "{" + expr(depth - 1) + ", " + leaf() + "}";
      case 3: return "(" + expr(depth - 1) + (pick(2) ? " << " : " >> ") + std::to_string(pick(3)) + ")";
      default: return "(" + expr(depth - 1) + " " + bin[pick(15)] + " " + expr(depth - 1) + ")";
    }
  }

  std::string module() {
    std::ostringstream os;
    os << "module fuzz(input logic clk, input logic [3:0] a, input logic [3:0] b, input logic [1:0] c,\n"
          "            input logic s, output logic [3:0] y0, output logic [3:0] y1, output logic y2);\n"
          "  logic [2:0] r;\n  logic [3:0] dead;\n";
    os << "  assign y0 = " << expr(4) << ";\n";
    os << "  assign dead = " << expr(3) << ";\n";
    os << "  always_comb begin\n    y1 = " << expr(3) << ";\n";
    os << "    if (" << expr(2) << ") y1 = " << expr(3) << ";\n  end\n";
    os << "  always_ff @(posedge clk)\n    if (" << expr(2) << ") r <= " << expr(3) << ";\n    else r <= r + 3'd1;\n";
    os << "  assign y2 = ^r ^ " << (pick(2) ? "(" + expr(2) + " != 4'd0)" : "s") << ";\n";
    os << "endmodule\n";
    return os.str();
  }
};

}  // namespace

TEST(designs_aig_equivalence) {
  if (designs_dir.empty()) return;
  std::vector<std::string> files;
  if (DIR* d = opendir(designs_dir.c_str())) {
    while (dirent* e = readdir(d)) {
      std::string n = e->d_name;
      if (n.size() > 3 && n.substr(n.size() - 3) == ".sv") files.push_back(designs_dir + "/" + n);
    }
    closedir(d);
  }
  std::sort(files.begin(), files.end());
  CHECK(!files.empty());

  AigOptOptions opts;
  opts.verify_each = true;
  for (const auto& f : files) {
    auto mods = parse_file(f);
    Graph elab = elaborate(mods.back());
    AigGraph aig = to_aig(elab);
    verify_aig(aig);
    optimize_aig(aig, opts);
    verify_aig(aig);
    auto eq = check_aig_vs_graph(elab, aig);
    if (!eq.equal) {
      std::fprintf(stderr, "AIG mismatch on %s: %s\n", f.c_str(), eq.detail.c_str());
      g_failures++;
    }
  }
}

TEST(fuzz_aig_equivalence) {
  AigOptOptions opts;
  opts.verify_each = true;
  for (unsigned seed = 1; seed <= 100; seed++) {
    Fuzz fz(seed);
    Graph elab = build(fz.module());
    AigGraph aig = to_aig(elab);
    optimize_aig(aig, opts);
    verify_aig(aig);
    auto eq = check_aig_vs_graph(elab, aig);
    if (!eq.equal) {
      std::fprintf(stderr, "AIG fuzz seed %u mismatch: %s\n", seed, eq.detail.c_str());
      g_failures++;
      break;
    }
  }
}

int main(int argc, char** argv) {
  if (argc > 1) designs_dir = argv[1];
  return run_all();
}
