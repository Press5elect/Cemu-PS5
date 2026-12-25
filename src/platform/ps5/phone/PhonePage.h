// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - Phone GamePad: the page the phone opens (PhoneServer.h has the messages).
//
// The GamePad's picture fills the screen, nothing is drawn over it, and one finger is the stylus. It loads
// nothing from anywhere else. The key comes in the address after '#', which a browser does not send with a
// page request.
#pragma once

namespace ps5::phone
{
	inline constexpr char kPage[] = R"PAGE(<!doctype html>
<html lang="en"><head><meta charset="utf-8">
<title>CEMU GamePad</title>
<meta name="viewport" content="width=device-width,initial-scale=1,maximum-scale=1,user-scalable=no,viewport-fit=cover">
<meta name="mobile-web-app-capable" content="yes"><meta name="apple-mobile-web-app-capable" content="yes">
<meta name="apple-mobile-web-app-status-bar-style" content="black"><meta name="apple-mobile-web-app-title" content="GamePad">
<link rel="icon" href="data:,">
<style>
html,body{margin:0;height:100%;overflow:hidden;background:#000;overscroll-behavior:none;-webkit-user-select:none;user-select:none;-webkit-touch-callout:none;-webkit-tap-highlight-color:transparent;touch-action:none;position:fixed;inset:0}
canvas{position:absolute;touch-action:none;display:none}
#say{position:absolute;inset:0;display:flex;align-items:center;justify-content:center;background:linear-gradient(160deg,#d3dcd4,#eef6f4);font:500 17px/1.45 system-ui,sans-serif;color:#4a4e52;padding:env(safe-area-inset-top) env(safe-area-inset-right) env(safe-area-inset-bottom) env(safe-area-inset-left)}
#card{background:linear-gradient(#fdfefe,#e3e8ea);border:2px solid #fff;border-radius:16px;box-shadow:0 2px 10px #0003;padding:26px 34px;margin:16px;max-width:430px;text-align:center}
#card b{display:block;font-weight:600;font-size:21px;margin-bottom:6px}
button{font:inherit;font-weight:600;color:#fff;background:#1fa9c4;border:0;border-radius:12px;padding:12px 26px;margin-top:18px}
[hidden]{display:none!important}
</style></head><body>
<canvas id="c" width="854" height="480"></canvas>
<div id="say"><div id="card"><b id="t"></b><span id="m"></span><br><button id="b" hidden></button></div></div>
<script>
'use strict';
const $=i=>document.getElementById(i),cv=$('c'),cx=cv.getContext('2d',{alpha:false}),say=$('say');
const key=location.hash.slice(1);
let ws=null,state=0,finger=null,heard=0,last=0,busy=false,wait=[],away=false;
function show(t,m,button){say.hidden=false;cv.style.display='none';$('t').textContent=t;$('m').textContent=m;$('b').hidden=!button;if(button)$('b').textContent=button;drop();}
function picture(){say.hidden=true;cv.style.display='block';fit();}
function fit(){const w=innerWidth,h=innerHeight,s=Math.min(w/cv.width,h/cv.height),cw=cv.width*s,ch=cv.height*s;
 cv.style.width=cw+'px';cv.style.height=ch+'px';cv.style.left=(w-cw)/2+'px';cv.style.top=(h-ch)/2+'px';}
addEventListener('resize',fit);
function send(type,...n){if(!ws||ws.readyState!==1)return;const size=type===1?5:type===3?5:1,v=new DataView(new ArrayBuffer(size));
 v.setUint8(0,type);if(type===1){v.setUint16(1,n[0],true);v.setUint16(3,n[1],true);}if(type===3)v.setUint32(1,n[0],true);ws.send(v.buffer);}
function told(){
 if(state===0)show('Connected','Start a game on your PS5.');
 else if(state===1)show('Waiting for the GamePad picture','The game has not drawn on the GamePad yet.');}
async function draw(){if(busy)return;busy=true;while(wait.length){const p=wait.shift();
  try{const url=URL.createObjectURL(new Blob([p.jpeg],{type:'image/jpeg'})),i=new Image();i.src=url;
   try{await i.decode();if(cv.width!==i.naturalWidth||cv.height!==i.naturalHeight){cv.width=i.naturalWidth;cv.height=i.naturalHeight;fit();}
    cx.drawImage(i,0,0);if(state===2&&!say.hidden)picture();}finally{URL.revokeObjectURL(url);}}catch(e){}
  if(p.ws===ws)send(3,p.n);}busy=false;}
function connect(){away=false;if(!key){show('Scan the QR code again','This address has no key. It is on your PS5 under Phone GamePad.');return;}
 const s=ws=new WebSocket('ws://'+location.host+'/ws?key='+encodeURIComponent(key));s.binaryType='arraybuffer';heard=performance.now();let open=false,why=0;
 s.onopen=()=>{open=true;heard=performance.now();};
 s.onmessage=e=>{if(s!==ws)return;heard=performance.now();const v=new DataView(e.data),t=v.getUint8(0);
  if(t===1){wait.push({ws:s,n:v.getUint32(1,true),jpeg:new Uint8Array(e.data,5)});draw();}
  else if(t===2){why=v.getUint8(1);if(why!==3){state=why;told();}}};
 s.onclose=e=>{if(s!==ws)return;ws=null;finger=null;wait=[];
  if(why===3){away=true;show('Another phone is connected','Only one phone can be the GamePad at a time.','Use this phone');return;}
  if(e.code===4403){away=true;show('Scan the QR code again','The key has changed. It is on your PS5 under Phone GamePad.');return;}
  show(open?'Connection lost':'Looking for your PS5','Trying again\u2026 The phone has to be on the same network as the PS5.');setTimeout(()=>{if(!ws&&!away)connect();},1000);};}
$('b').onclick=()=>connect();
function at(e){const r=cv.getBoundingClientRect(),n=v=>Math.max(0,Math.min(65535,Math.round(v*65535)));return [n((e.clientX-r.left)/r.width),n((e.clientY-r.top)/r.height)];}
function drop(){if(finger!==null){finger=null;send(2);}}
cv.addEventListener('pointerdown',e=>{e.preventDefault();if(finger!==null)return;finger=e.pointerId;try{cv.setPointerCapture(finger);}catch(x){}send(1,...at(e));});
cv.addEventListener('pointermove',e=>{if(e.pointerId!==finger)return;e.preventDefault();send(1,...at(e));});
for(const n of ['pointerup','pointercancel','lostpointercapture'])cv.addEventListener(n,e=>{if(e.pointerId===finger)drop();});
cv.addEventListener('click',()=>{const d=document.documentElement;if(!document.fullscreenElement&&d.requestFullscreen)d.requestFullscreen({navigationUI:'hide'}).then(()=>screen.orientation&&screen.orientation.lock&&screen.orientation.lock('landscape')).catch(()=>{});});
for(const n of ['contextmenu','selectstart','gesturestart','dblclick'])document.addEventListener(n,e=>e.preventDefault());
document.addEventListener('touchmove',e=>e.preventDefault(),{passive:false});
document.addEventListener('visibilitychange',()=>{if(document.hidden)drop();});
addEventListener('pagehide',()=>{drop();if(ws)ws.close();});
setInterval(()=>{if(!ws)return;send(4);if(performance.now()-heard>5000){const s=ws;s.onclose({code:0});s.close();}},1000);
show('Looking for your PS5','One moment\u2026');connect();
</script></body></html>
)PAGE";
}
