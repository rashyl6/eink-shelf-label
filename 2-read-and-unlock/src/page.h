// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <Arduino.h>
static const char PAGE[] PROGMEM = R"HTML(<!doctype html><html lang="en"><head><meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1"><title>Label chip</title><style>
body{margin:0;min-height:100vh;box-sizing:border-box;padding:24px;font-family:system-ui,sans-serif;background:#16202b;color:#fff;display:flex;flex-direction:column;gap:20px}
body.ok{background:#0b7a34}body.lock{background:#8a4b00}h1{font-size:14vw;line-height:1.05;margin:0}
#n{font-size:7vw;line-height:1.35;font-weight:600}#w{margin-top:auto;font-size:4.5vw;line-height:1.5;opacity:.9;overflow-wrap:anywhere}
@media(min-width:700px){h1{font-size:88px}#n{font-size:40px}#w{font-size:22px}}
</style></head><body><h1 id="h">Connecting</h1><div id="n"></div><div id="w"></div><script>
var $=function(i){return document.getElementById(i)},had='';
function show(c,h,n,w){document.body.className=c;$('h').textContent=h;$('n').textContent=n;$('w').innerText=w;
if(h!==had&&c&&navigator.vibrate)navigator.vibrate(200);had=h}
function tick(){var c=new AbortController(),t=setTimeout(function(){c.abort()},4000);
fetch('/s',{signal:c.signal}).then(function(r){return r.json()}).then(function(s){
var w='Version 4';
if(s.done)w=(s.contact?'Connected now':'No contact right now, this is the last answer')+'\nChip '+(s.part||s.family)+(s.flashKB?', '+s.flashKB+' KB flash':'')+'\nSecurity firmware '+s.seFirmware+'\n'+w;
else if(s.dpidr)w='Chip ID '+s.dpidr+'\nLast try: '+s.message+'\n'+w;
if(s.dumping)show('ok','Copying','Hold the wires still. '+s.dumping+' '+s.dumpPercent+' %',w);
else if(s.done&&!s.locked)show('ok','Not locked',s.contact?'Hold the wires still. read.py can copy the chip now.':'Put the wires back: yellow on dot 4, red on dot 5.',w);
else if(s.done&&s.eraseUnlockAllowed)show('lock','Locked','It can be unlocked, but that erases the original program for good. Only unlock.sh can start it.',w);
else if(s.done)show('lock','Locked','Unlocking by erase is switched off in this chip. You can let go of the wires.',w);
else if(s.contact)show('','Almost','There is contact, but the answer was not complete. Hold the wires still.',w);
else show('','Not connected','Yellow wire on dot 4, red wire on dot 5. Leave the battery in.',w);
}).catch(function(){show('','No answer','The board does not answer. Check its power and the Wi-Fi.','Trying again')}).then(function(){clearTimeout(t);setTimeout(tick,700)})}
tick()</script></body></html>)HTML";
