<div align="center">

# cfgdiff

**Structural binary diffing for x86-64 ELF and Windows PE: match the functions of two builds and show what changed, even when both are stripped.**

The main use is patch diffing: given the binary before and after a security update, find the
fixed function and the instructions the fix added.

[![CI](https://github.com/aitanibadova-commits/cfgdiff/actions/workflows/ci.yml/badge.svg)](https://github.com/aitanibadova-commits/cfgdiff/actions/workflows/ci.yml)
![C++20](https://img.shields.io/badge/C%2B%2B-20-00599C?logo=cplusplus)
![built on](https://img.shields.io/badge/built%20on-x64dis-6f42c1)
![license](https://img.shields.io/badge/license-MIT-blue)

<img src="docs/demo.gif" width="820" alt="cfgdiff matching functions between two builds and showing the patched function">

</div>

---

## Accuracy on real software

The benchmark is Lua: two official releases are compiled with GCC, stripped, and matched with
**symbol names ignored**. Stripping does not move code, so the symbols of the unstripped builds
are the ground truth for every pair. [`tools/eval_lua.sh`](tools/eval_lua.sh) reproduces the
5.4.6 → 5.4.7 result, and CI fails if it drops below 99% precision or 98% recall.

| Old → new (stripped, `-O2`) | Functions | Precision | Recall |
|---|---:|---:|---:|
| Lua 5.4.6 → 5.4.7 | 699 / 698 | **99.85%** | **99.41%** |
| Lua 5.4.6 → 5.4.7, **Windows PE** (MinGW-w64, stripped .exe) | 831 / 830 | **99.63%** | **99.75%** |
| Lua 5.4.4 → 5.4.6 | 696 / 699 | **99.70%** | **99.12%** |
| Lua 5.4.0 → 5.4.6 (two years of changes) | 680 / 699 | 98.25% | 93.89% |
| Lua 5.4.6 `-O2` → same source `-O3` | 699 / 639 | 96.50% | 80.91% |
| Lua 5.4.6 `-O2` → same source `-Os` | 699 / 792 | 97.22% | 76.98% |

How to read the numbers:

- **Precision** is the share of reported pairs that are correct. **Recall** is the share of all
  true pairs that were found.
- GCC clone suffixes (`.isra.0`, `.part.0`) count as the same function.
- The single "error" in the 5.4.6 → 5.4.7 row is real: that release renamed `luaD_tryfuncTM` to
  `tryfuncTM`, and cfgdiff matched the renamed function.
- Changing the optimization level is the classic hard case: inlining changes which functions
  even exist. cfgdiff then matches fewer pairs rather than guessing, and precision stays above
  96%.

A whole Lua binary is diffed in about 0.2 seconds.

## Example: find the security fix

[`examples/server_v1.c`](examples/server_v1.c) copies an HTTP header value into a 32-byte buffer
without checking its length. [`server_v2.c`](examples/server_v2.c) fixes that, and also:

- changes a timeout constant;
- removes one function and adds another.

Both are compiled with `-O2` and **stripped**:

```console
$ cfgdiff --no-names server_v1.stripped server_v2.stripped --diff-top 1
matched 7 functions: 5 identical, 2 changed; 1 only in primary, 1 only in secondary

changed functions (most different first):
  sim    conf  primary            secondary          blocks      insns       matched by
  0.540  0.90  0x1500 sub_1500    0x1420 sub_1420       5 -> 7      36 -> 43   string references
  0.695  0.77  0x1160 sub_1160    0x1140 sub_1140      13 -> 13     76 -> 72   call graph (callers)

only in primary (removed or not recognized):
  0x13b0 sub_13b0 (22 insns)

only in secondary (added or not recognized):
  0x13c0 sub_13c0 (27 insns)

--- sub_1500 0x1500
+++ sub_1420 0x1420
      155e  call strcspn@plt
      156a  mov r12, rax
+     1458  mov eax, 0xffffffff
+     145d  cmp r12, 0x1f          <- the new length check: n >= sizeof host (32) -> return -1
+     1461  jbe block4
  ...
```

What the report shows:

- **`sub_1500` / `sub_1420` is the patched `parse_header`.** cfgdiff paired it through the
  string literal it references (`"Connection: keep-alive"`).
- **`sub_1160` is `main`.** Its diff shows the timeout constant changing from `0xbb8` (3000) to
  `0x1388` (5000).
- **Everything else is identical.** The other five functions moved to new addresses, so a byte
  comparison would report them as changed.

## How functions are matched

Each function is described by address-independent features:

| Feature | What it captures |
|---|---|
| **Exact hash** | Instructions with every address replaced by what it points to: a basic-block number, a callee or import name, or a string literal. Identical code hashes identically wherever the linker placed it. |
| **Shape hash** | The same, but registers reduced to their size and immediates dropped, so register-allocation changes do not count |
| **MD index** | A CFG signature (Dullien & Rolles). Each edge adds 1/√(BFS level + weighted in/out degrees of both ends), so similar graphs get close values. |
| **Prime signature** | The product of one prime per mnemonic: equal for reordered but otherwise identical code |
| **References** | String literals, called imports, distinctive constants |
| **Mnemonic 3-grams** | Weighted Jaccard similarity of instruction sequences |
| **Call graph** | Callers and callees within the program |

Matching runs as a cascade, from the most to the least reliable evidence. Every step only
accepts pairs that are unambiguous at that point:

1. **Symbol name**, then the base name without GCC clone suffixes. Skipped with `--no-names`.
2. **Identical code** (exact hash unique on both sides).
3. **Identical shape and MD index**.
4. **Unique string-reference sets**, then the **prime signature with CFG size**, then the
   **imports and constants** sets.
5. **Call-graph propagation.** Callees and callers of matched pairs are compared only with each
   other. A pair is accepted only if:
   - it is the mutual best within that neighbourhood;
   - it is the global best among free functions of similar size;
   - its raw feature similarity alone clears a floor.

   The score mixes feature similarity with call-graph consistency, meaning how many of the two
   functions' already-matched neighbours map to each other. This step separates look-alike
   functions; in Lua it resolved a three-way confusion between string-building functions.
6. **Global similarity** for whatever remains, best pairs first.

Changed pairs get an instruction-level diff. It is an LCS over the normalized instruction
text, laid out in BFS block order, so moved code does not show up as changed.

## Usage

```sh
cfgdiff old new                       # summary: identical / changed / added / removed
cfgdiff --no-names old new            # structure only, as for stripped binaries
cfgdiff --diff parse_header old new   # instruction diff of one function (name or 0xaddr)
cfgdiff --diff-top 5 old new          # diffs of the five most changed functions
cfgdiff --json old new                # machine-readable
cfgdiff-eval old.stripped new.stripped old new   # score matching against symbols
```

## Download

Each [release](https://github.com/aitanibadova-commits/cfgdiff/releases) has prebuilt static
binaries, so no compiler or runtime is needed:

- **Linux x86-64:** `cfgdiff-<version>-linux-x86_64.tar.gz`
- **Windows x86-64:** `cfgdiff-<version>-windows-x86_64.zip`

Both are built by [a workflow](.github/workflows/release.yml) from the tagged source; a version bump in `CMakeLists.txt` publishes a new release. The Windows
binary is smoke-tested on a Windows runner before it is attached. Compare each download with
`SHA256SUMS`.

## Build

```sh
cmake -S . -B build && cmake --build build -j    # fetches x64dis v1.0.0
./build/cfgdiff-tests                            # builds and diffs the example programs
tools/eval_lua.sh build/cfgdiff-eval             # the real-world benchmark
tools/eval_lua.sh build/cfgdiff-eval 5.4.6 5.4.7 99 98 windows   # same, as stripped .exe files
```

The tests compile both example versions with the system C compiler and check the following on
the stripped builds:

- the fixed function is found and its diff contains the new bounds check;
- every other function is classified correctly against ground truth;
- a binary diffed with itself is fully identical;
- the similarity function is symmetric and bounded.

## Limitations

- **x86-64 only** (ELF and PE32+), through x64dis. The analysis covers the code x64dis can discover:
  symbols, `.eh_frame` / `.pdata` and direct calls.
- **Heavy inlining changes cannot be recovered fully.** When a function is inlined into its
  callers in one build and not in the other, the function only exists on one side.
- **Function pairs only.** Basic blocks are compared inside a matched pair through the
  instruction diff; there is no separate block-matching step.

## License

MIT
