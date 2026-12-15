import test from 'node:test';
import assert from 'node:assert/strict';
import { spawnSync } from 'node:child_process';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

const root = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..');
const reader = path.join(root, 'tools', 'sampan-read-library.mjs');

test('batch reader pages chunks, checkpoints them, and stores a labeled extractive summary', () => {
  const mock = String.raw`
const readline=require('node:readline');
const source='C:\\SampanTest\\Library\\book.md';
const text='A first paragraph about evidence and source attribution.\n\nA second paragraph explains durable reading progress.';
const version='source-v1'; let task=null; const checkpoints=[];
function reply(id,result){process.stdout.write(JSON.stringify({jsonrpc:'2.0',id,result})+'\n')}
readline.createInterface({input:process.stdin}).on('line',line=>{
 const m=JSON.parse(line); if(m.id===undefined)return;
 if(m.method==='initialize')return reply(m.id,{serverInfo:{name:'sampan'}});
 if(m.method!=='tools/call')return reply(m.id,{});
 const {name,arguments:a={}}=m.params; let value={};
 if(name==='list_documents')value={items:[{path:source,stamp:1,size:text.length,modified:1}]};
 else if(name==='reading_task_start'){task={task_id:'test-task',status:'running',items:[{path:source,status:'pending',next_offset:0,source_version:''}]};value={task_id:task.task_id}}
 else if(name==='reading_task_status')value=task;
 else if(name==='read_file_text'){const start=a.offset||0,end=Math.min(text.length,start+a.max_chars);value={path:source,source_version:version,offset:start,text:text.slice(start,end),chars:text.length,cut:false};if(end<text.length)value.next_offset=end}
 else if(name==='reading_task_checkpoint'){checkpoints.push(a.next_offset);const item=task.items[0];Object.assign(item,{status:a.finished?'done':'reading',next_offset:a.next_offset,source_version:a.source_version,summary:a.summary||''});if(a.summary)task.status='complete';value={task_id:task.task_id,item_status:item.status,summary_saved:!!a.summary}}
 else throw new Error('unexpected tool '+name);
 reply(m.id,{structuredContent:value,content:[{type:'text',text:JSON.stringify(value)}],isError:false});
});
process.on('exit',()=>process.stderr.write('checkpoints='+JSON.stringify(checkpoints)));
`;
  const result = spawnSync(process.execPath, [reader, '--mcp', process.execPath, '--mcp-arg', '-e', '--mcp-arg', mock,
    '--folder', 'C:\SampanTest\Library', '--extension', 'md', '--chunk-chars', '12', '--max-files', '2'],
  { cwd: root, encoding: 'utf8', timeout: 30_000, env: { ...process.env, SAMPAN_SUMMARY_ENDPOINT: '', SAMPAN_SUMMARY_MODEL: '' } });
  assert.equal(result.status, 0, result.stderr);
  const output = JSON.parse(result.stdout);
  assert.equal(output.task_id, 'test-task');
  assert.equal(output.status, 'complete');
  assert.equal(output.outcomes[0].complete, true);
  assert.ok(output.outcomes[0].chars > 12, 'sample should span multiple read chunks');
  assert.equal(output.outcomes[0].summary_method, 'extractive');
});
