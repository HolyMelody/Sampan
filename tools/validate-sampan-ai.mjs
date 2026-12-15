import fs from 'node:fs';
import path from 'node:path';
import {spawn,execFileSync} from 'node:child_process';
import readline from 'node:readline';
import {performance} from 'node:perf_hooks';
if(process.argv[2])process.env.SAMPAN_TEST_BIN=path.resolve(process.argv[2]);
const root=process.cwd().split(path.sep).join('/'), base=root+'/build/ai-search';
const run=base+'/validation-runs/'+Date.now()+'-'+process.pid, corpus=run+'/corpus';
const profile=path.resolve(process.env.SAMPAN_TEST_PROFILE||run+'/profile');
if(fs.existsSync(profile))throw Error('Test profile must be a new directory: '+profile);
fs.mkdirSync(corpus+'/excluded',{recursive:true});fs.mkdirSync(profile,{recursive:true});
let bytes=0;for(let n=0;n<1000;n++){const s=Array.from({length:140},(_,i)=>`chapter ${n} paragraph ${i}: local search supports evidence and source attribution. 本地内容检索帮助开发和阅读。 ${n===417&&i===71?'sampan_unique_anchor':''}`).join('\n');fs.writeFileSync(corpus+`/book-${n}.md`,s);bytes+=Buffer.byteLength(s);}
fs.writeFileSync(corpus+'/excluded/private.md','sampan_unique_anchor private');
// Self-authored EPUB: manifest order is reversed; spine defines reading order.
fs.writeFileSync(corpus+'/sample.epub',Buffer.from('UEsDBBQAAAAAAEAVj11vYassFAAAABQAAAAIAAAAbWltZXR5cGVhcHBsaWNhdGlvbi9lcHViK3ppcFBLAwQUAAAAAABAFY9dG55o4tgAAADYAAAAFgAAAE1FVEEtSU5GL2NvbnRhaW5lci54bWw8P3htbCB2ZXJzaW9uPSIxLjAiPz48Y29udGFpbmVyIHhtbG5zPSJ1cm46b2FzaXM6bmFtZXM6dGM6b3BlbmRvY3VtZW50OnhtbG5zOmNvbnRhaW5lciIgdmVyc2lvbj0iMS4wIj48cm9vdGZpbGVzPjxyb290ZmlsZSBmdWxsLXBhdGg9Ik9QUy9ib29rLm9wZiIgbWVkaWEtdHlwZT0iYXBwbGljYXRpb24vb2VicHMtcGFja2FnZSt4bWwiLz48L3Jvb3RmaWxlcz48L2NvbnRhaW5lcj5QSwMEFAAAAAAAQBWPXaQvavobAQAAGwEAAAwAAABPUFMvYm9vay5vcGY8cGFja2FnZSB4bWxucz0iaHR0cDovL3d3dy5pZHBmLm9yZy8yMDA3L29wZiIgdmVyc2lvbj0iMy4wIj48bWFuaWZlc3Q+PGl0ZW0gaWQ9ImIiIGhyZWY9InNlY29uZC54aHRtbCIgbWVkaWEtdHlwZT0iYXBwbGljYXRpb24veGh0bWwreG1sIi8+PGl0ZW0gaWQ9ImEiIGhyZWY9ImZpcnN0LnhodG1sIiBtZWRpYS10eXBlPSJhcHBsaWNhdGlvbi94aHRtbCt4bWwiLz48L21hbmlmZXN0PjxzcGluZT48aXRlbXJlZiBpZHJlZj0iYSIvPjxpdGVtcmVmIGlkcmVmPSJiIi8+PC9zcGluZT48L3BhY2thZ2U+UEsDBBQAAAAAAEAVj10uGls6hAAAAIQAAAAPAAAAT1BTL2ZpcnN0LnhodG1sPGh0bWwgeG1sbnM9Imh0dHA6Ly93d3cudzMub3JnLzE5OTkveGh0bWwiPjxoZWFkPjx0aXRsZT5IaWRkZW4gdGl0bGU8L3RpdGxlPjwvaGVhZD48Ym9keT48cD5maXJzdCBjaGFwdGVyIGV2aWRlbmNlPC9wPjwvYm9keT48L2h0bWw+UEsDBBQAAAAAAEAVj134eNmbXwAAAF8AAAAQAAAAT1BTL3NlY29uZC54aHRtbDxodG1sIHhtbG5zPSJodHRwOi8vd3d3LnczLm9yZy8xOTk5L3hodG1sIj48Ym9keT48cD5zZWNvbmQgY2hhcHRlciBjb25jbHVzaW9uPC9wPjwvYm9keT48L2h0bWw+UEsBAhQAFAAAAAAAQBWPXW9hqywUAAAAFAAAAAgAAAAAAAAAAAAAAIABAAAAAG1pbWV0eXBlUEsBAhQAFAAAAAAAQBWPXRueaOLYAAAA2AAAABYAAAAAAAAAAAAAAIABOgAAAE1FVEEtSU5GL2NvbnRhaW5lci54bWxQSwECFAAUAAAAAABAFY9dpC9q+hsBAAAbAQAADAAAAAAAAAAAAAAAgAFGAQAAT1BTL2Jvb2sub3BmUEsBAhQAFAAAAAAAQBWPXS4aWzqEAAAAhAAAAA8AAAAAAAAAAAAAAIABiwIAAE9QUy9maXJzdC54aHRtbFBLAQIUABQAAAAAAEAVj134eNmbXwAAAF8AAAAQAAAAAAAAAAAAAACAATwDAABPUFMvc2Vjb25kLnhodG1sUEsFBgAAAAAFAAUALwEAAMkDAAAAAA==','base64'));
fs.writeFileSync(profile+'/settings.ini',`Hotkey=Ctrl+Alt+Shift+F12
[Index]
Folders=${corpus}
[Ai]
Enabled=true
ExcludedFolders=${corpus}/excluded
`);
const env={...process.env,SAMPAN_HOME:profile,SAMPAN_INSTANCE:'ai-validation-'+process.pid,PATH:process.env.SAMPAN_TEST_BIN?'C:/Windows/System32;C:/Windows;C:/Program Files/PowerShell/7':'D:/Qt/6.10.3/msvc2022_64/bin;'+process.env.PATH};
const bin=process.env.SAMPAN_TEST_BIN||base+'/release', host=spawn(bin+'/Sampan.exe',['--hide'],{env,windowsHide:true,stdio:['ignore','ignore',fs.openSync(run+'/host.log','w')]});
let relay, seq=0; const pending=new Map(), evidence={files:1002,bytes,run,profile,hostPid:host.pid,queries:[]};
const delay=ms=>new Promise(r=>setTimeout(r,ms));
function ask(method,params={}){return new Promise((resolve,reject)=>{const id=++seq;const timer=setTimeout(()=>{pending.delete(id);reject(Error('timeout '+method));},45000);pending.set(id,v=>{clearTimeout(timer);pending.delete(id);resolve(v)});relay.stdin.write(JSON.stringify({jsonrpc:'2.0',id,method,params})+'\n');});}
const call=async(name,args={})=>{const r=await ask('tools/call',{name,arguments:args});if(r.error)throw Error(JSON.stringify(r));const v=r.result?.structuredContent??JSON.parse(r.result.content.find(x=>x.type==='text').text);return {raw:r.result,value:v};};
const begin=performance.now();
try{
await delay(1800);
relay=spawn(bin+'/SampanMcp.exe',[],{env,windowsHide:true,stdio:['pipe','pipe',fs.openSync(run+'/relay.log','w')]});
readline.createInterface({input:relay.stdout}).on('line',line=>{try{const v=JSON.parse(line);if(v.id)pending.get(v.id)?.(v);}catch{}});
evidence.initialize=await ask('initialize',{protocolVersion:'2025-11-25',capabilities:{},clientInfo:{name:'Sampan validation',version:'1'}});
relay.stdin.write(JSON.stringify({jsonrpc:'2.0',method:'notifications/initialized'})+'\n');
evidence.tools=(await ask('tools/list')).result.tools.map(t=>t.name);
if(evidence.initialize.result.serverInfo.name!=='sampan')throw Error('wrong host identity');
if(evidence.tools.some(n=>['open_item','change_settings','take_screenshot'].includes(n)))throw Error('write tool exposed');
let ready=false;
for(let n=0;n<120;n++){const s=(await call('index_status')).value;evidence.status=s;if(s.index?.state==='ready'&&s.content_index?.pending===0&&!s.content_index.reading&&s.content_index.files>=1000){ready=true;break;}await delay(500);}
if(!ready) throw Error("content indexing not ready");
evidence.preparation_ms=performance.now()-begin;
for(const q of ['sampan_unique_anchor','本地内容检索','nonexistent_887122','sampan_unique_anchor']){const t=performance.now();const r=await call('search_content',{query:q,folders:[corpus],extensions:['md'],limit:20,timeout_ms:10000});evidence.queries.push({query:q,roundtrip_ms:performance.now()-t,...r.value});if(q==='sampan_unique_anchor'&&r.value.returned!==1)throw Error('policy or anchor failed '+JSON.stringify(r));}
const file=corpus+'/book-417.md';const first=(await call('read_file_text',{path:file,max_chars:1000})).value;const second=(await call('read_file_text',{path:file,offset:first.next_offset,expected_version:first.source_version,max_chars:1000})).value;
if(!first.source_version||second.offset!==first.next_offset)throw Error('continuation failed');
fs.appendFileSync(file,'\nchanged');const changed=await ask('tools/call',{name:'read_file_text',arguments:{path:file,offset:first.next_offset,expected_version:first.source_version,max_chars:1000}});
if(!JSON.stringify(changed).includes('source_changed'))throw Error('version change not rejected');
const epub=(await call('read_file_text',{path:corpus+'/sample.epub',max_chars:1000})).value; if(!epub.text.includes('first chapter')||!epub.text.includes('second chapter')) throw Error('EPUB subprocess extraction failed'); evidence.epub={cut:epub.cut,text:epub.text};
evidence.read={version:first.source_version,next_offset:first.next_offset,continued:second.offset,change_rejected:true};
evidence.resources=execFileSync('pwsh',['-NoProfile','-Command',`Get-Process -Id ${host.pid} | Select-Object Id,CPU,WorkingSet64,PrivateMemorySize64,PeakWorkingSet64 | ConvertTo-Json -Compress`],{encoding:'utf8'}).trim();
evidence.ok=true;
}catch(e){evidence.error=String(e);process.exitCode=1;}finally{
if(relay){relay.stdin.end();await delay(300);if(relay.exitCode===null)relay.kill();}
try{execFileSync(bin+'/Sampan.exe',['--quit','--wait-save'],{env,windowsHide:true,timeout:20000});}catch(e){evidence.cleanup_warning=String(e);process.exitCode=1;}
await delay(500);if(host.exitCode===null)host.kill();
fs.writeFileSync(run+'/integration.json',JSON.stringify(evidence,null,2));
fs.writeFileSync(base+'/integration.json',JSON.stringify(evidence,null,2));
console.log(JSON.stringify({ok:evidence.ok,error:evidence.error,cleanup_warning:evidence.cleanup_warning,run,preparation_ms:evidence.preparation_ms,resources:evidence.resources,status:evidence.status},null,2));
}
