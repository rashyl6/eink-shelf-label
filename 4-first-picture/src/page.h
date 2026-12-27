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
var NO='The screen was not started and nothing was drawn.';
var END={
'none':['','Ready','Nothing is running.','Start it with run.sh.'],
'done':['','Done','The screen finished and is switched off again. The picture should be on the label.','Is it sharp, the right way round, and are the colours right?'],
'picture-error':['warn','Stopped','The screen started drawing, but something went wrong.','Look at the log. Do not try again.'],
'panel-refused':['warn','Stopped','The screen did not answer as expected. It stopped before high voltage and nothing was drawn.','Look at the log.'],
'no-final-status':['warn','Contact lost','Contact was lost after the start. The label finishes and switches off by itself.','Wait two minutes, look at the label, then look at the log.'],
'no-contact':['warn','Stopped','The chip did not answer in 5 rounds. '+NO,'Check that all four wires are still in place, then try again.'],
'not-stopped':['warn','Stopped','The chip answers, but its processor could not be stopped in 5 rounds. '+NO,'Look at the log.'],
'load-failed':['warn','Stopped','The picture could not be sent to the chip. '+NO,'Look at the log.'],
'check-failed':['warn','Stopped','The last check before the start failed. '+NO,'Look at the log.'],
'locked':['warn','Stopped','The chip says it is locked. '+NO,'Look at the log.'],
'wrong-chip':['warn','Stopped','This is not the expected chip. '+NO,'Look at the log.']};
var OTHER=['warn','Stopped','It stopped for an unknown reason.','Look at the log.'];
function tick(){var c=new AbortController(),t=setTimeout(function(){c.abort()},4000);
fetch('/s',{signal:c.signal}).then(function(r){return r.json()}).then(function(s){miss=0;
var w='';
if(s.supplyOff)w+='Screen power: off\n';if(s.asleep)w+='Chip: asleep\n';
w+='Board version '+s.version;
if(s.stage==='running'){
if(s.started)show('draw','Drawing',s.step>=9?'Almost done. The screen is being switched off.':s.step>=7?'The screen changes and flickers for about 20 seconds.':'The label prepares the screen. Then it flickers for about 20 seconds.','Do not touch the label, the wires or the power.',w);
else show('','Loading',s.doing+(s.percent?', '+s.percent+' %':''),'It goes on by itself. Leave the wires and the power alone.',w)}
else{var e=END[s.stage]||OTHER;show(e[0],e[1],e[2]+(s.why?' Reason: '+s.why+'.':''),e[3],w)}
}).catch(function(){if(++miss>4)show('off','No answer','The board does not answer.','Check its power and the Wi-Fi. This page keeps trying.','')}).then(function(){clearTimeout(t);setTimeout(tick,1500)})}
tick()</script></body></html>)HTML";
