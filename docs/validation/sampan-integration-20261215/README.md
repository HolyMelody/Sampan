# Sampan integration acceptance — 2026-12-15

This is an active acceptance record. A source checkpoint is not a passing product release.

- Integration checkout: `C:/Users/xyh/.codex/worktrees/sampan-integrated/Sampan`
- Integration branch: `codex/sampan-integrated`
- Authorized baseline checkpoint: `6f836615` (74 product files; implementation awaiting acceptance).
- Baseline snapshot: `build/integration-audit/baseline-manifest.json` (93 copied files, with SHA256 and byte counts).
- The original source checkout and running `D:/Wu/Sampan/Sampan.exe` (PID 5556 at the protection check) are not acceptance targets.
- `stderr` is retained outside the commit. Inherited shell edits are also outside this checkpoint.

## Rolling acceptance

| Workstream | Required evidence | Current result |
| --- | --- | --- |
| A1 reading ledger | Atomic final summary/checkpoint; retry count; paging; old/new tool aliases; output schema; exact visible paths; new-host restoration | Corrected local commit is `fb074a7e` (the earlier `c2edf02` identifier was amended to exclude inherited non-ledger MCP changes). Actual-source unit CTest passed 1/1 (13.38s); host build completed exit 0 and `tst_readingledger` passed 1/1 (4.52s), including current schema/retry assertions. New mock fixture `tests/fixtures/ledger-atomic-retry-contract.json` has 6 cases and passed JSON parse/structure checks; SHA256 `5fad50176065a797429d8902e9c4d6591953473ab2ef26173cb222cdecb58b6b`; explicitly not run. PG-19 and same-profile new-host restoration validator have not been run. |
| A2 OCR and preview | PNG and image-only PDF OCR; differing source positions; same-file query refresh; actual preview text highlighting; isolated UI evidence | Commit `cb74a76` delivered. `WinShunLite` and `tst_extractcontent` targets built successfully; no new UI/OCR runtime test passed. OCR attempt timed out (`ok:false`). External default-app opening alone does not guarantee position/highlighting. |
| A3 lexical reranking | Full text statistics from the existing read; token boundary tests; bounded candidate integration; whole-query fallback; actual query regression | Commits `4d41a4c` + terminology-only `5454a70` integrated. Independent static review found no evidenced P1/P2. SEARCH-Q01 owner reports runner PID 28228/session 7307 and configure PID 10816 active in fresh `build/sampan-a3-focused`; subsequent test results pending. Opt-in only (`SAMPAN_BM25=1`). Score population is the complete set of matching hits, not every candidate and not a persistent full-library BM25 index. |
| A4 documentation | Primary upstream sources, licenses/dependencies, WinShun/Everything comparison, implementation vs acceptance states | A4 task-only delta applied against saved baseline and integrated as `fa895a06` (4 files; 205 insertions/34 deletions). Author reports link/table/UTF-8 checks and staged diff check passed. The comparison distinguishes SAG-Wiki/SAG2/BM, Zarc reference/CUDA library, RAGFlow/DeepDoc and PageIndex; Sampan runtime claims remain evidence-gated. |
| A5 offline semantic bundle | Bundled model/runtime; stable provider identity; real embeddings/search; process cleanup; portable artifact | Preflight-only commit `7508780` reports script exit 1 because runtime/model staging, three license files, package inclusion, and portable output are missing. Static settings/provider/loopback/offline/cleanup checks passed. No model launched, downloaded, built, or packaged. Earlier runtime implementation remains uncommitted and unbuilt. |
| Name search maintenance | Minimal name/pinyin/simplified-traditional regression; compatible function-level integration | Latest `build/paging-gui` linked `Sampan.exe` and `tst_core.exe` but the first targeted test `simplifiedTraditionalBookNames` failed (exit 1: `睡着的猫` did not match `睡著的貓`); the remaining four tests did not run. A short-phrase context/span fix and `着/著`/`乾隆年` regressions were then added but are not compiled yet. No content simplified-traditional recall or GUI pass claimed. |

## Execution boundaries

Native builds use PowerShell 7 and `scripts/devshell.ps1`, Qt `D:/Qt/6.10.3/msvc2022_64`. The executable target is `WinShunLite`, whose output is `Sampan.exe`. Avoid the default all target. Explicit MSVC/SDK preloading can bypass a stalled VsDevCmd registry query.

Heavy builds, model inference, OCR batches, PG-19 batches and packaging must use the shared-machine validation window. New builds use one compile job initially. Existing tasks drain naturally; user processes and formal data are preserved. Light implementation, static review and per-feature source delivery continue while waiting.

The available PG-19 corpus reported by A3 contains **193 books / 82,710,204 bytes**. A 20,000-book acceptance corpus has not been established. Upstream benchmark dataset sizes are not Sampan measurements.

## Parallel task handoffs

| Owner | Exclusive scope | Dependency | Minimum deliverable | Current assumption | Stop condition |
| --- | --- | --- | --- | --- | --- |
| A3 retrieval | `codex/sampan-ai-local-model` commit `4d41a4c`; BM25 scanner/index integration and focused tests | Shared jobs=1 window for executable evidence | Compile and run lexical-index plus focused core query/fallback tests; record binary, command, exit code | The intended scoring population is all matching hits in the bounded query, so docs/comments must say hit-set BM25 | If compile or focused tests fail, fix only A3-owned files; do not launch PG-19 or broaden into persistent indexing |
| A5 semantic runtime | `codex/sampan-offline-runtime`; LiteSemantic/local runtime/package files | Existing provider contract; real model asset availability; later shared window for embed/process/package acceptance | Keep HTTP compatibility and implement lazy loopback local provider with stable identity; report whether required runtime/model already exist | Scope filtering proposal is a follow-up pending exact source/interface confirmation; it is not part of this A5 delivery | Do not start model inference, downloads, or package build before a granted window |
| Research follow-up | Existing read-only advisor thread `01a27968-d415-7170-a3fc-40d71a61262f` | Primary-source paths and exact Store/Lite API confirmation | Provided synthetic scope fixtures and source-pinned proposal: resolve scope to file IDs, filter before top-K, then aggregate; preserve snapshot generation | SAG-Wiki rev `11b1026ecaf735d7c44047a4d370ee68ad43b1bc` is a reference only; do not embed Rust/Python SAG components | Stop after evidence and API notes; do not duplicate A5/A3 implementation |
| A1 ledger / A2 OCR-UI / 0201 paging | Their existing isolated task worktrees and owner-specific files | Existing builds drain; next work only within the shared scheduler window | Return commit/delta and actual exit code or evidence; no inherited runtime claims | Last received statuses still showed builds running; current liveness has not been re-sampled here | No new heavy build, GUI, OCR, PG-19 or package task absent scheduler grant |

Independent A6 review of A3 commit `4d41a4c` found no evidenced P1/P2 and no runtime validation. It recommends changing “candidate set” wording to “matching-hit set” wherever describing BM25 N/df/average-length; all execution evidence remains pending.

## Demo estimate and prep lanes (2026-12-15)

The next narrow demo is a real content query with matching-hit-set BM25 and the in-app hit preview. Estimated remaining effective work is **0.5–1.5 engineering days** (low-to-medium confidence), assuming A3 focused tests pass and A2 needs no new root-cause repair. SEARCH-Q01 is now granted for the A3 focused sequence; other Search heavy work remains unapproved.

The complete single-package demo (scanned PDF/image OCR, optional offline semantic model and managed process, reading ledger/restart, large-library search UI) is estimated at **3–7 engineering days** (low confidence), plus an unknown number of resource-window waits. Main dependencies are verified local model assets/licensing and A5 runtime lifecycle, A2 OCR/UI evidence (the last OCR run timed out), A1 PG-19/new-host restoration if retained as acceptance gates, and A3's first compilation/runtime result.

Prep lanes dispatched; their receipt is known, but actual work-start/commit is not yet confirmed.

| Lane | Owner and exclusive new file | Minimum deliverable | Dependency and status |
| --- | --- | --- | --- |
| B1 ledger fixture | A1; `tests/fixtures/ledger-atomic-retry-contract.json` | Six static migration/atomic/retry/paging failure cases; JSON parse/structure passed, fixture not run | Uses corrected A1 commit `fb074a7e`; delivered, SHA256 recorded above |
| B2 preview fixture | A2; `tests/fixtures/content-preview-contract.json` | Same-path refresh/highlight/stale-request/error contract; explicitly unrun | Uses A2 commit `cb74a76`; dispatched, start not confirmed |
| B3 A3 runner | A3; `tools/run-sampan-a3-focused.ps1` | Fresh-build configure/build/focused test sequence with per-step logs/exit codes; runner is executing SEARCH-Q01 now | Uses `4d41a4c` + `5454a70`; active owner PID 28228, configure PID 10816 as last reported; B1 source changes are frozen until window release |
| B4 offline preflight | A5; `tools/preflight-sampan-offline.ps1` | Static runtime/model/license/package/lifecycle report, never starts model | Uses pinned SAG-Wiki/SAG-Benchmark commits as references; dispatched, start not confirmed |
| B5 independent contract review | A6; `C:/Users/xyh/.codex/worktrees/sampan-b3-contract/Sampan/tests/contracts/sampan-scope-ranking.candidate.test.mjs` | Mock-only scope/top400, path boundary, empty query, generation/cancel barriers, hit-set BM25/cap/fallback; explicitly not run | Source baseline `6f8366153a758e9404cb5e635535205e7801775b`; file untracked, no production files touched |

Only fresh commands, binary provenance and their actual results will move a row to accepted. Old package evidence cannot validate a newly changed host.
