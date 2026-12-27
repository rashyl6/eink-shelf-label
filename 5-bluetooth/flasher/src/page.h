// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <Arduino.h>
static const char PAGE[] PROGMEM = R"HTML(<!doctype html><html lang="en"><head><meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1"><title>Label chip</title><style>
body{margin:0;min-height:100vh;box-sizing:border-box;padding:24px;font-family:system-ui,sans-serif;background:#0b7a34;color:#fff;display:flex;flex-direction:column;gap:24px}
body.warn{background:#8a4b00}body.draw{background:#1f4fa3}body.off{background:#16202b}h1{font-size:14vw;line-height:1.05;margin:0}
h2{font-size:4.5vw;margin:0 0 4px;opacity:.85;font-weight:500}p{font-size:6vw;line-height:1.35;font-weight:600;margin:0}
#w{margin-top:auto;font-size:4.2vw;line-height:1.5;opacity:.9;white-space:pre-line;overflow-wrap:anywhere}
@media(min-width:700px){h1{font-size:80px}h2{font-size:20px}p{font-size:32px}#w{font-size:20px}}
</style></head><body class="off"><h1 id="h">Connecting</h1><div><h2>What is going on</h2><p id="n"></p></div><div><h2>What is next</h2><p id="x"></p></div><div id="w"></div><script>
var $=function(i){return document.getElementById(i)},miss=0,last='';
function put(i,t){if($(i).textContent!==t)$(i).textContent=t}
function show(c,h,n,x,w){if(document.body.className!==c)document.body.className=c;put('h',h);put('n',n);put('x',x);put('w',w)}
var C='Look at the log.',B=' Nothing was changed.';
var END={
'none':['','Ready','Nothing is running.','Start a job with run.sh.'],
'written':['','Written','The new program is in the label and every part was checked. It has not been started yet.','Leave the wires in place. The first start is next.'],
'same':['','All correct','The program in the label is exactly the right one.','Leave the wires in place.'],
'started':['','Started','The label runs its own program now.','Leave the wires in place. Look for it over Bluetooth now.'],
'differs':['warn','Not the same','The program in the label is not the one in this board.'+B,C],
'write-failed':['warn','Stopped','A part of the memory could not be written. The label is safe and can be written again.',C],
'no-contact':['warn','Stopped','The contact with the chip was lost. The job can simply be run again.','Check that all four wires are still in place, then try again.'],
'not-stopped':['warn','Stopped','The chip answers, but its processor could not be stopped.',C],
'flash-locked':['warn','Stopped','The chip had already locked its memory.',C],
'secure-boot':['warn','Stopped','The chip only accepts programs signed by its maker.'+B,C],
'watchdog':['warn','Stopped','A timer in the chip could disturb the writing.'+B,C],
'locked':['warn','Stopped','The chip says it is locked.'+B,C],
'wrong-chip':['warn','Stopped','This is not the expected chip.'+B,C]};
var OTHER=['warn','Stopped','It stopped for an unknown reason.','Look at the log.'];
function tick(){var c=new AbortController(),t=setTimeout(function(){c.abort()},4000);
fetch('/s',{signal:c.signal}).then(function(r){return r.json()}).then(function(s){miss=0;
var w='Board version '+s.version+', label program '+s.firmware;
if(s.stage==='running')show(s.job==='write'?'draw':'',s.job==='write'?'Writing':'Checking',s.doing+(s.percent?', '+s.percent+' %':''),(s.job==='write'?'This takes about five minutes. ':'')+'Leave the label, the wires and the power alone.',w);
else{var e=END[s.stage]||OTHER;show(e[0],e[1],e[2],e[3],w)}
}).catch(function(){if(++miss>4)show('off','No answer','The board does not answer.','Check its power and the Wi-Fi. This page keeps trying.','')}).then(function(){clearTimeout(t);setTimeout(tick,1500)})}
tick()</script></body></html>)HTML";
