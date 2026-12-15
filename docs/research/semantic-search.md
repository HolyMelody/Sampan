# Sampan semantic search integration

Date: 2026-12-15. Scope: identify reusable semantic retrieval code and define the remaining Sampan integration.

## Finding

The repository already contains a working semantic search implementation in the optional winshun.semantic plugin. It is not a missing algorithm or embedding-model feature. The gap is that Sampan's standalone Lite/MCP host does not include the plugin host or a semantic service, so Sampan's AI MCP client currently sees keyword content search and text reading only.

The existing plugin has four reusable pieces:

- src/semantic-plugin/Chunker.* splits extracted text into passages and keeps page/slide/sheet locations.
- src/semantic-plugin/Embedder.* calls an OpenAI-compatible /embeddings endpoint, normalizes returned vectors, and applies model-specific query/document prefixes.
- src/semantic-plugin/Store.* provides durable append-only vector segments, int8 quantization, memory mapping, replacement/removal by file stamp, compaction, and cosine similarity over passages.
- src/semantic-plugin/main.cpp orchestrates through WinShun's plugin wire protocol. It obtains list_documents, read_file_text, settings and idle status from the WinShun plugin host, asks for consent before sending text, tracks indexing progress, and refreshes changed documents.

src/localmodel-plugin already manages local embedding models and serves /v1/embeddings; the semantic plugin also supports Ollama, LM Studio, and compatible cloud services. The semantic plugin has a dedicated tst_semantic test target in tests/CMakeLists.txt covering the vector store, provider handling and worker process.

## Integration gap and safe boundary

The plugin executable cannot simply be launched by Sampan: its wire protocol expects the WinShun plugin host, which supplies document tools, settings and status callbacks. Nor should Sampan expose generic plugins_* management tools as a substitute; those are intentionally hidden from AI clients in src/mcp/McpTools.h.

Sampan can reuse the existing C++ components without starting WinShunSemantic.exe or the main WinShun plugin host. LiteSemantic in src/lite/LiteSemantic.h and src/lite/LiteSemantic.cpp reuses the Chunker, Embedder, and Store APIs, accepts document text and removal events from Sampan's own content/MCP layer, and exposes bounded search and status calls. The adapter is default-off and requires an explicitly configured endpoint/model before document text is sent. Its source and isolated test are registered in CMake; MCP tool registration and settings UI remain integration work.

The adapter itself does not start llama-server. Local-only operation therefore requires an already running local embedding endpoint such as Ollama or LM Studio, or the separately running WinShun local-model service. When none is available, status reports ModelUnavailable and preserves keyword tools. Bundling/launching a model server and downloading a model is a separate packaging and license decision.

The adapter uses the exact 32-bit stamp returned by Sampan's list_documents and compares it for equality only; it does not truncate the opaque read_file_text source-version token into a Store stamp. A matching stamp skips embedding; a changed stamp rebuilds that file's passages. The caller must only remove records after a settled authoritative inventory. Incomplete text is rejected so a partial read cannot replace a prior complete vector set.

The adapter serializes writers because Store's documented contract is one writer alongside readers. It checks the stored vector width before replacing a file and reports a provider dimension change instead of allowing Store::add to silently reject the replacement. Query vectors are checked against the same width before search, so a mismatch cannot appear as a successful empty result. Searches retain a shared snapshot of the Store and provider; changing provider increments a generation, and a query that finishes with an old generation is discarded. Store folders are partitioned by SHA-256 of the provider signature so different models never compare vectors and prior model indexes remain available.

The isolated test file tests/tst_litesemantic.cpp injects deterministic embeddings to cover disabled/missing-model states, incomplete-text rejection, equal/changed stamps, replacement/removal, model partitioning, endpoint errors, concurrent readers with one writer, and document/query vector dimension changes. The adapter test was registered and built in the shared ai-search build; its earlier run passed before adding the dimension-mismatch regression cases. Those latest changes still require the shared build owner to compile and run the target. The existing tst_semantic baseline passed on 2026-12-15 (1/1 CTest).

For Ollama, the existing provider defaults to the OpenAI-compatible base endpoint http://127.0.0.1:11434/v1 and model qwen3-embedding:0.6b. The embedder appends /embeddings and submits model plus an input array; it adds Qwen3's English retrieval instruction to query text. Ollama's native /api/embed endpoint is not the endpoint this adapter calls. A locally installed Ollama model is required; if neither Ollama nor the model is already present, do not download or pull anything for validation, and report real inference as unavailable. The app-side fake embedder can still validate storage and ranking mechanics but cannot establish model quality or inference latency.

## Research basis

- Reimers and Gurevych, Sentence-BERT: Sentence Embeddings using Siamese BERT-Networks (2019), explains efficient cosine comparison of independently encoded sentence vectors: https://arxiv.org/abs/1908.10084.
- Xiao et al., C-Pack: Packaged Resources To Advance General Chinese Embedding (2023), introduces C-MTEB and evaluates Chinese embedding tasks: https://arxiv.org/abs/2309.07597.
- Chen et al., BGE M3-Embedding: Multi-Lingual, Multi-Functionality, Multi-Granularity (2024), evaluates multilingual dense, sparse and multi-vector retrieval: https://arxiv.org/abs/2402.03216.
- Wang et al., Qwen3 Embedding: Advancing Text Embedding and Reranking Through Foundation Models (2025), documents the multilingual Qwen3 embedding family used by existing local-model integration: https://arxiv.org/abs/2506.05176.
- Thakur et al., BEIR: A Heterogeneous Benchmark for Zero-shot Evaluation of Information Retrieval Models (2021), shows retrieval varies by domain and lexical baselines remain competitive: https://arxiv.org/abs/2104.08663.

These papers motivate model-backed semantic retrieval, but do not establish that one model will be best for Sampan's book/code mix. Acceptance needs a labeled Chinese/English query set with exact source passages, measured alongside keyword search.

## Acceptance criteria for the Sampan adapter

1. With semantic search off or no model endpoint, Sampan starts normally, search_semantic reports a clear disabled/unavailable state, and keyword search remains usable.
2. With a deterministic fake embedding endpoint, indexing adds and replaces changed documents, removes deleted documents after a settled inventory, and returns the correct source passage and location.
3. A model signature change never compares old vectors with new query vectors; it reports rebuild-required or creates a separate store.
4. Search observes folder, extension and exclusion boundaries; no excluded document is embedded or returned.
5. UI/MCP cancellation and timeout do not corrupt the store; an interrupted indexing pass resumes from stored file stamps.
6. Real-corpus evaluation reports recall@k / source-passage accuracy against a curated query set and compares lexical-only with semantic retrieval. Model download, cold start and steady-state query latency are reported separately.
