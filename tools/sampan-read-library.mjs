#!/usr/bin/env node
// Read a bounded list_documents scope through Sampan MCP, checkpoint every
// chunk in the Sampan reading ledger, then save an endpoint or extractive summary.
// Usage: node tools/sampan-read-library.mjs --mcp <SampanMcp.exe> --folder <dir> [--extension pdf] [--max-files 100]
// Optional summarizer: SAMPAN_SUMMARY_ENDPOINT=http://127.0.0.1:11434/v1
//                      SAMPAN_SUMMARY_MODEL=<model> [SAMPAN_SUMMARY_API_KEY=...]

import { spawn } from 'node:child_process';
import readline from 'node:readline';
import path from 'node:path';
import process from 'node:process';
import { pathToFileURL } from 'node:url';

function parseArgs(argv) {
  const out = { folders: [], extensions: [], maxFiles: 100, pageSize: 200, maxCharsPerFile: 1_000_000,
    chunkChars: 24_000, taskId: '', title: 'Sampan library reading', mcpArgs: [] };
  for (let i = 0; i < argv.length; i++) {
    const a = argv[i];
    if (a === '--folder') out.folders.push(path.resolve(argv[++i] ?? ''));
    else if (a === '--extension') out.extensions.push((argv[++i] ?? '').replace(/^\./, ''));
    else if (a === '--max-files') out.maxFiles = positive(argv[++i], a, 5000);
    else if (a === '--page-size') out.pageSize = positive(argv[++i], a, 500);
    else if (a === '--chunk-chars') out.chunkChars = positive(argv[++i], a, 100000);
    else if (a === '--max-chars-per-file') out.maxCharsPerFile = positive(argv[++i], a, 20_000_000);
    else if (a === '--task-id') out.taskId = argv[++i] ?? '';
    else if (a === '--title') out.title = argv[++i] ?? out.title;
    else if (a === '--mcp') out.mcp = argv[++i];
    else if (a === '--mcp-arg') out.mcpArgs.push(argv[++i] ?? '');
    else if (a === '--help' || a === '-h') out.help = true;
    else throw new Error(`Unknown argument: ${a}`);
  }
  out.mcp ??= process.env.SAMPAN_MCP_PATH;
  return out;
}
function positive(value, name, max) {
  const n = Number(value);
  if (!Number.isSafeInteger(n) || n < 1 || n > max) throw new Error(`${name} must be an integer from 1 to ${max}`);
  return n;
}
function help() {
  return `Sampan bounded batch reader\n\nRequired: --mcp <SampanMcp.exe> --folder <folder> [--folder <folder>]\nOptional: --extension <ext> (repeatable), --max-files 1..5000, --task-id <existing task>,\n          --title <text>, --chunk-chars <n>, --max-chars-per-file <n>\n\nSet SAMPAN_SUMMARY_ENDPOINT and SAMPAN_SUMMARY_MODEL to use a local OpenAI-compatible\nchat-completions endpoint. Without them, the script saves a clearly labeled extractive summary.\n`;
}

class McpClient {
  constructor(command, args) {
    this.child = spawn(command, args, { stdio: ['pipe', 'pipe', 'inherit'], windowsHide: true });
    this.pending = new Map(); this.nextId = 1; this.closed = false;
    readline.createInterface({ input: this.child.stdout }).on('line', line => {
      let message; try { message = JSON.parse(line); } catch { return; }
      if (message.id !== undefined) this.pending.get(message.id)?.accept(message);
    });
    this.child.on('exit', (code, signal) => {
      this.closed = true;
      for (const [id, pending] of this.pending) { clearTimeout(pending.timer); pending.reject(new Error(`Sampan MCP exited (${code ?? signal})`)); this.pending.delete(id); }
    });
  }
  request(method, params = {}, timeoutMs = 60_000) {
    if (this.closed) return Promise.reject(new Error('Sampan MCP is closed'));
    const id = this.nextId++;
    return new Promise((resolve, reject) => {
      const timer = setTimeout(() => { this.pending.delete(id); reject(new Error(`Timed out: ${method}`)); }, timeoutMs);
      this.pending.set(id, { timer, reject, accept: message => { clearTimeout(timer); this.pending.delete(id); message.error ? reject(new Error(message.error.message)) : resolve(message.result); } });
      this.child.stdin.write(JSON.stringify({ jsonrpc: '2.0', id, method, params }) + '\n');
    });
  }
  async initialize() {
    await this.request('initialize', { protocolVersion: '2025-11-25', capabilities: {}, clientInfo: { name: 'sampan-read-library', version: '1.0' } });
    this.child.stdin.write(JSON.stringify({ jsonrpc: '2.0', method: 'notifications/initialized' }) + '\n');
  }
  async call(name, args = {}) {
    const result = await this.request('tools/call', { name, arguments: args }, 5 * 60_000);
    if (result.isError) throw new Error(result.content?.map(x => x.text).join('\n') || `${name} failed`);
    return result.structuredContent ?? JSON.parse(result.content?.find(x => x.type === 'text')?.text ?? '{}');
  }
  close() { if (!this.closed) this.child.kill(); }
}

function extractiveSummary(text, maxChars = 1500) {
  const paragraphs = text.split(/\n\s*\n/).map(x => x.replace(/\s+/g, ' ').trim()).filter(Boolean);
  if (!paragraphs.length) return '[Extractive summary; no model used] No readable text was extracted.';
  const words = new Map();
  for (const p of paragraphs) for (const word of p.toLocaleLowerCase().match(/[\p{L}\p{N}]{3,}/gu) ?? []) words.set(word, (words.get(word) ?? 0) + 1);
  const scored = paragraphs.map((paragraph, index) => ({ paragraph, index, score: (paragraph.toLocaleLowerCase().match(/[\p{L}\p{N}]{3,}/gu) ?? [])
    .reduce((sum, word) => sum + 1 / (1 + Math.log1p(words.get(word) ?? 0)), 0) / Math.sqrt(Math.max(1, paragraph.length)) }));
  const picked = [...scored].sort((a, b) => b.score - a.score).slice(0, Math.min(5, paragraphs.length)).sort((a, b) => a.index - b.index);
  let body = picked.map(x => x.paragraph).join('\n\n');
  if (body.length > maxChars) body = body.slice(0, maxChars - 1).trimEnd() + '…';
  return `[Extractive summary; no model used]\n${body}`;
}

async function summarize(text, source) {
  const endpoint = process.env.SAMPAN_SUMMARY_ENDPOINT;
  const model = process.env.SAMPAN_SUMMARY_MODEL;
  if (!endpoint || !model) return extractiveSummary(text);
  const url = endpoint.replace(/\/$/, '') + '/chat/completions';
  const headers = { 'content-type': 'application/json' };
  if (process.env.SAMPAN_SUMMARY_API_KEY) headers.authorization = `Bearer ${process.env.SAMPAN_SUMMARY_API_KEY}`;
  const response = await fetch(url, { method: 'POST', headers, signal: AbortSignal.timeout(180_000), body: JSON.stringify({
    model, temperature: 0.2, messages: [
      { role: 'system', content: 'Summarize the supplied source faithfully. State the central claim, key points, evidence, and caveats. Do not invent facts.' },
      { role: 'user', content: `Source: ${source}\n\n${text}` }
    ]
  }) });
  if (!response.ok) throw new Error(`Summary endpoint returned HTTP ${response.status}: ${(await response.text()).slice(0, 500)}`);
  const result = await response.json();
  const summary = result.choices?.[0]?.message?.content?.trim();
  if (!summary) throw new Error('Summary endpoint returned no message content');
  return `[Local model summary: ${model}]\n${summary}`;
}

async function listSources(client, options) {
  const sources = []; let cursor = 0;
  do {
    const page = await client.call('list_documents', { folders: options.folders, extensions: options.extensions, include_system: true, limit: Math.min(options.pageSize, options.maxFiles - sources.length), cursor });
    for (const item of page.items ?? []) sources.push({ path: item.path, stamp: item.stamp, size: item.size ?? 0, modified: item.modified ?? 0 });
    if (sources.length >= options.maxFiles || page.next_cursor === undefined) break;
    cursor = page.next_cursor;
  } while (true);
  return sources;
}

async function readItem(client, taskId, item, options) {
  const source = item.path; let offset = 0, expectedVersion = '', persisted = Number(item.next_offset ?? 0), version = '';
  let cut = false, fullText = '';
  while (true) {
    let part;
    try { part = await client.call('read_file_text', { path: source, offset, ...(expectedVersion ? { expected_version: expectedVersion } : {}), max_chars: options.chunkChars }); }
    catch (error) {
      if (String(error).includes('source_changed') && offset > 0) {
        offset = 0; expectedVersion = ''; fullText = '';
        continue;
      }
      throw error;
    }
    version = part.source_version;
    if (!version) throw new Error('read_file_text omitted source_version');
    if (expectedVersion && expectedVersion !== version) {
      offset = 0; expectedVersion = ''; fullText = ''; continue;
    }
    expectedVersion = version;
    if (offset === 0 && item.source_version && item.source_version !== version) {
      // Explicitly reset the stale ledger version before advancing again.
      await client.call('reading_task_checkpoint', { task_id: taskId, path: source, source_version: version, next_offset: 0, finished: false, cut: false });
      persisted = 0;
    }
    fullText += part.text ?? '';
    offset = part.next_offset ?? (Number(part.offset ?? 0) + String(part.text ?? '').length);
    cut ||= !!part.cut;
    if (fullText.length > options.maxCharsPerFile) { cut = true; break; }
    const finished = part.next_offset === undefined;
    if (offset >= persisted) await client.call('reading_task_checkpoint', { task_id: taskId, path: source, source_version: version, next_offset: offset, finished, cut });
    if (cut || finished) break;
  }
  if (cut) {
    if (offset >= persisted) await client.call('reading_task_checkpoint', { task_id: taskId, path: source, source_version: version, next_offset: offset, finished: true, cut: true });
    return { complete: false, chars: fullText.length };
  }
  const summary = await summarize(fullText, source);
  await client.call('reading_task_checkpoint', { task_id: taskId, path: source, source_version: version, next_offset: offset, finished: true, cut: false, summary });
  return { complete: true, chars: fullText.length, summary_method: summary.startsWith('[Local model') ? 'local_model' : 'extractive' };
}

export async function run(options) {
  if (!options.folders.length) throw new Error('Specify at least one --folder to bound the read scope');
  if (!options.mcp) throw new Error('Pass --mcp or set SAMPAN_MCP_PATH');
  const client = new McpClient(options.mcp, options.mcpArgs);
  try {
    await client.initialize();
    let taskId = options.taskId;
    if (!taskId) {
      const sources = await listSources(client, options);
      if (!sources.length) { console.log(JSON.stringify({ task_id: null, files: 0, message: 'No readable documents matched the requested scope.' }, null, 2)); return; }
      const started = await client.call('reading_task_start', { title: options.title, paths: sources.map(x => x.path) });
      taskId = started.task_id;
    }
    let status = await client.call('reading_task_status', { task_id: taskId });
    const outcomes = [];
    for (let item of status.items ?? []) {
      if (item.status === 'done' && item.summary) continue;
      if (item.status === 'failed' || item.status === 'incomplete') {
        await client.call('reading_task_retry', { task_id: taskId, path: item.path });
        item = { ...item, status: 'retry', next_offset: 0, source_version: '' };
      }
      try { outcomes.push({ path: item.path, ...(await readItem(client, taskId, item, options)) }); }
      catch (error) {
        const version = item.source_version || 'read-error';
        try { await client.call('reading_task_checkpoint', { task_id: taskId, path: item.path, source_version: version, next_offset: Number(item.next_offset ?? 0), finished: true, cut: true, error: String(error).slice(0, 1500) }); } catch {}
        outcomes.push({ path: item.path, complete: false, error: String(error) });
      }
    }
    const final = await client.call('reading_task_status', { task_id: taskId });
    console.log(JSON.stringify({ task_id: taskId, status: final.status, files: outcomes.length, outcomes }, null, 2));
  } finally { client.close(); }
}

if (process.argv[1] && import.meta.url === pathToFileURL(path.resolve(process.argv[1])).href) {
  try {
    const options = parseArgs(process.argv.slice(2));
    if (options.help) console.log(help());
    else await run(options);
  } catch (error) { console.error(error?.stack ?? error); process.exitCode = 1; }
}
