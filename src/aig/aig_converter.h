#pragma once

#include "aig/aig_ir.h"
#include "ir.h"

namespace lf {
namespace aig {

// Adapter: converts an existing SynthX Gate Graph (lf::Graph) into an AigGraph.
AigGraph to_aig(const Graph& g, bool strash = true);

// Adapter: converts an AigGraph back into an lf::Graph (for Verilog export or
// interoperability with existing SynthX utilities).
Graph from_aig(const AigGraph& aig);

}  // namespace aig
}  // namespace lf
