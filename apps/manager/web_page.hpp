// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: 2026 OMOS contributors
//
// The web page the manager serves (docs/network.md section 5). One file with its style and script, nothing from elsewhere. Every name
// and text from the console goes into the page as text, never as HTML.
#pragma once

#include <string_view>

namespace omos::net {

constexpr std::string_view WEB_PAGE = R"PAGE(<!doctype html><html lang="en"><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1"><title>OMOS</title>
<style>
:root{color-scheme:dark}body{background:#050a06;color:#e6f2de;font:16px/1.45 system-ui,sans-serif;max-width:860px;margin:1.5em auto;padding:0 1em}
h1{color:#8be31f;margin:0}h2{color:#c9f58a;font-size:1.1em;margin:1.8em 0 .5em}.dim{color:#8fa58a}.bad{color:#ffb454}
table{width:100%;border-collapse:collapse}td,th{padding:.5em .4em;border-bottom:1px solid #24361f;text-align:left;vertical-align:top}
button,input{background:#0d1a0f;color:#c9f58a;border:1px solid #3c7a0c;border-radius:6px;padding:.45em .7em;font:inherit}
button:focus-visible,input:focus-visible{outline:2px solid #8be31f}button:disabled{opacity:.4}
td button{margin:0 .3em .3em 0;padding:.2em .6em}progress{width:100%;accent-color:#8be31f}
.box{border:1px solid #3c7a0c;border-radius:8px;padding:.7em 1em;margin:1em 0}
dialog{background:#0a140b;color:inherit;border:1px solid #8be31f;border-radius:10px;max-width:560px}dialog::backdrop{background:#000a}
.row{display:flex;gap:.6em;flex-wrap:wrap;align-items:center}.end{justify-content:flex-end;margin-top:1em}
</style>
<h1>OMOS</h1><div class="dim" id="about">Connecting...</div>
<div class="box" id="count" hidden><span id="left"></span> <button id="stay">Stay in OMOS</button></div>
<div class="box" id="work" hidden><div id="what"></div><progress id="bar" max="1"></progress><div class="dim">Do not turn the console off.</div></div>
<div class="box" id="result" role="status" hidden></div>
<h2>Banks</h2><table><thead><tr><th>Slot<th>Size<th>Name<th>Holds<th></tr></thead><tbody id="banks"></tbody></table>
<h2 id="add">Add a BIOS</h2>
<form id="form"><div class="row"><input type="file" id="file" required aria-label="BIOS file"><input id="name" maxlength="31" placeholder="Name" aria-label="Name"></div>
<div class="row" style="margin-top:.6em"><input id="sum" size="40" placeholder="SHA-256 (optional)" aria-label="SHA-256, optional"><button id="send">Send</button><button type="button" id="not" hidden>Cancel</button></div></form>
<progress id="sent" max="1" value="0" hidden></progress><p class="dim">Nothing is written until you have seen what changes and said yes.</p>
<dialog id="ask"><h2 id="question" style="margin-top:0"></h2><div id="lines"></div><div class="row end"><button id="no">No, change nothing</button><button id="yes"></button></div></dialog>
<script>
const $=id=>document.getElementById(id),size=n=>n>=1048576?n/1048576+' MB':n/1024+' KB';
let replace=0,seen=-1,first=true,busy='',upload=null;
function say(text,good){$('result').hidden=!text;$('result').textContent=text;$('result').className='box'+(good?'':' bad')}
async function post(path,args={}){
 const r=await fetch(path+'?'+new URLSearchParams(args),{method:'POST',headers:{'X-OMOS':'1'}});
 if(!r.ok)throw Error(await r.text());return r.json()}
const run=f=>async(...a)=>{try{await f(...a)}catch(e){say(e.message||'The console does not answer.',false)}load()};
// The console writes in capitals; here they are sentences. Names, in quotes, stay as they are.
const plain=t=>{t=t.split('"').map((p,i)=>i%2?p:p.toLowerCase().replace(/\b(omos|kb|mb|bios|eeprom|tsop)\b/g,w=>w.toUpperCase())).join('"');return t.replace(/^[a-z]/,c=>c.toUpperCase())};
function el(tag,text){const e=document.createElement(tag);if(text!==undefined)e.textContent=text;return e}
function confirmBox(question,lines,yes){return new Promise(done=>{
 $('question').textContent=question;$('lines').replaceChildren(...lines.map(l=>l instanceof Node?l:el('p',l)));$('yes').textContent=yes;$('yes').disabled=false;
 const d=$('ask');d.returnValue='';$('no').onclick=()=>d.close('no');$('yes').onclick=()=>d.close('yes');d.onclose=()=>done(d.returnValue==='yes');d.showModal();$('no').focus()})}
async function plan(p){
 while(!p.ready){
  const boxes=p.picks.map(b=>{const l=el('label'),c=el('input');c.type='checkbox';c.value=b.slot;c.checked=b.picked;l.append(c,' Slot '+b.slot+', '+size(b.size)+': '+(b.name||'(no name)')+(b.auto?' (auto-boot)':''));const q=el('p');q.append(l);return q});
  if(!await confirmBox(p.question,[plain(p.note),'Pick what to remove:',...boxes],'Go on')){await post('/api/cancel');return}
  p=await post('/api/pick',{plan:p.plan,remove:boxes.map(b=>b.querySelector('input')).filter(c=>c.checked).map(c=>c.value).join(',')})}
 if(!await confirmBox(plain(p.question),p.lines.map(plain),plain(p.yes))){await post('/api/cancel');say('Nothing was changed.',true);return}
 say('',true);await post('/api/apply',{plan:p.plan})}
async function settings(path,args,s){
 if(s.foreign&&!await confirmBox("Replace another firmware's settings?",["OMOS keeps its settings where another firmware's data is now. OMOS replaces it and does not import it."],'Yes, replace'))return;
 if(s.foreign)args.foreign='replace';await post(path,args)}
const rename=run(async(b,s)=>{const n=prompt('Name of slot '+b.slot,b.name);if(n!==null)await settings('/api/rename',{slot:b.slot,name:n},s)});
const auto=run((b,s)=>settings('/api/autoboot',{slot:b.auto?0:b.slot},s));
const erase=run(async b=>plan(await post('/api/erase',{slot:b.slot})));
function choose(slot){replace=slot;$('add').textContent=slot?'Replace slot '+slot:'Add a BIOS';$('not').hidden=!slot;if(slot)$('file').click()}
$('not').onclick=()=>choose(0);$('stay').onclick=run(()=>post('/api/stay'));
$('file').onchange=()=>{const f=$('file').files[0];if(f)$('name').value=f.name.replace(/\.[^.]*$/,'').slice(0,31)};
$('form').onsubmit=e=>{e.preventDefault();const f=$('file').files[0];if(!f||upload)return;
 const x=upload=new XMLHttpRequest,args={name:$('name').value,replace};if($('sum').value.trim())args.sha256=$('sum').value.trim();
 x.open('POST','/api/upload?'+new URLSearchParams(args));x.setRequestHeader('X-OMOS','1');$('sent').hidden=false;$('send').disabled=true;say('',true);
 x.upload.onprogress=e=>$('sent').value=e.loaded/e.total;
 x.onloadend=run(async()=>{upload=null;$('sent').hidden=true;$('send').disabled=false;if(!x.status)throw Error('The upload was cut off. Nothing was written.');if(x.status!==200)throw Error(x.responseText);
  await plan(JSON.parse(x.responseText));$('form').reset();choose(0)});x.send(f)};
function show(s){
 busy=s.busy;$('about').textContent='OMOS '+s.version+(s.chip?' on a '+s.chip:': no modchip found')+(s.busy&&!s.work?'. '+s.busy:'');
 $('count').hidden=s.countdown<0;$('left').textContent='The console starts '+s.starts+' in '+s.countdown+' s.';
 $('work').hidden=!s.work;if(s.work){$('what').textContent=s.work.title+': '+s.work.step;$('bar').value=s.work.done}
 if(s.result&&s.result.id!==seen){if(!first)say(s.result.title+'. '+s.result.detail.replace(/^[a-z]/,c=>c.toUpperCase())+(/[.!?]$/.test(s.result.detail)?'':'.'),s.result.good);seen=s.result.id}first=false;
 $('banks').replaceChildren(...s.banks.map(b=>{const r=el('tr');r.append(el('td',b.slot),el('td',size(b.size)));const n=el('td',b.name||'(no name)');if(!b.name)n.className='dim';if(b.auto)n.append(el('div','Auto-boot'));
  const h=el('td',b.holds);if(b.hash)h.append(Object.assign(el('div','SHA-256 '+b.hash),{className:'dim'}));const a=el('td');
  const add=(t,f)=>{const q=el('button',t);q.disabled=!!s.busy;q.onclick=f;a.append(q)};
  if(b.holds!=='Empty'){add('Rename',()=>rename(b,s));add(b.auto?'Auto-boot off':'Auto-boot',()=>auto(b,s));add('Replace',()=>choose(b.slot));add('Erase',()=>erase(b))}r.append(n,h,a);return r}))}
let timer;async function load(){clearTimeout(timer);let wait=2000;try{const s=await(await fetch('/api/state')).json();show(s);if(s.work)wait=600}catch{if(!upload)$('about').textContent='The console does not answer. It may have left OMOS.'}timer=setTimeout(load,wait)}
load();
</script></html>)PAGE";

}  // namespace omos::net
