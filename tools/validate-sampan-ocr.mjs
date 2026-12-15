import fs from 'node:fs';
import path from 'node:path';
import {spawn,execFileSync} from 'node:child_process';
import readline from 'node:readline';
import {performance} from 'node:perf_hooks';

const root=process.cwd().split(path.sep).join('/');
const bin=path.resolve(process.env.SAMPAN_TEST_BIN||root+'/dist/ai-search/Sampan-complete-preview-20261215');
const taskRoot=path.resolve(process.env.SAMPAN_OCR_VALIDATION_DIR||root+'/build/ai-search/ocr-validation-runs');
const run=taskRoot+'/'+new Date().toISOString().replaceAll(':','-')+'-'+process.pid;
const profile=run+'/profile', corpus=run+'/corpus', evidencePath=root+'/docs/validation/ai-search/ocr-e2e.json';
if(fs.existsSync(run))throw Error('Validation run folder must be new: '+run);
fs.mkdirSync(profile,{recursive:true});fs.mkdirSync(corpus+'/excluded',{recursive:true});
const delay=ms=>new Promise(resolve=>setTimeout(resolve,ms));
const png=corpus+'/scanned-image.png', jpeg=corpus+'/pdf-page.jpg', pdf=corpus+'/scanned-document.pdf';

// Draw high-contrast fixture pages using Windows GDI+ only.
const drawing=[
  "Add-Type -AssemblyName System.Drawing",
  "$ErrorActionPreference='Stop'",
  "$pngPath='"+png.replaceAll("'","''")+"'",
  "$jpgPath='"+jpeg.replaceAll("'","''")+"'",
  "$bitmap=New-Object System.Drawing.Bitmap 1800,800",
  "$graphics=[System.Drawing.Graphics]::FromImage($bitmap)",
  "$graphics.Clear([System.Drawing.Color]::White)",
  "$graphics.TextRenderingHint=[System.Drawing.Text.TextRenderingHint]::AntiAliasGridFit",
  "$font=New-Object System.Drawing.Font('Arial',84,[System.Drawing.FontStyle]::Bold,[System.Drawing.GraphicsUnit]::Pixel)",
  "$brush=New-Object System.Drawing.SolidBrush([System.Drawing.Color]::Black)",
  "$graphics.DrawString('SAMPAN IMAGE ZEPHYR 7319',$font,$brush,70,220)",
  "$graphics.DrawString('OCR VALIDATION SAMPLE',$font,$brush,70,380)",
  "$bitmap.Save($pngPath,[System.Drawing.Imaging.ImageFormat]::Png)",
  "$graphics.Clear([System.Drawing.Color]::White)",
  "$graphics.DrawString('SAMPAN PDF QUARTZ 8426',$font,$brush,70,220)",
  "$graphics.DrawString('SCANNED PAGE SAMPLE',$font,$brush,70,380)",
  "$bitmap.Save($jpgPath,[System.Drawing.Imaging.ImageFormat]::Jpeg)",
  "$brush.Dispose();$font.Dispose();$graphics.Dispose();$bitmap.Dispose()"
].join('\n');
execFileSync('pwsh',['-NoProfile','-Command',drawing],{stdio:'ignore'});

// Wrap the JPEG as an image XObject. There are no PDF text operators, so OCR
// hits prove recognition of the raster page rather than embedded text.
const jpg=fs.readFileSync(jpeg), objects=[];
objects.push(Buffer.from('<< /Type /Catalog /Pages 2 0 R >>','ascii'));
objects.push(Buffer.from('<< /Type /Pages /Kids [3 0 R] /Count 1 >>','ascii'));
objects.push(Buffer.from('<< /Type /Page /Parent 2 0 R /MediaBox [0 0 595 842] /Resources << /XObject << /Im0 4 0 R >> >> /Contents 5 0 R >>','ascii'));
objects.push(Buffer.concat([Buffer.from('<< /Type /XObject /Subtype /Image /Width 1800 /Height 800 /ColorSpace /DeviceRGB /BitsPerComponent 8 /Filter /DCTDecode /Length '+jpg.length+' >>\nstream\n','ascii'),jpg,Buffer.from('\nendstream','ascii')]));
const content=Buffer.from('q\n595 0 0 264 0 289 cm\n/Im0 Do\nQ\n','ascii');
objects.push(Buffer.concat([Buffer.from('<< /Length '+content.length+' >>\nstream\n','ascii'),content,Buffer.from('endstream','ascii')]));
const chunks=[Buffer.from('%PDF-1.4\n%\xE2\xE3\xCF\xD3\n','binary')],offsets=[0];let offset=chunks[0].length;
for(let i=0;i<objects.length;i++){offsets.push(offset);const chunk=Buffer.concat([Buffer.from((i+1)+' 0 obj\n','ascii'),objects[i],Buffer.from('\nendobj\n','ascii')]);chunks.push(chunk);offset+=chunk.length;}
const xref=offset;let trailer='xref\n0 '+(objects.length+1)+'\n0000000000 65535 f \n';
for(let i=1;i<offsets.length;i++)trailer+=String(offsets[i]).padStart(10,'0')+' 00000 n \n';
trailer+='trailer\n<< /Size '+(objects.length+1)+' /Root 1 0 R >>\nstartxref\n'+xref+'\n%%EOF\n';chunks.push(Buffer.from(trailer,'ascii'));fs.writeFileSync(pdf,Buffer.concat(chunks));

// QSettings treats backslashes in INI values as escapes (for example, `\W`
// loses the separator). Store Windows paths with forward slashes.
const configuredCorpus=corpus.split(path.sep).join('/');
fs.writeFileSync(profile+'/settings.ini','Hotkey=Ctrl+Alt+Shift+F12\n[Index]\nFolders='+configuredCorpus+'\n[Ai]\nEnabled=true\n');
const env={...process.env,SAMPAN_HOME:profile,SAMPAN_INSTANCE:'ocr-validation-'+process.pid,PATH:bin+';'+process.env.PATH};
const host=spawn(bin+'/Sampan.exe',['--hide'],{env,windowsHide:true,stdio:['ignore','ignore',fs.openSync(run+'/host.log','w')]});
let relay;const pending=new Map();let seq=0;
function ask(method,params={},timeout=30000){return new Promise((resolve,reject)=>{const id=++seq,timer=setTimeout(()=>{pending.delete(id);reject(Error('timeout: '+method));},timeout);pending.set(id,value=>{clearTimeout(timer);pending.delete(id);resolve(value);});relay.stdin.write(JSON.stringify({jsonrpc:'2.0',id,method,params})+'\n');});}
async function call(name,args={},timeout=30000){const response=await ask('tools/call',{name,arguments:args},timeout);if(response.error)throw Error(JSON.stringify(response.error));const result=response.result??{};let value=result.structuredContent;if(!value){const text=result.content?.find(item=>item.type==='text')?.text;if(text){try{value=JSON.parse(text);}catch{value={text};}}}return value??{};}
const evidence={run,profile,bin,fixtures:[{path:png,type:'png'},{path:pdf,type:'image-only-pdf'}],worker:bin+'/WinShunOcrSearch.exe',started_at:new Date().toISOString()};
try{
 await delay(1600);
 relay=spawn(bin+'/SampanMcp.exe',[],{env,windowsHide:true,stdio:['pipe','pipe',fs.openSync(run+'/relay.log','w') ]});
 readline.createInterface({input:relay.stdout}).on('line',line=>{try{const value=JSON.parse(line);if(value.id)pending.get(value.id)?.(value);}catch{}});
 evidence.initialize=await ask('initialize',{protocolVersion:'2025-11-25',capabilities:{},clientInfo:{name:'Sampan OCR validation',version:'1'}});
 relay.stdin.write(JSON.stringify({jsonrpc:'2.0',method:'notifications/initialized'})+'\n');
 evidence.tools=(await ask('tools/list')).result.tools.map(tool=>tool.name);
 evidence.ocr_tools=evidence.tools.filter(name=>name.includes('ocr'));
 if(evidence.initialize.result.serverInfo.name!=='sampan')throw Error('Unexpected MCP server identity');
 for(const name of ['scan_ocr','search_ocr','ocr_status'])if(!evidence.tools.includes(name))throw Error('Missing OCR tool: '+name);
 evidence.before=await call('ocr_status');
 // The MCP scan validates its target against the live file name index. The
 // test corpus is created just before launch, so wait for that specific folder
 // to appear instead of assuming the index is ready after a fixed startup delay.
 let folderInfo;
 for(let n=0;n<120;n++){
  folderInfo=await call('get_file_info',{path:corpus},10000);
  if(folderInfo.exists&&folderInfo.type==='folder'&&folderInfo.indexed)break;
  await delay(500);
 }
 evidence.folderInfo=folderInfo;
 if(!folderInfo?.exists||folderInfo.type!=='folder'||!folderInfo.indexed)throw Error('OCR corpus folder did not become indexed: '+JSON.stringify(folderInfo));
 const started=performance.now();
 evidence.scan=await call('scan_ocr',{folders:[corpus]},300000);
 evidence.scan_ms=performance.now()-started;
 if(evidence.scan.state!=='ready'||evidence.scan.checked<2||evidence.scan.indexed_pages<2)throw Error('OCR scan did not index both image and scanned PDF: '+JSON.stringify(evidence.scan));
 evidence.imageSearch=await call('search_ocr',{query:'ZEPHYR',filters:{folders:[corpus]}});
 evidence.pdfSearch=await call('search_ocr',{query:'QUARTZ',filters:{folders:[corpus]}});
 if(evidence.imageSearch.state!=='ready'||!evidence.imageSearch.hits?.some(hit=>hit.path.toLowerCase().endsWith('.png')))throw Error('Image OCR search missed ZEPHYR: '+JSON.stringify(evidence.imageSearch));
 if(evidence.pdfSearch.state!=='ready'||!evidence.pdfSearch.hits?.some(hit=>hit.path.toLowerCase().endsWith('.pdf')))throw Error('Scanned PDF OCR search missed QUARTZ: '+JSON.stringify(evidence.pdfSearch));
 evidence.after=await call('ocr_status');evidence.elapsed_ms=performance.now()-started;evidence.ok=true;
}catch(error){evidence.ok=false;evidence.error=String(error);process.exitCode=1;}
finally{
 if(relay){relay.stdin.end();await delay(250);if(relay.exitCode===null)relay.kill();}
 try{execFileSync(bin+'/Sampan.exe',['--quit','--wait-save'],{env,windowsHide:true,timeout:20000});}catch(error){evidence.cleanup_warning=String(error);process.exitCode=1;}
 await delay(400);if(host.exitCode===null)host.kill();
 evidence.finished_at=new Date().toISOString();
 fs.mkdirSync(path.dirname(evidencePath),{recursive:true});fs.writeFileSync(evidencePath,JSON.stringify(evidence,null,2));
 console.log(JSON.stringify({ok:evidence.ok,error:evidence.error,cleanup_warning:evidence.cleanup_warning,tools:evidence.ocr_tools,scan:evidence.scan,image_hits:evidence.imageSearch?.hits?.length,pdf_hits:evidence.pdfSearch?.hits?.length,evidence:evidencePath,run},null,2));
}
