#pragma once
#include "../app_config.h"

// The local page (FIRMWARE_ARCHITECTURE.md section 11): English only, no login, no external
// resources. Kept in a header so the Arduino preprocessor does not read the JavaScript as C++.
const char INDEX_HTML[] PROGMEM = R"YMHTML(<!doctype html><html lang="en"><head>
<meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<title>Yacht Monitor</title>
<style>
:root{--bg:#eef2f5;--card:#fff;--fg:#18232d;--muted:#5f6f7e;--line:#dbe2e8;--soft:#f3f6f8;--acc:#075e78;--ok:#167245;--warn:#a45a00;--bad:#b3261e}
@media(prefers-color-scheme:dark){:root{--bg:#0f1820;--card:#16222c;--fg:#e1e9ef;--muted:#93a4b1;--line:#2a3a47;--soft:#1d2b36;--acc:#57c2cd;--ok:#5ccf8f;--warn:#e7a54a;--bad:#ff8a80}}
*{box-sizing:border-box}body{margin:0;background:var(--bg);color:var(--fg);font:15px/1.5 system-ui,-apple-system,"Segoe UI",sans-serif}
header{background:var(--card);border-bottom:1px solid var(--line);padding:10px 16px;position:sticky;top:0;z-index:2}
header b{font-size:18px}nav{display:flex;gap:4px;overflow-x:auto;margin-top:8px;padding-bottom:2px}
nav button{flex:none;background:none;border:0;color:var(--muted);padding:6px 10px;border-radius:8px;font:inherit;cursor:pointer}
nav button.on{background:var(--soft);color:var(--fg);font-weight:600}
main{max-width:1000px;margin:auto;padding:16px}section{display:none}section.on{display:block}
.card{background:var(--card);border:1px solid var(--line);border-radius:12px;padding:14px;margin:0 0 14px}
h2{font-size:17px;margin:0 0 10px}h3{font-size:15px;margin:12px 0 6px}
.grid{display:grid;grid-template-columns:repeat(auto-fill,minmax(150px,1fr));gap:10px}
.stat{background:var(--soft);border-radius:10px;padding:10px;overflow-wrap:anywhere}.label{font-size:12px;color:var(--muted)}.value{font-size:18px;font-weight:650;margin-top:2px}
.muted{color:var(--muted);font-size:13px}.ok{color:var(--ok)}.warn{color:var(--warn)}.bad{color:var(--bad)}
button,input,select{font:inherit;padding:8px 10px;border-radius:8px;border:1px solid var(--line);background:var(--card);color:var(--fg)}
button{background:var(--acc);color:#fff;border:0;font-weight:600;cursor:pointer}button.sec{background:var(--soft);color:var(--fg)}button.danger{background:var(--bad)}
button:disabled{opacity:.5}.row{display:flex;flex-wrap:wrap;gap:8px;align-items:center;margin:6px 0}.row>label{min-width:150px;color:var(--muted);font-size:13px}
input[type=number]{width:110px}table{border-collapse:collapse;width:100%;font-size:13px}td,th{text-align:left;padding:6px;border-bottom:1px solid var(--line);vertical-align:top}
th{color:var(--muted);font-weight:600}.tbl{overflow-x:auto}.msg{margin-top:6px;font-size:13px;color:var(--muted);min-height:1em}
#s-cloud{font-size:20px;line-height:1.45}#s-cloud h2{font-size:24px}#s-cloud p,#s-cloud .msg,#s-cloud .label{color:var(--fg);font-size:19px}
#s-cloud .value{font-size:22px}#s-cloud input{font-size:20px;padding:12px;min-width:260px;border:2px solid var(--fg)}
#s-cloud button.big,#s-cloud button.danger{font-size:20px;padding:12px 20px;min-height:52px}#s-cloud button:disabled{opacity:1;background:#9aa3ab;color:#1a1a1a;cursor:not-allowed}
#s-cloud .msg{font-weight:600;min-height:1.4em}.ind{font-size:26px;font-weight:800;padding:12px 22px;border-radius:12px;color:#fff;border:3px solid transparent}
.ind.on{background:#0e5a2a;border-color:#0a3d1c}.ind.off{background:#4a4f54;border-color:#2e3236}
#s-cloud .lst{font-size:26px;font-weight:800;margin:4px 0 12px;overflow-wrap:anywhere}#s-cloud .lst.ok{color:var(--ok)}#s-cloud .lst.warn{color:var(--warn)}
.pill{display:inline-block;padding:1px 8px;border-radius:99px;background:var(--soft);font-size:12px}
</style></head><body>
<header><b>Yacht Monitor</b> <span class="muted" id="hdr"></span>
<nav id="nav"></nav></header>
<main>

<section id="s-status">
<div class="card"><h2>Pump</h2><div class="grid" id="pumps"></div><p class="muted" id="today"></p></div>
<div class="card"><h2>Bilge water</h2><div class="grid" id="waterStat"></div></div>
<div class="card"><h2>Measurements</h2><div class="grid" id="meas"></div></div>
<div class="card"><h2>System</h2><div class="grid" id="sys"></div><p class="muted" id="sensorsState"></p></div>
</section>

<section id="s-history">
<div class="card"><h2>Event log</h2>
<div class="row"><label>From</label><input type="datetime-local" id="hFrom"><label style="min-width:auto">To</label><input type="datetime-local" id="hTo"></div>
<div class="row"><button onclick="histLoad(true)">Show</button><button class="sec" onclick="csv()">Download CSV (UTC)</button><span class="muted">Times are shown in this browser's time zone.</span></div>
<div class="tbl"><table><thead><tr><th>#</th><th>Time</th><th>Event</th></tr></thead><tbody id="hRows"></tbody></table></div>
<button class="sec" id="hMore" onclick="histLoad(false)" style="display:none;margin-top:8px">More</button><div class="msg" id="hMsg"></div></div>
<div class="card"><h2>Daily summaries</h2><div class="tbl"><table><thead><tr><th>Day (UTC)</th><th>Pump 1</th><th>Pump 2</th><th>V1 min / max</th><th>Humidity avg / max</th><th>T1 min / max</th><th>Water</th><th></th></tr></thead><tbody id="sumRows"></tbody></table></div></div>
</section>

<section id="s-wifi">
<div class="card"><h2>Saved networks</h2><div class="tbl"><table><thead><tr><th>Slot</th><th>Network</th><th>Priority</th><th>Last signal</th><th></th></tr></thead><tbody id="wRows"></tbody></table></div>
<p class="muted">The central picks the network with the highest priority (0 = highest), then the strongest signal. Captive portals (marina login pages) are not supported.</p><div class="msg" id="wMsg"></div></div>
<div class="card"><h2>Add network</h2>
<div class="row"><button class="sec" id="scanBtn" onclick="scan()">Scan</button><span class="muted">2.4 GHz networks only</span></div><div id="scanList"></div>
<div class="row"><label>Network name</label><input id="wSsid" maxlength="32" autocomplete="off"></div>
<div class="row"><label>Password</label><input id="wPass" type="password" autocomplete="new-password" placeholder="empty = open network"></div>
<div class="row"><label>Priority</label><input id="wPrio" type="number" min="0" max="255" value="10"></div>
<button onclick="wifiAdd()">Save network</button><div class="msg" id="wAddMsg"></div></div>
<div class="card"><h2>Access point</h2><p id="apState"></p>
<div class="row"><button id="apBtn" onclick="apToggle()">Turn on</button></div>
<p class="muted">Turns itself off 15 minutes after the last client left, but only while a Wi-Fi network is connected. Without a connection it always stays on.</p>
<div class="row"><label>Password</label><input id="apPass" type="password" autocomplete="new-password" placeholder="8-63 characters, empty = open"><button class="sec" onclick="apPass()">Save</button></div>
<div class="msg" id="apMsg"></div></div>
</section>

<section id="s-time">
<div class="card"><h2>Time</h2><div class="grid" id="tGrid"></div>
<div class="row" style="margin-top:10px"><button onclick="setTime()">Set from this device</button></div>
<p class="muted">The central keeps UTC only. Pages show your browser's time zone; CSV files are in UTC.</p><div class="msg" id="tMsg"></div></div>
<div class="card"><h2>NTP</h2><div class="row"><label>Use NTP</label><select id="ntpOn"><option value="1">On</option><option value="0">Off</option></select></div>
<div class="row"><label>Server</label><input id="ntpSrv" maxlength="63"></div><button onclick="saveNtp()">Save</button><div class="msg" id="ntpMsg"></div></div>
</section>

<section id="s-sensors">
<div class="card"><h2>Sources</h2><div class="tbl"><table><thead><tr><th>Channel</th><th>Read by</th><th>Limit</th><th>Now</th></tr></thead><tbody id="srcRows"></tbody></table></div>
<p class="muted">V1: INA226 when found at start (not for 48 V systems), otherwise the divider on ADS1115 #1. Pump 1: ADS1115 #2 when found, otherwise the built-in ADC.</p></div>
<div class="card"><h2>Voltage channels</h2>
<div class="row"><label>System voltage</label><select id="nomV"><option>12</option><option>24</option><option>36</option><option>48</option></select><span class="muted">changing it resets the alarm thresholds</span></div>
<div class="tbl"><table><thead><tr><th>Ch</th><th>On</th><th>Name</th><th>Low, mV</th><th>High, mV</th><th>Gain (ppm)</th><th>Offset, mV</th></tr></thead><tbody id="vRows"></tbody></table></div>
<h3>Calibrate with a multimeter</h3><div class="row"><select id="calCh"><option value="1">V1</option><option value="2">V2</option><option value="3">V3</option><option value="4">V4</option></select><input id="calMv" type="number" placeholder="measured mV"><button class="sec" onclick="calibrate()">Calibrate gain</button></div><div class="msg" id="calMsg"></div></div>
<div class="card"><h2>Pump current</h2>
<div class="row"><label>Current channels</label><select id="iCh"><option>1</option><option>2</option></select></div>
<div class="row"><label>On above, mA</label><input id="pOnMa" type="number"><label style="min-width:auto">for, ms</label><input id="pOnMs" type="number"></div>
<div class="row"><label>Off below, mA</label><input id="pOffMa" type="number"><label style="min-width:auto">for, ms</label><input id="pOffMs" type="number"></div>
<div class="row"><label>With built-in ADC: on / off, mA</label><input id="pOnMaI" type="number"><input id="pOffMaI" type="number"></div>
<div class="row"><label>Long run after, min</label><input id="pLong" type="number"></div>
<div class="row"><button class="sec" onclick="zero()">Calibrate zero (pump off)</button><span class="muted" id="zeroInfo"></span></div><div class="msg" id="zMsg"></div></div>
<div class="card"><h2>Bilge water sensor</h2><div class="grid" id="wGrid"></div>
<div class="row"><label>Sensor</label><select id="wOn"><option value="1">On</option><option value="0">Off</option></select></div>
<div class="row"><label>Check every, s (1-10)</label><input id="wPer" type="number" min="1" max="10"></div>
<div class="row"><label>Water below, ohm</label><input id="wWet" type="number"><label style="min-width:auto">dry above, ohm</label><input id="wDry" type="number"></div>
<div class="row"><label>Water after, s</label><input id="wOnD" type="number"><label style="min-width:auto">dry after, s</label><input id="wOffD" type="number"></div>
<p class="muted">Salt water reads hundreds of ohm, fresh water a few to tens of kilo-ohm. Electrodes are powered only for about 2 ms per check, in both directions.</p></div>
<div class="card"><h2>Temperature and recording</h2>
<div class="row"><label>Temperature alarm, 0.1 °C</label><input id="tLow" type="number"><input id="tHigh" type="number"></div>
<div class="row"><label>Record voltage step, mV (default 200)</label><input id="stMv" type="number"></div>
<div class="row"><label>Record temperature step, m°C</label><input id="stMc" type="number"></div>
<div class="row"><label>Minimum gap per channel, s (default 60)</label><input id="gap" type="number"></div>
<div class="row"><label>Logging profile</label><select id="prof"><option value="work">work (default)</option><option value="debug">debug (all events, for development)</option></select></div>
<button onclick="saveSensors()">Save sensor settings</button><div class="msg" id="sMsg"></div></div>
</section>

<section id="s-log">
<div class="card" style="border:2px solid var(--bad)"><h2>Clear journal (new installation)</h2><p class="muted">Deletes every record and starts a new epoch; the server receives the new epoch. Sensor values are written again as first ones. Settings, Wi-Fi networks, the server binding and the device key stay; daily summaries stay. Type CLEAR to confirm.</p>
<div class="row"><input id="clrWord" placeholder="CLEAR"><button class="danger" onclick="clearLog()">Clear journal (new installation)</button></div><div class="msg" id="clrMsg"></div></div>
<div class="card"><h2>Log</h2><div class="grid" id="lGrid"></div>
<div class="row" style="margin-top:10px"><label>Log size, % of storage</label><input id="lPct" type="number" min="20" max="80"><button class="sec" onclick="saveLogPct()">Save</button></div><div class="msg" id="lMsg"></div></div>
</section>

<section id="s-update">
<div class="card"><h2>Firmware</h2><div class="grid" id="oGrid"></div></div>
<div class="card"><h2>Update from the server</h2><div class="grid" id="uGrid"></div><p id="uWait"></p>
<div class="row"><button class="sec" onclick="uCheck()">Check now</button></div><div class="msg" id="uMsg"></div>
<p class="muted">A newer version is installed only after "Update now" on the website (or with auto-update), and only at a safe moment: Wi-Fi up 5 min, signal &minus;75 dBm or better, time confirmed, pumps off for 2 min, no water, 10 min after start. The new firmware must pass its self-test and send a heartbeat within 10 min, otherwise it is rolled back and not installed again.</p></div>
<div class="card"><h2>Upload a file</h2>
<p class="muted">Choose a signed update file (.ymfw). The signature is checked before anything is written; a firmware that fails its self-test after restart is rolled back automatically.</p>
<div class="row"><input type="file" id="oFile" accept=".ymfw,.bin"><button onclick="upload()">Upload and install</button></div>
<progress id="oProg" max="100" value="0" style="width:100%;display:none"></progress><div class="msg" id="oMsg"></div></div>
</section>

<section id="s-cloud">
<div class="card"><h2>Sending to the server</h2>
<div class="row"><div id="sInd" class="ind">…</div><button id="sBtn" class="big" onclick="cSync()">…</button></div><div class="msg" id="sMsgC"></div>
<div class="grid" id="cGrid"></div><p id="cNote"></p></div>
<div class="card"><h2>Link this device</h2><div id="cState" class="lst">…</div><p id="cHelp">Enter the owner's e-mail. The server sends a link to it; open it and press "Connect this yacht". Check Spam if it does not arrive.</p>
<div class="row" id="cForm"><input id="cEmail" type="email" placeholder="owner@example.com" autocomplete="email" oninput="cEdited=true;cBtn()"><button id="cLink" class="big" onclick="claim()">Link this device</button></div>
<div class="msg" id="cMsg"></div></div>
<div class="card"><h2>Unlink</h2><p>Erases the link state on this device only. Nothing is sent to the server: to remove the link there, remove this yacht on the website. Type UNLINK to confirm.</p>
<div class="row"><input id="cWord" placeholder="UNLINK"><button class="danger big" onclick="unlink()">Unlink</button></div><div class="msg" id="uMsg"></div></div>
</section>

<section id="s-reset">
<div class="card"><h2>Factory reset</h2>
<p><b>Erased:</b> saved Wi-Fi networks and their passwords, the access point password (it becomes open), the link e-mail shown on the Cloud screen.</p>
<p><b>Kept:</b> the event log and daily summaries, the device identity and server key, sensor settings and calibration, time.</p>
<p class="muted">Same as holding BOOT for 10 seconds while running. Type RESET to confirm.</p>
<div class="row"><input id="rstWord" placeholder="RESET"><button class="danger" onclick="reset()">Factory reset</button></div><div class="msg" id="rstMsg"></div></div>
</section>

</main>
<script>
const $=id=>document.getElementById(id);
const TABS=[['status','Status'],['history','History'],['wifi','Wi-Fi networks'],['time','Time'],['sensors','Sensors'],['log','Log'],['cloud','Cloud'],['update','Update'],['reset','Reset']];
let tab='status',st=null,cfg=null,hNext=0;
const esc=s=>String(s).replace(/[&<>"']/g,c=>({'&':'&amp;','<':'&lt;','>':'&gt;','"':'&quot;',"'":'&#39;'}[c]));
const PH={'X-YM-Page':'1'};
async function get(u){const r=await fetch(u,{cache:'no-store',headers:PH});if(!r.ok)throw Error(await r.text());return r.json()}
async function post(u,d){const r=await fetch(u,{method:'POST',headers:{'Content-Type':'application/x-www-form-urlencoded','X-YM-Page':'1'},body:new URLSearchParams(d||{})});const t=await r.text();if(!r.ok)throw Error(t);return t}
async function act(msgId,fn){$(msgId).textContent='…';try{$(msgId).textContent=await fn()}catch(e){$(msgId).textContent=e.message}}
const fmtT=t=>t?new Date(t*1000).toLocaleString():'unknown';
const dur=s=>{s=Math.round(s);const h=Math.floor(s/3600),m=Math.floor(s%3600/60);return h?h+' h '+m+' min':m?m+' min '+s%60+' s':s+' s'};
const num=(v,d,u)=>v===null||v===undefined?'—':(v/1000).toFixed(d)+u;
const TRUST=['unconfirmed','set manually','NTP'];
const WSTATE={dry:'Dry',wet:'WATER',fault:'Sensor fault',unknown:'Unknown'};
const fmtOhm=r=>r>=1e6?(r/1e6).toFixed(1)+' MΩ':r>=1000?(r/1000).toFixed(1)+' kΩ':r+' Ω';
const toUtc=v=>v?Math.floor(new Date(v).getTime()/1000):0;
function stat(l,v,c){return '<div class="stat"><div class="label">'+esc(l)+'</div><div class="value '+(c||'')+'">'+v+'</div></div>'}
function show(t){tab=t;document.querySelectorAll('section').forEach(s=>s.classList.toggle('on',s.id=='s-'+t));document.querySelectorAll('nav button').forEach(b=>b.classList.toggle('on',b.dataset.t==t));
const f=LOAD[t];if(f)f()}
const LOAD={status:status,history:()=>{if(!$('hRows').innerHTML)histLoad(true);summaries()},wifi:wifi,time:time,sensors:sensors,log:logStats,cloud:cloud,update:status};
function navDraw(){$('nav').innerHTML=TABS.map(t=>'<button data-t="'+t[0]+'" onclick="show(\''+t[0]+'\')">'+t[1]+'</button>').join('')}
navDraw();

async function status(){try{st=await get('/api/status')}catch(e){$('hdr').textContent='offline';return}
const s=st.sensors;$('hdr').textContent=st.deviceId+' · '+st.firmware;
$('pumps').innerHTML=s.pumps.map(p=>stat('Pump '+p.ch,p.running?'Running '+dur(p.runS):'Stopped',p.running?'ok':'')+stat('Current '+p.ch,num(p.ma,2,' A'))).join('');
const d=s.today;$('today').textContent='Today (UTC): pump 1 started '+d.pumpCount[0]+' times, ran '+dur(d.pumpSec[0])+(s.pumps.length>1?'; pump 2: '+d.pumpCount[1]+' times, '+dur(d.pumpSec[1]):'')+(d.vMin!==null?'. V1 '+(d.vMin/1000).toFixed(2)+'–'+(d.vMax/1000).toFixed(2)+' V':'');
let m=s.volt.map(v=>stat('V'+v.ch+' '+v.name,v.noVolt?'No voltage':num(v.mv,2,' V'),v.alarm?'bad':v.noVolt?'warn':''));
m=m.concat(s.temps.map(t=>stat('Temperature T'+t.n,t.state=='lost'?'lost':num(t.mc,1,' °C'),t.alarm?'bad':t.state=='lost'?'warn':'')));
const wt=s.water;$('waterStat').innerHTML=!wt.fitted?stat('Sensor','not fitted'):!wt.on?stat('Sensor','off'):stat('State',WSTATE[wt.state]+(wt.state=='wet'?' for '+dur(wt.wetForS):''),wt.state=='wet'?'bad':wt.state=='fault'?'warn':'ok')+stat('Resistance',wt.rw===null?(wt.state=='fault'?'—':'open'):fmtOhm(wt.rw))+stat('Today',d.waterCount?d.waterCount+' times, '+dur(d.waterSec):'no water');
m.push(stat('Humidity',num(s.rh,0,' %')));m.push(stat('Enclosure',num(s.enclosure,1,' °C')));$('meas').innerHTML=m.join('');
const w=st.wifi,a=st.ap;
$('sys').innerHTML=stat('Wi-Fi',w.connected?esc(w.ssid)+' ('+w.rssi+' dBm)':'not connected',w.connected?'ok':'warn')+stat('Address',w.connected?w.ip:'—')+
stat('Access point',a.on?esc(a.ssid)+(a.secured?' (WPA2)':' (open)'):'off')+stat('Time',fmtT(st.time.utc),st.time.trust?'':'warn')+stat('Time source',TRUST[st.time.trust]+(st.time.rtc?'':' · no RTC'))+
stat('Log',st.log.fillPct+' % · '+st.log.profile)+stat('Uptime',dur(st.uptime))+stat('Free memory',Math.round(st.heap/1024)+' KB');
const p=s.presence,ps=x=>x=='ok'?'ok':x=='missing'?'not found':x;
$('sensorsState').textContent='Sensors: voltage ADC '+ps(p.adsVolt)+', current ADC '+ps(p.adsCurrent)+', DS18B20 '+p.temps+', humidity '+ps(p.sht)+'.';
if(tab=='update')upd()}
function upd(){const o=st.ota,v=o.server,bad=/rejected|failed|rolled/.test(v.state);$('oGrid').innerHTML=stat('Version',esc(st.firmware))+stat('Partition',esc(o.running))+stat('State',esc(o.state))+(o.last?stat('Last update',esc(o.last)):'');
const latest=!v.at?'no heartbeat yet':!v.answer?'not reported by the server':!v.available?'nothing newer':esc(v.version)+(v.allowed?' · allowed':' · not allowed'),pct=v.total?' · '+Math.min(100,Math.round(v.received*100/v.total))+' %':'';
$('uGrid').innerHTML=stat('Latest on server',latest,v.available&&v.allowed?'ok':'')+stat('Update state',esc(v.state)+pct)+(v.result?stat('Last result',esc(v.result),bad?'warn':'ok'):'')+(v.bad?stat('Rolled back, skipped',esc(v.bad),'warn'):'');
$('uWait').textContent=!v.sync?'Sending to the server is off (Cloud screen).':(v.checking?'Asking the server… ':'')+v.wait+(v.unsafe?': '+v.unsafe:'')+(v.retryInS?' (in '+dur(v.retryInS)+')':'')}
function uCheck(){act('uMsg',async()=>{const t=await post('/api/ota/check');setTimeout(status,4000);setTimeout(status,15000);return t})}

function rangeArgs(){return 'from='+toUtc($('hFrom').value)+'&to='+toUtc($('hTo').value)}
async function histLoad(fresh){if(fresh){hNext=0;$('hRows').innerHTML=''}$('hMsg').textContent='Loading…';
try{const r=await get('/api/log?'+rangeArgs()+'&after='+hNext+'&limit=200');
$('hRows').insertAdjacentHTML('beforeend',r.items.map(e=>'<tr><td>'+e.seq+'</td><td>'+(e.t?fmtT(e.t)+(e.restored?' <span class="pill">restored</span>':'')+(e.trust==0?' <span class="pill">unconfirmed</span>':''):'uptime '+dur(e.up))+'</td><td class="'+(e.sev==2?'bad':e.sev==1?'warn':'')+'">'+esc(e.text)+'</td></tr>').join(''));
hNext=r.next;$('hMore').style.display=r.more?'inline-block':'none';$('hMsg').textContent=r.items.length||!fresh?'':'No records in this period.'}catch(e){$('hMsg').textContent=e.message}}
function csv(){location.href='/api/log.csv?'+rangeArgs()}
async function summaries(){try{const r=await get('/api/summary');const row=(d,now)=>{const day=new Date(d.day*86400000).toISOString().slice(0,10);const v=x=>x===null?'—':x;
return '<tr><td>'+day+(now?' (so far)':'')+'</td><td>'+d.pumpCount[0]+' · '+dur(d.pumpSec[0])+'</td><td>'+d.pumpCount[1]+' · '+dur(d.pumpSec[1])+'</td><td>'+(d.vMin===null?'—':(d.vMin/1000).toFixed(2)+' / '+(d.vMax/1000).toFixed(2)+' V')+'</td><td>'+v(d.rhAvg)+' / '+v(d.rhMax)+' %</td><td>'+v(d.tMin)+' / '+v(d.tMax)+' °C</td><td>'+(d.waterCount?d.waterCount+' · '+dur(d.waterSec):'—')+'</td><td class="muted">'+(d.flags&1?'sim ':'')+(d.flags&2?'incomplete ':'')+(d.flags&4?'time unconfirmed':'')+'</td></tr>'};
$('sumRows').innerHTML=row(r.today,1)+r.days.slice().reverse().map(d=>row(d,0)).join('')}catch(e){}}

async function wifi(){try{const r=await get('/api/wifi');$('wRows').innerHTML=r.networks.map(n=>'<tr><td>'+n.slot+'</td><td>'+esc(n.ssid)+(n.connected?' <span class="pill ok">connected</span>':n.lastGood?' <span class="pill">last good</span>':'')+(n.password?'':' <span class="pill">open</span>')+'</td><td><input type="number" min="0" max="255" value="'+n.priority+'" id="pr'+n.slot+'" style="width:70px"> <button class="sec" onclick="prio('+n.slot+')">Set</button></td><td>'+(n.lastOk?n.lastRssi+' dBm':'—')+'</td><td><button class="sec" onclick="wcon('+n.slot+')">Connect</button> <button class="danger" onclick="wdel('+n.slot+')">Delete</button></td></tr>').join('')||'<tr><td colspan="5" class="muted">No saved networks.</td></tr>'}catch(e){$('wMsg').textContent=e.message}
await status();const a=st.ap;$('apState').textContent=a.on?a.ssid+' is on at http://'+a.ip+(a.secured?' (WPA2)':' (open)')+', clients '+a.clients+(a.offIn>=0?', off in '+dur(a.offIn)+' if idle':''):a.ssid+' is off'+(a.secured?' (password set)':' (open)');$('apBtn').textContent=a.on?'Turn off':'Turn on'}
async function scan(){$('scanBtn').disabled=true;$('scanList').textContent='Scanning…';try{const a=await get('/api/wifi/scan');$('scanList').innerHTML=a.length?a.map(n=>'<button class="sec" style="margin:2px" onclick="$(\'wSsid\').value=this.dataset.s" data-s="'+esc(n.ssid)+'">'+esc(n.ssid||'(hidden)')+' · '+n.rssi+' dBm</button>').join(''):'No networks found.'}catch(e){$('scanList').textContent=e.message}$('scanBtn').disabled=false}
function wifiAdd(){act('wAddMsg',async()=>{const t=await post('/api/wifi/add',{ssid:$('wSsid').value,password:$('wPass').value,priority:$('wPrio').value});$('wPass').value='';wifi();return t})}
function prio(s){act('wMsg',async()=>{const t=await post('/api/wifi/priority',{slot:s,priority:$('pr'+s).value});wifi();return t})}
function wcon(s){act('wMsg',()=>post('/api/wifi/connect',{slot:s}))}
function wdel(s){if(confirm('Delete this network?'))act('wMsg',async()=>{const t=await post('/api/wifi/delete',{slot:s});setTimeout(wifi,300);return t})}
function apToggle(){act('apMsg',async()=>{const t=await post('/api/ap',{on:st.ap.on?0:1});wifi();return t})}
function apPass(){act('apMsg',async()=>{const t=await post('/api/ap/password',{password:$('apPass').value});$('apPass').value='';setTimeout(wifi,500);return t})}

async function time(){try{const t=await get('/api/time');$('tGrid').innerHTML=stat('Central (local)',fmtT(t.utc))+stat('Central (UTC)',t.utc?new Date(t.utc*1000).toISOString().replace('.000',''):'unknown')+
stat('Trust',TRUST[t.trust],t.trust?'':'warn')+stat('RTC',t.rtcPresent?(t.rtcOsf?'stopped (OSF)':'running'):'not found',t.rtcPresent&&!t.rtcOsf?'':'warn')+stat('Last NTP',t.lastNtp?fmtT(t.lastNtp)+' ('+t.lastCorrection+' s)':'never')+stat('This device',new Date().toLocaleString());
$('ntpOn').value=t.ntpOn?1:0;$('ntpSrv').value=t.server}catch(e){$('tMsg').textContent=e.message}}
function setTime(){act('tMsg',async()=>{const t=await post('/api/time',{utc_ms:Date.now()});time();return t})}
function saveNtp(){act('ntpMsg',async()=>{const t=await post('/api/time/ntp',{on:$('ntpOn').value,server:$('ntpSrv').value});time();return t})}

async function sensors(){try{cfg=await get('/api/sensors/config')}catch(e){$('sMsg').textContent=e.message;return}
$('nomV').value=cfg.nominalV;$('iCh').value=cfg.currentChannels;
$('vRows').innerHTML=cfg.volt.map((v,i)=>'<tr><td>V'+(i+1)+'</td><td><input type="checkbox" id="ven'+i+'" '+(i==0?'checked disabled':(cfg.voltEnabled>>i&1?'checked':''))+'></td><td>'+(i==0?'Pump supply (fixed)':'<input id="vnm'+i+'" maxlength="20" value="'+esc(v.name)+'">')+'</td><td><input type="number" id="vlo'+i+'" value="'+v.low+'"></td><td><input type="number" id="vhi'+i+'" value="'+v.high+'"></td><td><input type="number" id="vga'+i+'" value="'+v.gain+'"></td><td><input type="number" id="vof'+i+'" value="'+v.offset+'"></td></tr>').join('');
$('wOn').value=cfg.waterOn;$('wPer').value=cfg.waterPeriodS;$('wWet').value=cfg.waterWetOhm;$('wDry').value=cfg.waterDryOhm;$('wOnD').value=cfg.waterOnDelayS;$('wOffD').value=cfg.waterOffDelayS;$('pOnMaI').value=cfg.pumpOnMaInt;$('pOffMaI').value=cfg.pumpOffMaInt;sources();$('pOnMa').value=cfg.pumpOnMa;$('pOnMs').value=cfg.pumpOnMs;$('pOffMa').value=cfg.pumpOffMa;$('pOffMs').value=cfg.pumpOffMs;$('pLong').value=cfg.pumpLongMin;
$('tLow').value=cfg.tempLow;$('tHigh').value=cfg.tempHigh;$('stMv').value=cfg.stepMv;$('stMc').value=cfg.stepMc;$('gap').value=cfg.gapS;$('prof').value=cfg.profile;
$('zeroInfo').textContent='zero: '+cfg.zero.slice(0,cfg.currentChannels).map(z=>(z/1e6).toFixed(4)+' V').join(', ')}
function saveSensors(){act('sMsg',async()=>{let en=1;const d={currentChannels:$('iCh').value,pumpOnMa:$('pOnMa').value,pumpOnMs:$('pOnMs').value,pumpOffMa:$('pOffMa').value,pumpOnMaInt:$('pOnMaI').value,waterOn:$('wOn').value,waterPeriodS:$('wPer').value,waterWetOhm:$('wWet').value,waterDryOhm:$('wDry').value,waterOnDelayS:$('wOnD').value,waterOffDelayS:$('wOffD').value,pumpOffMaInt:$('pOffMaI').value,pumpOffMs:$('pOffMs').value,pumpLongMin:$('pLong').value,tempLow:$('tLow').value,tempHigh:$('tHigh').value,stepMv:$('stMv').value,stepMc:$('stMc').value,gapS:$('gap').value};
for(let i=0;i<4;i++){if(i&&$('ven'+i).checked)en|=1<<i;const p='v'+(i+1)+'_';d[p+'low']=$('vlo'+i).value;d[p+'high']=$('vhi'+i).value;d[p+'gain']=$('vga'+i).value;d[p+'offset']=$('vof'+i).value;if(i)d[p+'name']=$('vnm'+i).value}
d.voltEnabled=en;let t;if(+$('nomV').value!=cfg.nominalV){t=await post('/api/sensors/config',{nominalV:$('nomV').value});await sensors();return t+' Thresholds set for '+$('nomV').value+' V; check and save again.'}
t=await post('/api/sensors/config',d);if($('prof').value!=cfg.profile)await post('/api/log/settings',{profile:$('prof').value});await sensors();return t})}
async function sources(){try{const s=(await get('/api/sensors'));const r=[];s.sources.volt.forEach((v,i)=>{if(v.name!='none'||i==0){const m=s.volt.find(x=>x.ch==i+1);r.push('<tr><td>V'+(i+1)+'</td><td>'+esc(v.name)+'</td><td>'+(v.limitMv?'0–'+v.limitMv/1000+' V':'—')+'</td><td>'+(m?num(m.mv,2,' V'):'—')+'</td></tr>')}});
s.sources.current.forEach((c,i)=>{if(c.name!='none'||i==0){const p=s.pumps.find(x=>x.ch==i+1);r.push('<tr><td>Pump '+(i+1)+' current</td><td>'+esc(c.name)+'</td><td>'+(c.limitMa?c.limitMa/1000+' A':'—')+'</td><td>'+(p?num(p.ma,2,' A'):'—')+(c.nodeUv?' (node '+(c.nodeUv/1e6).toFixed(4)+' V)':'')+'</td></tr>')}});$('srcRows').innerHTML=r.join('');const w=s.water;$('wGrid').innerHTML=stat('State',w.fitted?WSTATE[w.state]:'not fitted',w.state=='wet'?'bad':w.state=='fault'?'warn':'')+stat('Resistance',w.rw===null?(w.state=='fault'?'—':'open'):fmtOhm(w.rw))+stat('V1 (A high)',(w.v1/1e6).toFixed(3)+' V')+stat('V2 (B high)',(w.v2/1e6).toFixed(3)+' V')}catch(e){}}
function zero(){act('zMsg',async()=>{const t=await post('/api/sensors/zero');sensors();return t})}
function calibrate(){act('calMsg',async()=>{const t=await post('/api/sensors/calibrate',{ch:$('calCh').value,ref_mv:$('calMv').value});sensors();return t})}

async function logStats(){try{const l=await get('/api/log/stats');$('lGrid').innerHTML=stat('Filled',l.segments+' / '+l.maxSegments+' segments')+stat('Records written',l.nextSeq-1)+stat('Written last 24 h',(l.bytes24h/1024).toFixed(1)+' KB'+(l.fullDay?'':' (since start)'))+
stat('Unsent to server',l.unsent)+stat('Profile',l.profile)+stat('Daily summaries',l.summaries)+stat('Epoch',l.epoch)+stat('Write errors',l.writeErrors,l.writeErrors?'bad':'');$('lPct').value=l.logPct}catch(e){$('lMsg').textContent=e.message}}
function saveLogPct(){act('lMsg',async()=>{const t=await post('/api/log/settings',{logPct:$('lPct').value});logStats();return t})}
function clearLog(){act('clrMsg',async()=>{const t=await post('/api/log/clear',{confirm:$('clrWord').value.trim()});$('clrWord').value='';logStats();return t})}
const C409='already linked to another account: remove this yacht on the website first';
const C403='This device or e-mail is not allowed to connect. Contact support.';
const CERR={conflict:C409,limit:'Limit reached: ask the administrator to raise your limit',blocked:C403,invalid:'The server did not accept this e-mail address.',toomany:'Too many e-mails (at most 3 a day). Try again later.',mailfailed:'Email could not be sent, try again in a minute.'};
let cTimer=0,cLast=null,cBusy=false,cEdited=false,cErr='';
function cRes(c){if(cBusy&&c.claimResult!='queued'){cBusy=false;if(c.claimResult=='sent'){cEdited=false;cErr=''}else cErr=CERR[c.claimResult]||('Could not reach the server'+(c.lastStatus?' (answer '+c.lastStatus+')':'')+'. Try again later.')}}
function cState(c){return !c.sync?'Sending off':c.blocked?C403:c.conflict?C409:!c.registered?'Not registered yet':'Registered'}
function cBtn(){const c=cLast;$('cLink').disabled=cBusy||!!(c&&c.claim=='pending'&&!cEdited)}
function cShow(){const c=cLast;if(!c)return;
$('sInd').textContent='Sending: '+(c.sync?'ON':'OFF');$('sInd').className='ind '+(c.sync?'on':'off');$('sBtn').textContent=c.sync?'Turn OFF':'Turn ON';
const linked=c.claim=='linked',pend=c.claim=='pending';$('cForm').style.display=linked?'none':'flex';$('cHelp').style.display=linked?'none':'block';
$('cState').className='lst'+(linked?' ok':pend?' warn':'');
$('cState').textContent=linked?'\u2714 Linked to '+c.email:pend?'Link sent to '+(c.sentTo||c.email)+' \u2014 waiting for confirmation':'Not linked';
$('cMsg').textContent=cBusy?'Sending the request to the server…':cErr;cBtn()}
async function cloud(){clearTimeout(cTimer);try{const c=await get('/api/cloud');cLast=c;
const state=cState(c);
$('cGrid').innerHTML=stat('State',state,c.conflict||c.blocked?'bad':c.registered?'ok':'warn')+stat('Server',c.connected?'connected':'not connected',c.connected?'ok':'warn')+stat('Last send',c.lastSendUtc?fmtT(c.lastSendUtc):'never')+stat('Unsent records',c.unsent)+stat('Signal good for sending',c.goodLink?'yes':'no')+(c.retryInS?stat('Next try in',dur(c.retryInS)):'');
$('cNote').textContent='Device '+c.deviceId+'. The log is sent when Wi-Fi is connected, the signal is -75 dBm or better for a minute and the time is confirmed.';
cRes(c);cShow()}catch(e){$('cNote').textContent=e.message}
if(tab=='cloud')cTimer=setTimeout(cloud,cBusy?1000:3000)}
async function claim(){if(cBusy)return;if(!$('cEmail').value.trim()){cErr='Enter the owner\'s e-mail first.';cShow();return}cBusy=true;cErr='';cShow();
try{await post('/api/cloud/claim',{email:$('cEmail').value.trim()});setTimeout(cloud,1000)}catch(e){cBusy=false;cErr=e.message;cShow()}}
function cSync(){if(!cLast)return;const on=cLast.sync?0:1;$('sBtn').disabled=true;act('sMsgC',async()=>{const t=await post('/api/cloud/sync',{on:on});await cloud();$('sBtn').disabled=false;return t})}
function unlink(){act('uMsg',async()=>{const t=await post('/api/cloud/unlink',{confirm:$('cWord').value.trim()});$('cWord').value='';cErr='';cEdited=true;setTimeout(cloud,1500);return t})}
function reset(){act('rstMsg',()=>post('/api/reset',{confirm:$('rstWord').value.trim()}))}
function upload(){const f=$('oFile').files[0];if(!f){$('oMsg').textContent='Choose a file first.';return}const x=new XMLHttpRequest(),fd=new FormData();fd.append('file',f,f.name);
$('oProg').style.display='block';$('oMsg').textContent='Uploading…';x.upload.onprogress=e=>{if(e.lengthComputable)$('oProg').value=e.loaded*100/e.total};
x.onload=()=>{$('oMsg').textContent=x.responseText;if(x.status==200)setTimeout(()=>location.reload(),20000)};x.onerror=()=>{$('oMsg').textContent='Upload failed (connection lost).'};x.open('POST','/api/ota');x.setRequestHeader('X-YM-Page','1');x.send(fd)}
show('status');setInterval(()=>{if(tab=='status'||tab=='update')status()},5000);
</script>
)YMHTML"
#if YM_PROTOTYPE
// Prototype builds only: simulation tab, banner and /api/sim (FIRMWARE_ARCHITECTURE.md section 7).
R"YMHTML(<div class="banner" id="simBanner">Simulation is on: values are generated, not measured</div>
<section id="s-sim">
<div class="card"><h2>Simulation</h2><p class="muted">Generates sensor values instead of reading the sensors, through the same pump detection, recording rules and log. Records are marked as simulated. Turns off on restart. Settings changed during the simulation are not saved.</p>
<p id="simState"></p><div class="row"><select id="simSc"><option>normal</option><option>longrun</option><option>faults</option></select><button onclick="sim(1)">Start</button><button class="sec" onclick="sim(0)">Stop</button></div><div class="msg" id="simMsg"></div></div>
</section>
<style>.banner{display:none;background:var(--warn);color:#fff;padding:8px 16px;text-align:center;font-weight:600}</style>
<script>
document.body.prepend($('simBanner'));document.querySelector('main').append($('s-sim'));TABS.push(['sim','Simulation']);navDraw();show(tab);
async function simStat(){try{const r=await get('/api/sim');$('simBanner').style.display=r.on?'block':'none';$('simState').textContent=r.on?'Running: '+r.scenario:'Off'}catch(e){}}
LOAD.sim=simStat;simStat();setInterval(simStat,5000);
function sim(on){act('simMsg',async()=>{const t=await post('/api/sim',{on:on,scenario:$('simSc').value});simStat();return t})}
</script>
)YMHTML"
#endif
R"YMHTML(</body></html>)YMHTML";
