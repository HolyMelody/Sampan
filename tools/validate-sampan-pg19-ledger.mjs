import fs from 'node:fs';
import path from 'node:path';
import {spawn} from 'node:child_process';
import readline from 'node:readline';
const bin=path.resolve(process.argv[2]||'build/ai-search/release');
const folder=path.resolve(process.argv[3]||'build/ai-search/real-library/pg19-sample/books');
if(!fs.existsSync(path.join(bin,'Sampan.exe'))||!fs.existsSync(folder))throw Error('Provide current Sampan binaries and the PG-19 corpus');
const run=path.resolve('build/ai-search/validation-runs','ledger-'+Date.now()+'-'+process.pid);
const profile=path.join(run,'profile');fs.mkdirSync(profile,{recursive:true});
fs.writeFileSync(path.join(profile,'settings.ini'),'[Index]\nFolders='+folder.replaceAll('\\','/')+'\n\n[Ai]\nEnabled=true\n');
const env={...process.env,SAMPAN_HOME:profile,SAMPAN_INSTANCE:'ledger-'+process.pid,PATH:bin+';D:/Qt/6.10.3/msvc2022_64/bin;C:/Windows/System32;C:/Windows'};
const host=spawn(path.join(bin,'Sampan.exe'),['--hide'],{cwd:bin,env,windowsHide:true,stdio:['ignore','ignore',fs.openSync(path.join(run,'host.log'),'w')]});
let relay,seq=0;const pending=new Map();const evidence={run,profile,folder,bin,hostPid:host.pid};
const delay=ms=>new Promise(resolve=>setTimeout(resolve,ms));
function ask(method,params={}){return new Promise((resolve,reject)=>{const id=++seq;const timer=setTimeout(()=>{pending.delete(id);reject(Error('timeout '+method));},45000);pending.set(id,v=>{clearTimeout(timer);pending.delete(id);resolve(v)});relay.stdin.write(JSON.stringify({jsonrpc:'2.0',id,method,params})+'\n');});}
async function call(name,args={}){
  const r=await ask('tools/call',{name,arguments:args});
  if(r.error)throw Error(JSON.stringify(r));
  if(r.result?.structuredContent)return r.result.structuredContent;
  const text=r.result?.content?.find(x=>x.type==='text')?.text??'';
  try{return JSON.parse(text)}catch{return {text,isError:!!r.result?.isError}};
}
try{
  relay=spawn(path.join(bin,'SampanMcp.exe'),[],{cwd:bin,env,windowsHide:true,stdio:['pipe','pipe','ignore']});
  readline.createInterface({input:relay.stdout}).on('line',line=>{try{const v=JSON.parse(line);if(v.id)pending.get(v.id)?.(v)}catch{}});
  evidence.initialize=await ask('initialize',{protocolVersion:'2025-11-25',capabilities:{},clientInfo:{name:'Sampan reading ledger validation',version:'1'}});
  relay.stdin.write(JSON.stringify({jsonrpc:'2.0',method:'notifications/initialized'})+'\n');
  let ready=false;
  for(let i=0;i<240;i++){
    evidence.index=await call('index_status');const c=evidence.index.content_index||{};
    if(c.files>=180&&c.pending===0&&!c.reading&&evidence.index.index?.state==='ready'){ready=true;break;}
    await delay(500);
  }
  if(!ready)throw Error('index not ready: '+JSON.stringify(evidence.index));
  evidence.documents=await call('list_documents',{folders:[folder],extensions:['txt'],include_system:true,limit:20});
  const paths=evidence.documents.items?.slice(0,3).map(x=>x.path)||[];
  if(!paths.length)throw Error('list_documents returned no paths: '+JSON.stringify(evidence.documents));
  const taskId='pg19-read-'+process.pid;
  evidence.start=await call('reading_task_start',{task_id:taskId,title:'PG-19 batch-read validation',paths});
  evidence.reads=[];
  for(let i=0;i<paths.length;i++){
    const path=paths[i];let offset=0,version='',parts=0,last;
    do{
      last=await call('read_file_text',{path,offset,max_chars:30000,...(version?{expected_version:version}:{})});
      if(last.isError||!last.source_version||!Number.isInteger(last.chars))throw Error('read_file_text failed: '+JSON.stringify(last));
      version=last.source_version;parts++;
      const finished=last.next_offset===undefined&&!last.cut;
      const checkpoint={task_id:taskId,path,source_version:version,next_offset:last.next_offset??last.chars,finished,cut:!!last.cut};
      if(finished)checkpoint.summary='Validation-only summary submitted by the client for '+path.split(/[\\/]/).pop();
      const saved=await call('reading_task_checkpoint',checkpoint);
      if(saved.isError)throw Error('reading_task_checkpoint failed: '+JSON.stringify(saved));
      if(last.next_offset===undefined)break;
      offset=last.next_offset;
    }while(parts<1000);
    if(!last||last.cut||last.next_offset!==undefined)throw Error('read did not complete within limits: '+path);
    evidence.reads.push({path,parts,chars:last.chars,source_version:version,summary_submitted:true});
  }
  evidence.status=await call('reading_task_status',{task_id:taskId});
  evidence.list=await call('reading_tasks',{limit:10});
  if(evidence.status.visible_files!==paths.length)throw Error('started task is not visible to same caller: '+JSON.stringify({paths,status:evidence.status}));
  evidence.ok=true;
}catch(e){evidence.error=String(e);process.exitCode=1;}
finally{
  if(relay){relay.stdin.end();await delay(250);if(relay.exitCode===null)relay.kill();}
  try{spawn(path.join(bin,'Sampan.exe'),['--quit','--wait-save'],{cwd:bin,env,windowsHide:true,stdio:'ignore'}).once('error',()=>{});}catch{}
  await delay(800);if(host.exitCode===null)host.kill();
  fs.writeFileSync(path.join(run,'evidence.json'),JSON.stringify(evidence,null,2));
  console.log(JSON.stringify(evidence,null,2));
}
