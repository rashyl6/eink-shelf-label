// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <Arduino.h>
static const char PAGE[] PROGMEM = R"HTML(<!doctype html><html lang="en"><head><meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1"><title>SWD finder</title><style>
body{margin:0;min-height:100vh;box-sizing:border-box;padding:24px;font-family:system-ui,sans-serif;background:#16202b;color:#fff;display:flex;flex-direction:column;gap:20px}
body.hit{background:#0b7a34}h1{font-size:15vw;line-height:1.05;margin:0}#d{font-size:7.5vw;line-height:1.35;font-weight:600}
#d small{display:block;font-size:4.5vw;font-weight:400}#w{margin-top:auto;font-size:4.5vw;line-height:1.5;opacity:.85}
button{font-size:6vw;padding:16px;border:0;border-radius:12px;background:#fff;color:#16202b}
@media(min-width:700px){h1{font-size:90px}#d{font-size:44px}#d small,#w{font-size:24px}button{font-size:28px}}
</style></head><body><h1 id="h">Connecting</h1><div id="d"></div><div id="w"></div><button id="b">Turn sound on</button><script>
var $=function(i){return document.getElementById(i)},ac=null,was=false;
function beep(){if(!ac)return;[0,.22,.44].forEach(function(t){var o=ac.createOscillator(),g=ac.createGain();o.frequency.value=1200;g.gain.value=.4;
o.connect(g);g.connect(ac.destination);o.start(ac.currentTime+t);o.stop(ac.currentTime+t+.14)})}
$('b').onclick=function(){ac=ac||new (window.AudioContext||window.webkitAudioContext)();ac.resume();beep();$('b').style.display='none';
if(navigator.wakeLock)navigator.wakeLock.request('screen').catch(function(){})};
function tick(){var c=new AbortController(),t=setTimeout(function(){c.abort()},3000);
fetch('/s',{signal:c.signal}).then(function(r){return r.json()}).then(function(s){
document.body.className=s.found?'hit':'';
$('h').textContent=s.found?'FOUND':'Searching';
$('d').innerHTML=s.found?'SWCLK = '+s.clk+'<br>SWDIO = '+s.dio+'<br>ID = '+s.id+'<small>'+s.what+(s.dormant?', was dormant':'')+'</small><small>'+
(s.live?'Contact right now':'Last seen '+s.age+' s ago, still searching')+'</small>':'';
$('w').innerHTML=s.wires.join('<br>')+(s.rssi?'<br>Wi-Fi '+s.rssi+' dBm':'');
if(s.found&&s.live&&!was){beep();if(navigator.vibrate)navigator.vibrate([200,100,200])}was=!!(s.found&&s.live)
}).catch(function(){if(!was)$('h').textContent='No contact';$('w').textContent='No answer from the board, retrying'}).then(function(){clearTimeout(t);setTimeout(tick,400)})}
tick()</script></body></html>)HTML";
