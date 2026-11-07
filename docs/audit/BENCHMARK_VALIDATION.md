# Benchmark Validation

Audit date: 7 Nov 2026 · Harness: `backend/tools/tlx_bench.cpp` · Committed results: `docs/benchmarks/RESULTS.md` (generated 2026-11-07T11:12Z).

## 1. Environment of the re-runs

| Item | Value |
|---|---|
| Machine | Apple M4, 10 hardware threads, 16 GiB RAM. **Same machine** as the committed results |
| OS | macOS 27.0.1 (Darwin 27.0.0, arm64) |
| Compiler | Apple clang 17.0.0, CMake 4.4.3 |
| Build | `-DCMAKE_BUILD_TYPE=Release` (NDEBUG) in a fresh build directory |
| Storage | SQLite WAL, `synchronous=NORMAL`, temp directories |
| Command | `tlx-bench --out …` run twice back to back (full mode, not `--quick`) |
| Wall time | 9.8 s and 9.5 s; peak RSS 187 MiB (from `/usr/bin/time -l`) |

Raw outputs: [`evidence/bench-rerun-1.md`](evidence/bench-rerun-1.md), [`evidence/bench-rerun-2.md`](evidence/bench-rerun-2.md).

## 2. Claimed vs reproduced

| Measurement | Claimed (RESULTS.md) | Re-run 1 | Re-run 2 | Reproduced? |
|---|---:|---:|---:|---|
| Throughput, single writer | 2,644 txn/s | 2,581 | 2,758 | Yes (±5 %) |
| Latency p50 / p95 / p99 | 0.252 / 0.528 / 4.189 ms | 0.254 / 0.518 / 4.257 | 0.242 / 0.342 / 3.970 | Yes; p95 varies more |
| 8 concurrent clients | 2,770 txn/s | 2,695 | 2,758 | Yes |
| Full verification, 8,007 events | 79.3 ms | 76.1 | 74.4 | Yes |
| Incremental verification (40 events) | 0.22 ms | 0.23 | 0.21 | Yes |
| Re-hash 250,000 events, 1 thread | 302.3 ms | 301.9 | 311.5 | Yes |
| Re-hash 250,000 events, 8 threads | 124.5 ms | 122.7 | 122.4 | Yes |
| Speed-up 8 vs 1 (250k) | 2.43× | 2.46× | 2.54× | Yes ("≈2.4×" is fair) |
| Evidence export p50 | 9.59 ms | 10.47 | 9.83 | Yes |
| Evidence verification p50 | 0.15 ms | 0.17 | 0.16 | Yes |
| Offline merge | 0.515 ms/event | 0.511 | 0.544 | Yes |
| Peak RSS | 186 MiB | 186 | 186 | Yes |
| Envelope experiment table | see §4 | **identical** | identical | Yes (deterministic seeds) |

**Conclusion:** the committed figures are genuine measurements and reproduce within about 5 % on the same hardware. These re-runs say nothing about other hardware.

## 3. Methodology review

| Question | Finding |
|---|---|
| Scripts present? | Yes: one self-contained C++ harness that writes Markdown |
| Exercises the claimed functionality? | Yes: §1 drives the real `TransactionEngine` (submit → validate → post → chain append → commit); verification uses the real `IntegrityEngine`; sync uses the real `SyncService` |
| Optimised build? | Yes. The report prints "optimised (NDEBUG)" from the binary itself |
| Warm-up? | **No explicit warm-up** for engine latency. The chain-scaling test takes best-of-3, which acts as a warm-up |
| Repetitions? | Engine: 2,000 transfers in one run (good sample for percentiles); full verification, incremental and merge are **single measurements**; evidence: 20 samples |
| Percentiles | Nearest-rank on the sorted vector (`index = floor(p·n)`), acceptable for n = 2,000. With n = 2,000, p99 is the 20th-largest value |
| Workload documented? | Yes, in the output (amounts, accounts, thresholds raised so the execution path is measured) |
| Hardware identified? | OS, CPU threads and build type are printed; the CPU model is not (add `sysctl machdep.cpu.brand_string`) |
| Fair multithreading comparison? | Yes: same events, `ThreadPool` of 1/2/4/8, best of 3. Thread-pool construction is outside the timed region. Speed-up is limited (2.5×). The document's explanation (memory bandwidth, sequential boundary checks) is plausible but **not measured** |
| Representative merge workload? | Partly: 500 envelope-covered events from one device, no conflicts. It measures the happy path only |
| Caching effects | SQLite page cache is warm (data just written); synthetic chain is in RAM. Numbers are best-case in-memory figures, not cold-start |
| Durability | `synchronous=NORMAL` in WAL mode: the last transactions before a power loss may be lost. This is correct to state alongside the throughput number |
| Statistical reporting | No confidence intervals or run-to-run variance; the report itself says "single run, ±10–20 %" |

**Suitability for an academic presentation:** yes, **if presented as "measured on one laptop, synthetic workload, single writer, best-case warm cache"**. Avoid comparing to production databases or claiming scalability. The 8-client figure is serialised by a global mutex, so it shows correctness under concurrency, not parallel throughput.

## 4. Offline spending-envelope experiment (summary)

* **What it does** (`tlx_bench.cpp` §4): one account with B = ₹10,000; K ∈ {2, 3, 5} devices go offline and each attempts ₹5,000 of random spends; *naive* promises every spend; *envelope* reserves B/K per device and promises only spends that fit. 20 trials per K with fixed seeds and identical workloads for both policies. Re-runs reproduce the table exactly.
* **"Broken promise"** means a promised spend refused at merge (held as a conflict). Nothing is posted and later reversed.
* **Interpretation:**
  1. Zero refused promises under envelopes holds **by construction** (envelopes never exceed the balance). The trials verify that the implementation keeps this guarantee; they do not measure an improvement.
  2. The naive baseline (no per-device limit at all) is a weak comparison. Fairer baselines — per-device limits without reservation, or merging promised spends before provisional ones — were not part of the committed experiment.
  3. Reserving funds creates a utilisation trade-off. Much of the 6–13 % lower value applied comes from not returning unused envelope money before provisional spends are merged.
  4. The case where reservation clearly matters — online spending while devices are offline, or devices syncing at different times — is not modelled.
  5. Totals over deterministic trials, without variance; the experiment demonstrates correctness and a known escrow/demarcation trade-off, **not** novelty.
