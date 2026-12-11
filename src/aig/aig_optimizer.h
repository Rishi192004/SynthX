#pragma once

#include <string>
#include <vector>

#include "aig/aig_ir.h"

namespace lf {
namespace aig {

void aig_strash(AigGraph& g);
void aig_dce(AigGraph& g);
void aig_balance(AigGraph& g);
void aig_rewrite(AigGraph& g);
void aig_sweep(AigGraph& g, int max_support = 10);

struct AigOptOptions {
  bool balance = true;
  bool rewrite = true;
  bool sweep = true;
  int sweep_support = 10;
  int max_iters = 4;
  bool verify_each = false;
};

struct AigPassLog {
  std::string name;
  long ands_removed = 0;
  double ms = 0;
  int runs = 0;
};

void optimize_aig(AigGraph& g, const AigOptOptions& opts = {}, std::vector<AigPassLog>* log = nullptr);

}  // namespace aig
}  // namespace lf
