# SynthX (`lfc`) — Project Mastery & Interview Guide

## 1. Simple ASCII Block Diagram

```text
  [.sv / .v Files] & [CLI Flags]
                 │
                 ▼
      ┌─────────────────────┐
      │   CLI Driver (main) │  (src/main.cpp)
      └──────────┬──────────┘
                 │ raw text
                 ▼
      ┌─────────────────────┐
      │   Lexer & Parser    │  (src/parser.cpp -> src/ast.h)
      └──────────┬──────────┘
                 │ AST (Module, Expr, Stmt)
                 ▼
      ┌─────────────────────┐
      │     Elaborator      │  (src/elaborate.cpp)
      └──────────┬──────────┘
                 │ Gate Graph IR (elab)  [src/ir.h, src/ir.cpp]
                 │
        ┌────────┴────────────────────────┬──────────────────────────────┐
        │ (default path)                  │                              │ (--aig experimental path)
        ▼                                 │                              ▼
┌───────────────────────┐                 │                    ┌──────────────────────┐
│  Region Partitioner   │ (src/flow.cpp)  │                    │ AIG Adapter (to_aig) │ (src/aig/aig_converter.cpp)
│  (Union-Find + Sort)  │                 │                    └──────────┬───────────┘
└──────────┬────────────┘                 │                               │ AigGraph IR (src/aig/aig_ir.h)
           │ live regions (biggest first) │                               ▼
           ▼                              │                    ┌──────────────────────┐
┌────────────────────────────────────┐    │                    │   AIG Optimizer      │ (src/aig/aig_optimizer.cpp)
│    Work-Stealing Thread Pool       │    │                    │ aig_strash ->        │
│  [Worker 0 Deque] [Worker 1 Deque] │    │ (src/pool.h)       │ aig_rewrite ->       │
│  (pop front, steal back via mutex) │    │                    │ aig_dce ->           │
└──────────┬─────────────────────────┘    │                    │ aig_balance ->       │
           │ per-region sub-graphs        │                    │ aig_sweep            │
           ▼                              │                    └──────────┬───────────┘
┌────────────────────────────────────┐    │                               │ optimized AigGraph
│     Optimization Pass Pipeline     │    │ (src/passes.cpp,              ├──────────────────────┐
│  constprop -> simplify -> strash   │    │  src/builder.h)               ▼                      ▼
│  -> dce -> balance -> sweep        │    │                    ┌──────────────────┐   ┌────────────────────┐
└──────────┬─────────────────────────┘    │                    │    AIG Stats     │   │ AIG Adapter        │
           │ RegionResult[]               │                    │ (aig_stats.cpp)  │   │ (from_aig)         │
           ▼                              │                    └──────────────────┘   │ & check_aig_vs_    │
┌────────────────────────────────────┐    │                                           │   graph (aig_ir)   │
│  Deterministic Merge & Global DCE  │    │ (src/flow.cpp)                            └──────────┬─────────┘
│  (region-order StrashTable + dce)  │    │                                                      │
└──────────┬─────────────────────────┘    │                                                      │
           │ Gate Graph IR (opt)          │                                                      │
           ├──────────────────────────────┘                                                      │
           │                                                                                     │
           ▼                                                                                     ▼
┌─────────────────────┐      ┌──────────────────────────┐                             [out.v / g.dot /
│   Netlist Writers   │      │ Bit-Parallel Equivalence │                              AIG Stats / Verify]
│ (Verilog / DOT /    │      │   Checker & Simulator    │
│  JSON Stats)        │      │ (<=16 vars: exhaustive,  │
│ (src/writer.cpp,    │      │  >16 vars: 16k random)   │
│  src/main.cpp)      │      │ (src/sim.cpp)            │
└──────────┬──────────┘      └────────────┬─────────────┘
           │                              │
           ▼                              ▼
  [out.v / g.dot / stats.json]     [Pass / Mismatch Exit]
```

---

## 2. Plain-English Component Guide

1. **CLI Driver** ([`src/main.cpp`](src/main.cpp))
   It takes command-line flags and `.sv` file paths, configures glibc `mallopt` thresholds to avoid kernel lock contention, and orchestrates every stage with wall-clock timers. It outputs the final Verilog netlist, Graphviz `.dot` graph, QoR stats, JSON report, and verification exit code.

2. **Lexer & Parser** ([`src/parser.cpp`](src/parser.cpp), [`src/ast.h`](src/ast.h))
   Raw SystemVerilog/Verilog source text goes in, gets tokenized into identifiers, numbers, and symbols, and is parsed via recursive descent and precedence climbing. Out comes a `std::vector<Module>` Abstract Syntax Tree (AST) representing ports, parameters, `assign` statements, and `always_comb`/`always_ff` blocks.

3. **Elaborator** ([`src/elaborate.cpp`](src/elaborate.cpp), [`src/elaborate.h`](src/elaborate.h))
   The `Module` AST goes in, and every multi-bit expression (`+`, `-`, `*`, `<`, `if/else`, `case`) is bit-blasted into 1-bit gates while checking for combinational loops and latches. Out comes a flat, topologically sorted gate-level `Graph` IR ([`src/ir.h`](src/ir.h), [`src/ir.cpp`](src/ir.cpp)).

4. **Region Partitioner** ([`src/flow.cpp`](src/flow.cpp))
   The elaborated `Graph` goes in, and Union-Find groups gates that share gate-to-gate edges into independent `Region` cones (ignoring shared primary inputs/flop Qs), dropping dead regions with no readers. Out comes a list of live regions sorted largest-first so long tasks start immediately.

5. **Work-Stealing Thread Pool** ([`src/pool.h`](src/pool.h))
   The sorted list of live region indices and a worker lambda go in, and tasks are dealt round-robin into per-worker `std::mutex`-protected `std::deque`s. Workers pop from the front of their own deque and steal from the back of others' until all deques are empty, returning when every region is optimized.

6. **Optimization Pass Pipeline & Node Factory** ([`src/passes.cpp`](src/passes.cpp), [`src/passes.h`](src/passes.h), [`src/builder.h`](src/builder.h))
   A `Graph` (either a copied region sub-graph or the whole graph) goes in, and `optimize()` runs up to 4 fixpoint iterations of `const_prop`, `simplify`, `strash`, `dce`, `balance`, and `sweep`, using `Builder` and its open-addressing `StrashTable` to rebuild the graph in one forward sweep per pass. Out comes a smaller, shallower `Graph` with identical Boolean behavior.

7. **Deterministic Merge & Global DCE** ([`src/flow.cpp`](src/flow.cpp))
   The array of `RegionResult`s goes in and is stitched back into a single `Graph` in deterministic region-ID order using a `Builder` hash-consing table (`hb`) to merge identical logic across regions, followed by a global `dce()`. Out comes the final optimized `Graph` that is byte-identical regardless of thread count (`-j`).

8. **Bit-Parallel Equivalence Checker & Simulator** ([`src/sim.cpp`](src/sim.cpp), [`src/sim.h`](src/sim.h))
   Two `Graph`s (`elab` and `opt`) go in, and `check_equivalence()` packs 64 input patterns per `uint64_t` word to simulate both graphs across all outputs and flop D-pins (exhaustive up to 16 free inputs, 16,384 random patterns above that). Out comes an `EquivResult` proving equivalence or pinpointing the exact mismatching bit and input pattern.

9. **Netlist Writers** ([`src/writer.cpp`](src/writer.cpp), [`src/writer.h`](src/writer.h))
   The optimized `Graph` goes in, and `write_verilog()` or `write_dot()` walks the topological node vector using a flat `Names` lookup table indexed by node ID. Out comes a structural Verilog netlist (that `lfc` can parse back in) or a Graphviz `.dot` diagram.

10. **AIG IR & Equivalence Checker** ([`src/aig/aig_ir.h`](src/aig/aig_ir.h), [`src/aig/aig_ir.cpp`](src/aig/aig_ir.cpp))
    Inputs, flop Qs, and 2-input AND nodes go into `AigGraph` using bit-packed `Lit` edges where bit 0 is a free complement flag. Out come structural checks (`verify_aig`), human-readable dumps (`dump_aig`), and 64-way bit-parallel equivalence proofs (`check_aig_vs_graph`, `check_aig_equivalence`).

11. **AIG Builder & Strashing** ([`src/aig/aig_builder.h`](src/aig/aig_builder.h), [`src/aig/aig_builder.cpp`](src/aig/aig_builder.cpp))
    Candidate `Lit` operands go into `AigBuilder`, which folds constants/complements (`a & ~a = 0`), canonicalizes input order, and looks up `(in0, in1)` in an open-addressing `AigStrashTable`. Out comes a deduplicated `Lit`, or De Morgan-expanded `OR`, `XOR`, and `MUX` sub-graphs built strictly from ANDs and inverted edges.

12. **AIG Converter (Adapter)** ([`src/aig/aig_converter.h`](src/aig/aig_converter.h), [`src/aig/aig_converter.cpp`](src/aig/aig_converter.cpp))
    `to_aig()` takes the existing `lf::Graph` and translates every `Not`/`And`/`Or`/`Xor`/`Mux` gate in topological order into an `AigGraph`. `from_aig()` adapts an `AigGraph` back into an `lf::Graph` (materializing `Op::Not` only where needed) so existing Verilog and DOT writers work unchanged.

13. **AIG Optimizer** ([`src/aig/aig_optimizer.h`](src/aig/aig_optimizer.h), [`src/aig/aig_optimizer.cpp`](src/aig/aig_optimizer.cpp))
    An `AigGraph` goes into `optimize_aig()`, which runs up to 4 fixpoint loops of `aig_strash`, `aig_rewrite` (2-level algebraic + consensus), `aig_dce`, `aig_balance`, and complement-aware `aig_sweep`. Out comes a smaller, shallower `AigGraph` with identical Boolean behavior.

14. **AIG Statistics** ([`src/aig/aig_stats.h`](src/aig/aig_stats.h), [`src/aig/aig_stats.cpp`](src/aig/aig_stats.cpp))
    An `AigGraph` goes into `measure_aig()` and `aig_levels()`, which count AND nodes, inverted edges, flops, and critical-path AND depth. Out comes an `AigStats` summary formatted by `format_aig_stats()` for `--stats`.

---

## 3. Step-by-Step Execution Script (The "Life of a Request")

Suppose a user runs:
`./lfc examples/tiny.sv -j 4 --verify --stats -o tiny_opt.v`

1. **Startup & CLI Parsing (`main` -> `parse_args` in `src/main.cpp`)**:
   On Linux/glibc, `mallopt()` sets `M_TRIM_THRESHOLD` and `M_MMAP_THRESHOLD` to 1 GB and `M_TOP_PAD` to 64 MB so worker threads don't contend on the kernel `mmap` lock. `parse_args()` populates `Args` (`files = {"examples/tiny.sv"}`, `threads = 4`, `verify = true`, `stats = true`, `out = "tiny_opt.v"`).

2. **Parsing (`parse_file` -> `Lexer::run` -> `Parser::run` in `src/parser.cpp`)**:
   `parse_file()` reads the file into a string. `Lexer::run()` produces a flat `std::vector<Tok>`, and `Parser::run()` builds `mods` (`std::vector<Module>`). `case` statements are lowered into nested `Stmt::If` chains during parsing.

3. **Elaboration (`elaborate` -> `Elab::run` in `src/elaborate.cpp`)**:
   `Elab::run()` evaluates parameters (`const_eval`), registers ports (`declare`), maps every bit of every net to its single driver (`drive`), and lazily evaluates outputs (`read` -> `eval_assign` / `eval_block`), creating `Op::FlopQ` nodes for registers and bit-blasting arithmetic into `Graph elab`.
   - *State change*: `elab.nodes` now holds all constants (`0`, `1`), `Input`/`FlopQ` sources, and naive combinational gates in topological order.
   - `verify(elab)` (`src/ir.cpp`) asserts structural invariants, and `measure(elab)` records baseline `Qor before`.

4. **Partitioning (`optimize_design` -> `partition` in `src/flow.cpp`)**:
   `partition(elab, pos)` runs Union-Find over gate-to-gate edges, filling `pos[i]` (each gate's local index within its region) and `regions`. Regions with empty `roots` (nothing reads them) are counted as dead and skipped. Live region indices are sorted largest-first (`std::stable_sort`).

5. **Parallel Region Optimization (`StealPool::run` -> `optimize_region` -> `optimize` in `src/pool.h`, `src/flow.cpp`, `src/passes.cpp`)**:
   `StealPool(4)` deals live region IDs round-robin to 4 deques and spawns 3 threads (the calling thread acts as worker `0`). Each worker calls `optimize_region()`, which copies a region's gates into a standalone `Graph s` using `pos[]` (avoiding a global scratch array), then calls `optimize(s, po, &res.log)`.
   - Inside `optimize()`, up to 4 loops run: `const_prop` -> `simplify` -> `strash` -> `dce` -> `balance` -> `sweep` -> `strash` -> `dce`, stopping early when `after.area >= before.area && after.depth >= before.depth`.
   - *State change*: Each pass rebuilds `s` in a fresh `Graph` and moves it into `s`. Workers store finished `RegionResult`s into pre-sized `results[r]`.

6. **Deterministic Merge & Cleanup (`optimize_design` -> `dce` in `src/flow.cpp`)**:
   Back on the main thread, `optimize_design()` creates `Graph out = elab.empty_like()` and a `Builder hb(out, false, false, true, elab.size())`. It iterates `r = 0 .. regions.size()-1` in **region order** (not finish order), remapping inputs via `src_map` and pushing gates through `hb.make()` to hash-cons identical logic across regions. Finally, `dce(out)` removes any flops whose readers were globally optimized away.
   - `verify(opt)` and `measure(opt)` run.

7. **Equivalence Check & Output (`check_equivalence` in `src/sim.cpp`, `write_verilog` in `src/writer.cpp`)**:
   `check_equivalence(elab, opt)` maps matching input ports and flop Qs, simulates 64 patterns per `uint64_t` (`simulate()`), and compares all output ports and flop D-pins. Finally, `write_verilog(opt)` formats the netlist into `tiny_opt.v`, `main()` prints `--stats` and `verify: equivalent`, and exits `0`.

### Experimental `--aig` Execution Path
If the user passes `--aig` (e.g. `./lfc examples/tiny.sv --aig --stats --verify -o tiny_aig.v`):
1. After `elaborate(*top)` produces `elab`, `main()` branches into `if (args.aig)` instead of `optimize_design()`.
2. `aig::to_aig(elab)` converts `elab` into an `AigGraph` (`aig_g`), `aig::verify_aig(aig_g)` checks invariants, and `aig::measure_aig(aig_g)` captures `aig_before`.
3. `aig::optimize_aig(aig_g)` runs the fixpoint loop: `aig_strash` -> `aig_rewrite` -> `aig_dce` -> `aig_balance` -> `aig_sweep` -> `aig_dce`.
4. `aig::check_aig_vs_graph(elab, aig_g)` verifies equivalence against the elaborated `Graph`, and `write_verilog(aig::from_aig(aig_g))` adapts the optimized AIG back to `lf::Graph` to emit `tiny_aig.v`.

---

## 4. Data Structures, Algorithms & Concurrency

1. **Topologically Sorted Flat `Graph` + Open-Addressing `StrashTable`** ([`src/ir.h`](src/ir.h), [`src/builder.h`](src/builder.h))
   - **What it is**: `Graph::nodes` is a flat `std::vector<Node>` where `nodes[0] = Const0`, `nodes[1] = Const1`, and every node's fanin IDs are strictly `< node_id`. `StrashTable` is a flat `std::vector<uint32_t> slots_` using linear probing and reading `(op, in[0], in[1], in[2])` back from `g.nodes[id]`.
   - **Why chosen over alternatives**: Compared to pointer-based AST/graph nodes or `std::unordered_map<NodeKey, uint32_t>`, this eliminates per-gate heap allocations. As documented in [`docs/performance.md`](docs/performance.md), switching from `std::unordered_map` (one `malloc` per gate) to `StrashTable` + flat arrays cut `-j1` runtime from 466 ms to 293 ms and eliminated multi-thread allocator contention. Plus, topological order means every pass is a single linear `for (i = 2; i < g.size(); i++)` sweep without recursion or visited sets.

2. **Union-Find Region Partitioning + `StealPool` Work-Stealing Deques** ([`src/flow.cpp`](src/flow.cpp), [`src/pool.h`](src/pool.h))
   - **What it is**: `partition()` uses Union-Find with path halving over gate-to-gate edges (skipping `Input`, `FlopQ`, `Const0/1`) to split the circuit into independent logic cones. `StealPool` deals tasks round-robin (sorted largest-first) into per-worker `std::deque<size_t>` guarded by per-deque `std::mutex`es, with `alignas(64)` `WorkerStats` to prevent false sharing.
   - **Why chosen over alternatives**: Compared to running optimization passes concurrently on a shared `Graph` with fine-grained node locks or concurrent hash maps, region partitioning gives **zero synchronization during optimization** and guarantees **100% deterministic output** regardless of thread count. Compared to a lock-free Chase-Lev deque, per-deque `std::mutex`es are simpler and bug-free while adding negligible overhead because each task optimizes hundreds to thousands of gates.

3. **256-Bit Random Simulation + Bounded-Support Exhaustive `sweep()`** ([`src/passes.cpp`](src/passes.cpp))
   - **What it is**: `sweep()` first runs a 256-pattern bit-parallel simulation (`W = 4` `uint64_t`s per node) and hashes each node's 256-bit signature into an open-addressing table (`keys`, `reps`). When two nodes match signatures, `prove(x, y)` computes the union of their structural supports (tracked in a flat `n * K` array) and—if `vars.size() <= K` (default 10)—evaluates all $2^K$ truth-table rows bit-parallelly.
   - **Why chosen over alternatives**: Structural hashing (`strash`) misses functionally equivalent gates with different topologies (e.g., `(a & b) | (a & ~b) == a`), while a full SAT solver adds heavy code/dependency complexity. Filtering with cheap 256-bit random simulation and proving with exact bounded-support bit-parallel truth tables gives exact results for small cones in ~150 lines of C++.

4. **Bit-Packed `Lit` Edges, `AigStrashTable`, and `simulate_aig()`** ([`src/aig/aig_ir.h`](src/aig/aig_ir.h), [`src/aig/aig_builder.cpp`](src/aig/aig_builder.cpp), [`src/aig/aig_ir.cpp`](src/aig/aig_ir.cpp))
   - **What it is**: Every AIG edge is a `uint32_t Lit` where bit 0 is the complement flag (`l & 1u`) and bits `[31:1]` are the node index (`l >> 1`). `AigStrashTable` is a flat open-addressing table storing `uint32_t` node IDs (reading `(in0, in1)` back from `AigGraph::nodes`). `simulate_aig()` evaluates 64 patterns per `uint64_t` using branchless XOR masks (`(a[w] ^ mask0) & (b[w] ^ mask1)`).
   - **Why chosen over alternatives**: Storing inversions on edges instead of separate `Not` nodes eliminates ~20–30% of graph nodes, makes `make_not(a)` a zero-cost `a ^ 1u` bit flip, and lets `aig_sweep()` detect complement-equivalent cones (`f == ~g`) with zero extra gates. Branchless XOR masking avoids `if (inv)` branches inside the inner 64-bit simulation loop.

---

## 5. Architectural Trade-offs, Why & Effects (Probing Areas)

| Trade-off | Choice Made (A over B) | Why It Fits | Positive & Negative Effects |
|---|---|---|---|
| **1. Parallelism Model** | **Coarse-grained Region Partitioning + Sequential Merge** over fine-grained parallel passes on a shared graph | Fits the goal of a readable, deterministic compiler where `-j1` and `-j16` produce byte-identical netlists. | **(+)**: Zero lock contention during passes; trivial to debug; deterministic output.<br>**(-)**: Parallelism collapses if a design is one giant connected gate component; `partition` and `merge` remain serial (Amdahl's law caps end-to-end speedup at ~2x on 16 threads). |
| **2. Memory Management** | **Copy-on-Pass Rebuild + `mallopt()` Arena Retention** over in-place graph mutation / default glibc trimming | Rebuilding a fresh `Graph` in a forward sweep keeps topological order and pass code dead simple; `mallopt()` prevents 16 threads from blocking on the kernel `mmap` lock. | **(+)**: Passes are ~30 lines each with no dangling-pointer or cycle bugs; `regions` phase scales ~7x.<br>**(-)**: Higher peak RAM (old + new `Graph` live briefly, and `mallopt()` never returns freed heap to the OS mid-run—unsuitable for a long-lived daemon). |
| **3. Work-Stealing Queue** | **Per-Worker `std::mutex` + `std::deque`** over lock-free Chase-Lev deque (or single global queue) | Tasks are fixed at the start (no dynamic spawning) and coarse-grained (hundreds/thousands of gates per region). | **(+)**: Simple, TSAN-clean, no memory-reclamation/ABA hazards, and no single-queue bottleneck.<br>**(-)**: Slightly higher per-pop overhead if a design has tens of thousands of tiny 1-gate regions. |
| **4. Equivalence Checking** | **Bit-Parallel Simulation (`<=16` exhaustive, `>16` random)** over a SAT/CEC solver | Keeps the project zero-dependency and fast enough to run `--verify` on 300 fuzz tests in `ctest`. | **(+)**: Instantaneous for small blocks; 64x parallelism per CPU instruction; catches bugs in `elaborate` and `passes`.<br>**(-)**: Above 16 free inputs, it is **probabilistic** (16,384 random patterns), not a mathematical proof—rare corner-case bugs in wide datapaths can slip through. |
| **5. IR Expressiveness** | **Multi-Op Gate Graph (`Not, And, Or, Xor, Mux`)** over pure AIG (`And` + inverted edges) | Makes IR dumps (`--dump-ir`) and generated Verilog (`write_verilog`) human-readable and avoids an extra technology-mapping step. | **(+)**: Clean, readable netlists and straightforward `Builder` algebraic rules.<br>**(-)**: More opcodes for `Builder` and `passes` to handle; `Not` nodes occupy slots in `Graph::nodes` (though `area` weights them as 0). |
| **6. AIG Integration** | **Additive Adapter (`to_aig` / `from_aig`) + Single-Threaded `optimize_aig`** over replacing `lf::Graph` or duplicating `flow.cpp` | Protects the existing synthesis engine from regressions while allowing independent AIG experimentation behind `--aig`. | **(+)**: Zero regression risk on `unit`/`equiv`/`qor`; existing writers work via `from_aig()`.<br>**(-)**: Extra `to_aig`/`from_aig` conversion overhead; `--aig` runs single-threaded instead of using `StealPool` region partitioning. |

---

## 6. Failure Modes, Edge Cases & Incomplete Parts

1. **Monolithic Connected Component Collapses Parallelism (`partition` in [`src/flow.cpp`](src/flow.cpp))**
   - *How it breaks*: Union-Find merges any two gates connected by a gate-to-gate edge. In a real CPU or wide crossbar where all outputs share a common control/decode gate, the entire design merges into **1 region**, leaving `N - 1` worker threads idle.
   - *How it's handled / How to fix*: Currently, `--no-regions` is the only toggle, and there is no sub-partitioning. In an interview, explain that you would cap region size by cutting high-fanout/multi-cone boundaries (e.g., topological level-based windowing or k-way graph partitioning like KaHyPar/METIS) or parallelize `merge` via prefix-sum offsets.

2. **Combinational Loop False Positives & Front-End Input Edge Cases ([`src/elaborate.cpp`](src/elaborate.cpp), [`src/parser.cpp`](src/parser.cpp), [`src/main.cpp`](src/main.cpp))**
   - *How it breaks*:
     - `eval_assign()` tracks `assign_state_` per `assign` statement, not per bit. A valid bit-sliced feedback like `assign w = {w[2:0], in};` throws `"combinational loop through this assign"`.
     - In `Lexer::skip_space()`, an unclosed `/*` block comment silently runs to EOF instead of throwing a syntax error.
     - In `main.cpp`, `-j` and `--sweep-support` use `std::atoi()`, so `-j abc` parses as `0` and silently falls back to `hardware_concurrency()`, while `--sweep-support -5` silently disables `sweep`.
   - *How to fix*: Track `assign_state_` per `(net, bit)` during elaboration; throw an explicit unterminated-comment error in `Lexer`; use `std::from_chars` / `std::stoi` with range checks in `parse_args()`.

3. **Unproven Equivalence >16 Inputs & `O(W^2)` Multiplier Explosion ([`src/sim.cpp`](src/sim.cpp), [`src/elaborate.cpp`](src/elaborate.cpp))**
   - *How it breaks*:
     - Above 16 free inputs, `check_equivalence()` only runs `256 * 64 = 16,384` random patterns—meaning a 32-bit comparator bug like `a == 32'hDEADBEEF` would almost certainly pass `--verify`. Similarly, `sweep()` skips any gate whose support exceeds `max_support` (e.g., `mac.sv` cannot merge its two equal outputs).
     - `elaborate.cpp` lowers `*` into a `W`-bit shift-and-add ripple-carry array (`O(W^2)` gates and depth). A 64-bit or 128-bit multiplier in an input file will blow up memory and elaboration time.
   - *How to fix*: Integrate a CDCL SAT solver (e.g., CaDiCaL/MiniSat) with Tseitin encoding for both `sweep` and `check_equivalence` (combinational miter), and replace the ripple-carry multiplier with a Wallace/Dadda tree or Booth multiplier.

4. **Unimplemented AIG Features: Parallel Regions & `--json` Output ([`src/aig/aig_optimizer.cpp`](src/aig/aig_optimizer.cpp), [`src/main.cpp`](src/main.cpp))**
   - *How it's framed*: Currently, `--aig` runs `optimize_aig()` single-threaded on the whole `AigGraph` and does not emit `--json` stats.
   - *How to explain fixing it*: Frame this as an intentional MVP boundary—since `AigGraph` follows the exact same topological flat-vector invariant as `lf::Graph`, adding parallel execution is a matter of extracting an `AigRegion` Union-Find partitioner and dispatching `optimize_aig()` across the existing `StealPool` in `src/pool.h`, plus adding an `aig_stats_json()` helper in `main.cpp`.

---

## 7. 10 Deep-Dive Interview Questions & Spoken Answers

1. **Q: Why did you choose Union-Find region partitioning instead of running optimization passes concurrently on a single shared graph?**
   > "Two reasons: determinism and simplicity. Because Union-Find splits the graph along gate-to-gate edges—ignoring primary inputs and flop Qs—each region is a completely isolated subgraph. Workers never touch shared memory during `optimize_region()`, so we don't need concurrent hash maps or per-node locks. More importantly, we stitch results back in region-ID order, which guarantees `-j1` and `-j16` produce byte-identical netlists—something our `equiv_tests` and `bench.py` verify on every run."

2. **Q: You mentioned `-j16` was actually slower than `-j8` at one point. What happened and how did you diagnose it?**
   > "Two things showed up in profiling. First, during region extraction, each thread originally allocated a dense scratch vector sized to the *entire* design (~6.7 MB), causing 16 threads to page-fault over 100 MB of zeros per run. We fixed that by recording each gate's local index `pos[i]` during `partition()`. Second, `/usr/bin/time -v` showed 1,525 voluntary context switches and 16k minor page faults at `-j16` because glibc's per-thread arenas were constantly growing and trimming memory, taking the process-wide `mmap` lock. Calling `mallopt()` in `main.cpp` to set `M_TRIM_THRESHOLD` and `M_MMAP_THRESHOLD` to 1 GB stopped threads from handing memory back mid-run and restored scaling."

3. **Q: Why use `mallopt()` instead of a custom arena allocator or mutating the `Graph` in-place?**
   > "In-place mutation breaks our topological-order invariant—if you rewrite a gate in place, you can create cycles or stale fanin IDs. Rebuilding a fresh `Graph` in a forward sweep keeps every pass around 30 lines of bug-free code. Since `lfc` is a short-lived CLI process, `mallopt()` gave us a 20x drop in page faults in 3 lines without rewriting every pass to use a custom arena. If we ever embedded `logicforge` as a long-running library, we'd swap `mallopt()` for a per-worker reusable arena."

4. **Q: Your `StrashTable` in `builder.h` doesn't store the keys—only `uint32_t` node IDs. How does that work and why is it faster?**
   > "Because every gate added to `Graph` stays in `g.nodes` for the duration of the pass, `StrashTable` just stores a flat `std::vector<uint32_t>` of node IDs. When probing, it reads `(op, in[0], in[1], in[2])` directly from `g.nodes[id]`. That shrinks each slot to 4 bytes and means inserting a gate never calls `malloc`, unlike `std::unordered_map` which allocates a heap node per gate."

5. **Q: In `StealPool`, why use a `std::mutex` per deque instead of a lock-free Chase-Lev work-stealing deque?**
   > "Granularity. Each task in `StealPool` is an entire logic region—hundreds or thousands of gates running 4 iterations of 6 optimization passes. Acquiring an uncontended `std::mutex` takes nanoseconds compared to milliseconds of work, and because no new tasks are added after `run()` starts, we don't need a complex termination protocol or hazard pointers. It's TSAN-clean and easy to reason about."

6. **Q: How does `sweep()` avoid false-positive merges while keeping runtime near-linear?**
   > "It's a two-stage filter-and-prove pipeline. First, we run a cheap 256-pattern bit-parallel simulation (`4 x uint64_t` per node) and hash the 256-bit signature into an open-addressing table. Only when a node's signature matches an existing representative do we call `prove(x, y)`, which takes the union of their structural supports and runs an exhaustive truth-table check over all $2^K$ combinations (capped at `K = 10` by default). We also only attempt one proof per node against the first matching representative, which keeps it linear-ish."

7. **Q: What happens in `sweep()` if two different Boolean functions collide on the 256-bit random signature, and a third node actually equals the second one?**
   > "That's a known completeness trade-off. Because `lookup(h)` stores only one `rep` per 64-bit hash bucket and `sweep` only checks against that `rep`, if `rep` is a false-positive match or has combined support `> K`, `prove()` returns `false` and the third node won't be merged. It's 100% sound—it never makes an illegal merge—but it can miss an optimization. Lifting `sweep` to a SAT solver with hash buckets of candidates would solve both that and the `K <= 16` support limit."

8. **Q: How does your IR represent sequential elements (flip-flops) so that combinational passes don't have to care about clocks?**
   > "We use the standard combinational-cutting trick: a flop's Q output is a `FlopQ` source node (treated just like a primary input by all combinational passes), and its D input is just a node ID stored in `Graph::flops`. That means `constprop`, `simplify`, `strash`, and `balance` never think about clocks. The only pass that touches flops is `dce()`, which starts from primary outputs and—whenever it marks a `FlopQ` node live—pushes that flop's `d` pin onto the workstack."

9. **Q: Why does `optimize_design()` run a second `dce()` globally after merging the regions?**
   > "Suppose Region A computes a signal driving Flop F's D-pin, and Region B reads Flop F's Q-pin. During regional optimization, Region B might optimize away its dependency on `FlopQ` (e.g., `q & ~q = 0`). Region A can't see that nobody reads Flop F anymore because `FlopQ` is a boundary source. Only after merging all regions back into one `Graph` can global `dce()` see that `FlopQ` is unreachable from any primary output and drop both the flop and Region A's dead cone."

10. **Q: Looking at `docs/performance.md`, why does end-to-end speedup plateau around ~2.07x at 16 threads even though the region phase scales 7x?**
    > "Amdahl's law. On `b2000`, the serial stages—`parse` (~32 ms), `elaborate` (~31 ms), `partition` (~17 ms), `merge` (~16 ms), `cleanup` (~7 ms), and `write_verilog` (~26 ms)—add up to roughly 130–150 ms out of ~300 ms at `-j1`. Even if the `regions` phase dropped to 0 ms, you can't beat ~2x total speedup. So the next big wins aren't adding more threads to `StealPool`; they're parallelizing `merge` with prefix-sum offsets, optimizing the lexer to avoid copying token strings, and parsing multiple modules concurrently."

11. **Q: How does `AigStrashTable` work, and why do we canonicalize `(a, b)` before hashing?**
    > "In `AigBuilder::make_and(a, b)`, we first fold constants and complements (`a & ~a = 0`, `a & a = a`), then swap `a` and `b` if `a > b` so `And(a, b)` and `And(b, a)` share one canonical representation. Then `AigStrashTable` hashes `(a, b)` into a flat `std::vector<uint32_t>` of node IDs using linear probing, reading the actual fanins back from `AigGraph::nodes[id]` on collision—so structural hashing never allocates per gate."

12. **Q: Why pack the complement bit into `Lit` (`(node << 1) | inv`) instead of having an `Op::Not` node like `lf::Graph`?**
    > "Two big wins: memory and canonicalization. First, `Not` edges cost zero nodes in `AigGraph::nodes`, and `make_not(l)` is just `l ^ 1u`. Second, De Morgan's law turns `OR(a, b)` into `~AND(~a, ~b)`, which means every combinational gate is normalized to a single `AigOp::And` type. That lets `aig_rewrite` and `aig_sweep` match patterns across inverted and non-inverted cones uniformly—for example, `aig_sweep` can merge `f` onto `~g` with zero gates."

13. **Q: How does `check_aig_equivalence()` prove equivalence between two `AigGraph`s (or `check_aig_vs_graph()` against `lf::Graph`), and where are its limits?**
    > "It aligns primary inputs and flop Q-pins by `(name, bit)` into shared variable slots, treats flop D-pins as extra outputs, and runs `simulate_aig()` 64 patterns at a time using branchless XOR masks for inverted edges. For 16 or fewer free variables, it enumerates all $2^N$ combinations—which is a formal proof. Above 16 variables, it falls back to 16,384 random patterns, so for wide datapaths we'd eventually pair it with a SAT-based miter."
