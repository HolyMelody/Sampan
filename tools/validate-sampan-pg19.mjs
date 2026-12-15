import fs from 'node:fs';
import path from 'node:path';
import {spawn} from 'node:child_process';
import readline from 'node:readline';
import {performance} from 'node:perf_hooks';

const bin=path.resolve(process.argv[2]||'dist/ai-search/Sampan-complete-preview-20261215');
const folder=path.resolve(process.argv[3]||'build/ai-search/real-library/pg19-sample/books');
if(!fs.existsSync(path.join(bin,'Sampan.exe'))||!fs.existsSync(folder))throw Error('Provide a package directory and existing book folder');
const run=path.resolve('build/ai-search/validation-runs','pg19-'+Date.now()+'-'+process.pid);
const profile=path.join(run,'profile');fs.mkdirSync(profile,{recursive:true});
fs.writeFileSync(path.join(profile,'settings.ini'),'[Index]\nFolders='+folder.replaceAll('\\','/')+'\n\n[Ai]\nEnabled=true\n');
const env={...process.env,SAMPAN_HOME:profile,SAMPAN_INSTANCE:'pg19-'+process.pid,PATH:bin+';C:/Windows/System32;C:/Windows'};
const host=spawn(path.join(bin,'Sampan.exe'),['--hide'],{cwd:bin,env,windowsHide:true,stdio:['ignore','ignore',fs.openSync(path.join(run,'host.log'),'w')]});
let relay,seq=0;const pending=new Map(),evidence={run,profile,folder,bin,hostPid:host.pid};
const delay=ms=>new Promise(resolve=>setTimeout(resolve,ms));
function ask(method,params={}){return new Promise((resolve,reject)=>{const id=++seq;const timer=setTimeout(()=>{pending.delete(id);reject(Error('timeout '+method));},45000);pending.set(id,v=>{clearTimeout(timer);pending.delete(id);resolve(v)});relay.stdin.write(JSON.stringify({jsonrpc:'2.0',id,method,params})+'\n');});}
async function call(name,args={}){const r=await ask('tools/call',{name,arguments:args});if(r.error)throw Error(JSON.stringify(r));return r.result?.structuredContent??JSON.parse(r.result.content.find(x=>x.type==='text').text);}
const started=performance.now();
try{
  relay=spawn(path.join(bin,'SampanMcp.exe'),[],{cwd:bin,env,windowsHide:true,stdio:['pipe','pipe',fs.openSync(path.join(run,'relay.log'),'w')]});
  readline.createInterface({input:relay.stdout}).on('line',line=>{try{const v=JSON.parse(line);if(v.id)pending.get(v.id)?.(v)}catch{}});
  evidence.initialize=await ask('initialize',{protocolVersion:'2025-11-25',capabilities:{},clientInfo:{name:'Sampan PG-19 validation',version:'1'}});
  if(evidence.initialize.result.serverInfo.name!=='sampan')throw Error('wrong MCP host');
  relay.stdin.write(JSON.stringify({jsonrpc:'2.0',method:'notifications/initialized'})+'\n');
  // The relay is allowed to start before the Sampan host. Its first list can
  // therefore contain only bootstrap/status tools; refresh after connection.
  evidence.tools_initial=(await ask('tools/list')).result.tools.map(t=>t.name);
  let ready=false;
  for(let i=0;i<1200;i++){
    evidence.status=await call('index_status');
    const c=evidence.status.content_index||{};
    if(c.files>=180&&c.pending===0&&!c.reading&&evidence.status.index?.state==='ready'){ready=true;break;}
    await delay(500);
  }
  if(!ready)throw Error('content index timeout: '+JSON.stringify(evidence.status));
  evidence.index_ready_ms=performance.now()-started;
  evidence.tools=(await ask('tools/list')).result.tools.map(t=>t.name);
  evidence.documents_filtered=await call('list_documents',{folders:[folder],extensions:['txt'],include_system:true,limit:20});
  evidence.documents=await call('list_documents',{include_system:true,extensions:['txt'],limit:20});
  evidence.search=await call('search_content',{query:'POEMS ON VARIOUS SUBJECTS, RELIGIOUS AND MORAL',folders:[folder],extensions:['txt'],limit:10,timeout_ms:30000});
  if(!evidence.search.returned||!evidence.search.items?.some(r=>r.path.toLowerCase().endsWith('000409.txt')))throw Error('real book anchor not found: '+JSON.stringify(evidence.search));
  evidence.semantic=await call('semantic_status');
  evidence.ocr=await call('ocr_status');
  evidence.ok=true;
}catch(e){evidence.error=String(e);process.exitCode=1;}
finally{
  if(relay){relay.stdin.end();await delay(250);if(relay.exitCode===null)relay.kill();}
  try{spawn(path.join(bin,'Sampan.exe'),['--quit','--wait-save'],{cwd:bin,env,windowsHide:true,stdio:'ignore'}).once('error',()=>{});}catch{}
  await delay(800);if(host.exitCode===null)host.kill();
  fs.writeFileSync(path.join(run,'evidence.json'),JSON.stringify(evidence,null,2));
  console.log(JSON.stringify({ok:evidence.ok,error:evidence.error,run,index_ready_ms:evidence.index_ready_ms,documents:evidence.documents?.total,search:evidence.search,semantic:evidence.semantic,ocr:evidence.ocr},null,2));
}
