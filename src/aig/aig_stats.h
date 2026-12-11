#pragma once

#include <cstddef>
#include <string>
#include <vector>

#include "aig/aig_ir.h"

namespace lf {
namespace aig {

struct AigStats {
  size_t ands = 0;
  size_t inverters = 0;
  size_t inputs = 0;
  size_t outputs = 0;
  size_t flops = 0;
  int depth = 0;
};

std::vector<int> aig_levels(const AigGraph& g);
AigStats measure_aig(const AigGraph& g);
std::string format_aig_stats(const std::string& module, const AigStats& before, const AigStats& after);

}  // namespace aig
}  // namespace lf
