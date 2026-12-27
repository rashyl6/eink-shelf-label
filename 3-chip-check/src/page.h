// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <Arduino.h>
static const char PAGE[] PROGMEM = R"HTML(<!doctype html><html lang="en"><head><meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1"><title>Label chip</title><style>
body{margin:0;min-height:100vh;box-sizing:border-box;padding:24px;font-family:system-ui,sans-serif;background:#0b7a34;color:#fff;display:flex;flex-direction:column;gap:24px}
body.warn{background:#8a4b00}body.off{background:#16202b}h1{font-size:14vw;line-height:1.05;margin:0}
h2{font-size:4.5vw;margin:0 0 4px;opacity:.85;font-weight:500}p{font-size:6vw;line-height:1.35;font-weight:600;margin:0}
#w{margin-top:auto;font-size:4.2vw;line-height:1.5;opacity:.9;white-space:pre-line;overflow-wrap:anywhere}
@media(min-width:700px){h1{font-size:80px}h2{font-size:20px}p{font-size:32px}#w{font-size:20px}}
</style></head><body class="off"><h1 id="h">Connecting</h1><div><h2>What is going on</h2><p id="n"></p></div><div><h2>What is next</h2><p id="x"></p></div><div id="w"></div><script>
var $=function(i){return document.getElementById(i)},miss=0,last='';
function put(i,t){if($(i).textContent!==t)$(i).textContent=t}
function show(c,h,n,x,w){if(document.body.className!==c)document.body.className=c;put('h',h);put('n',n);put('x',x);put('w',w)}
var END={
'none':['','Nothing is running.','Start it with run.sh.'],
'done':['','Finished. The chip is read and empty, and the screen has been asked who it is.','Look at the panel's answers in the log before you go on.'],
'not-blank':['warn','The chip could be read, but the program memory is not empty.','Look at the log. The screen was not touched.'],
'no-contact':['warn','The chip did not answer.','Check that all four wires are still in place, then try again.'],
'locked':['warn','The chip says it is locked again.','Look at the log.'],
'wrong-chip':['warn','A different chip answered.','Look at the log.'],
'not-stopped':['warn','The chip answers, but its processor would not stay stopped.','Look at the log.'],
'read-failed':['warn','The chip answers, but reading broke off.','Look at the log.'],
'panel-failed':['warn','The chip is read, but the screen test broke off.','Look at the log.']};
function tick(){var c=new AbortController(),t=setTimeout(function(){c.abort()},4000);
fetch('/s',{signal:c.signal}).then(function(r){return r.json()}).then(function(s){miss=0;
var w='';
if(s.part)w+='Chip: '+s.part+'\nMemory: '+s.flashKB+' KB flash, '+s.ramKB+' KB RAM\n';
if(s.flashChecked)w+='Program memory: '+(s.flashBlank?'empty':'not empty')+'\n';
if(s.panelAsked)w+='Screen: '+(s.panelAnswered?'answered':'no clear answer')+(s.panelSupplyOff?', power off again':'')+'\n';
w+='Board version '+s.version;
var h=s.stage==='locked'?'Locked':s.stage==='wrong-chip'?'Wrong chip':'Unlocked';
if(s.stage==='running')show('',h,s.doing+(s.percent?', '+s.percent+' %':''),'It goes on by itself. Leave the wires alone.',w);
else{var e=END[s.stage]||['warn','Unknown state: '+s.stage,'Look at the log.'];show(e[0],h,e[1],e[2],w)}
}).catch(function(){if(++miss>4)show('off','No answer','The board does not answer.','Check its power and the Wi-Fi. This page keeps trying.','')}).then(function(){clearTimeout(t);setTimeout(tick,1500)})}
tick()</script></body></html>)HTML";
