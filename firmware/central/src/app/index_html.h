#pragma once
#include "../app_config.h"

// The local page (FIRMWARE_ARCHITECTURE.md section 11): English only, no login, no external
// resources. Kept in a header so the Arduino preprocessor does not read the JavaScript as C++.
const char INDEX_HTML[] PROGMEM = R"YMHTML(<!doctype html><html lang="en"><head>
<meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<title>Knot Worried</title>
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
#s-status{font-size:17px}#s-status .muted,#s-status .label{font-size:16px}#s-status h2{font-size:21px}
.tiles{display:grid;grid-template-columns:repeat(auto-fill,minmax(220px,1fr));gap:12px}
.tile{border:2px solid var(--line);border-radius:14px;padding:14px;background:var(--soft);min-width:0}
.tile .tn{font-size:20px;font-weight:700;overflow-wrap:anywhere}.tile .tv{font-size:32px;font-weight:800;margin-top:4px;overflow-wrap:anywhere}
.tile .tp{font-size:16px;color:var(--muted);margin-top:6px}.tiles .none{font-size:18px;margin:0}
.tile.t-ok{border-color:var(--ok);background:rgba(22,114,69,.10)}.tile.t-warn{border-color:var(--warn);background:rgba(164,90,0,.14)}
.tile.t-bad{border-color:var(--bad);background:rgba(179,38,30,.16)}.tile.t-bad .tv{color:var(--bad)}.tile.t-neu .tv{color:var(--muted);font-size:24px}
#s-sensors{font-size:17px}#s-sensors .muted,#s-sensors .msg,#s-sensors .hint,#s-sensors table,#s-sensors .label{font-size:16px}
#s-sensors h2{font-size:21px}#s-sensors h3{font-size:18px}.hint{color:var(--muted);margin:4px 0 8px}
#s-sensors button,#s-sensors summary{min-height:48px;font-size:17px}#s-sensors summary{display:flex;align-items:center;cursor:pointer;font-weight:600;padding:4px 0}
#s-sensors input,#s-sensors select{font-size:17px;min-height:48px}#s-sensors input[type=checkbox],#s-sensors input[type=radio]{width:24px;height:24px;min-height:0;vertical-align:middle;margin-right:8px}
.f{display:block;margin:10px 0}.f>span{display:block;color:var(--muted);font-size:16px;margin-bottom:2px}.f input,.f select{width:100%;max-width:340px}
.ck{display:flex;align-items:center;min-height:48px;font-size:17px}
.dev{border:2px solid var(--acc);border-radius:14px;padding:12px;margin:0 0 16px;background:var(--card)}.dev>h2{margin:0 0 4px}
.dev.nf{border-color:#9aa3ab;background:var(--soft)}.dev.nf h2,.dev.nf .dst{color:var(--muted)}
.chc{border:1px solid var(--line);border-radius:12px;padding:12px;margin:10px 0;background:var(--card)}.chc details{border-top:1px solid var(--line)}
.chh{display:flex;flex-wrap:wrap;justify-content:space-between;gap:6px;align-items:baseline}.chh .big{font-size:24px;font-weight:700}
.sum .sr{display:flex;flex-wrap:wrap;gap:4px 12px;justify-content:space-between;padding:8px 0;border-bottom:1px solid var(--line)}.sum .sr b{flex:1 1 140px;overflow-wrap:anywhere}
</style></head><body>
<header><b>Knot Worried</b> <span class="muted" id="hdr"></span>
<nav id="nav"></nav></header>
<main>

<section id="s-status">
<div class="card"><h2>Channels</h2><div class="tiles" id="tiles"></div></div>
<div class="card"><h2>System</h2><div class="grid" id="sys"></div></div>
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
<div class="card"><h2>All channels</h2><div id="allRows" class="sum"></div></div>
<div class="card"><h2>System</h2>
<label class="f"><span>System voltage</span><select id="nomV"><option>12</option><option>24</option><option>36</option><option>48</option></select></label>
<p class="hint">Changing it resets the voltage alarm limits.</p>
<p class="hint" id="mainLine"></p>
<button onclick="saveSys()">Save</button> <span class="msg" id="sysMsg"></span></div>
<div id="devs"></div>
<details class="card"><summary>Recording and alarms</summary>
<label class="f"><span>Record voltage step, mV (default 200)</span><input id="stMv" type="number"></label>
<label class="f"><span>Record temperature step, m°C (default 500)</span><input id="stMc" type="number"></label>
<label class="f"><span>Minimum gap per channel, s (default 60)</span><input id="gap" type="number"></label>
<label class="f"><span>Pump long run alarm after, min (current channels with Priority)</span><input id="pLong" type="number"></label>
<label class="f"><span>Logging profile</span><select id="prof"><option value="work">work (default)</option><option value="debug">debug (all events, for development)</option></select></label>
<button onclick="saveRec()">Save</button> <span class="msg" id="recMsg"></span></details>
<div class="card"><h2>Channels for the server</h2>
<p class="muted">Each channel goes to the server under its permanent id with the name, Priority, normal range, words and "show on dashboard" set in its card above. A current channel with Priority counts its own pump runs and run time.</p>
<p id="chSrv" class="hint"></p><div id="chRows"></div></div>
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
<div class="card"><h2>Link this device</h2><div id="cState" class="lst">…</div><p id="cHelp">Enter the owner's e-mail. The server sends a link to it; open it and press "Connect this boat". Check Spam if it does not arrive.</p>
<div class="row" id="cForm"><input id="cEmail" type="email" placeholder="owner@example.com" autocomplete="email" oninput="cEdited=true;cBtn()"><button id="cLink" class="big" onclick="claim()">Link this device</button></div>
<div class="msg" id="cMsg"></div></div>
<div class="card"><h2>Unlink</h2><p>Erases the link state on this device only. Nothing is sent to the server: to remove the link there, remove this boat on the website. Type UNLINK to confirm.</p>
<div class="row"><input id="cWord" placeholder="UNLINK"><button class="danger big" onclick="unlink()">Unlink</button></div><div class="msg" id="ulMsg"></div></div>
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
const toUtc=v=>v?Math.floor(new Date(v).getTime()/1000):0;
const noSig=p=>p.sensor=='missing'||p.sensor=='lost';
function stat(l,v,c){return '<div class="stat"><div class="label">'+esc(l)+'</div><div class="value '+(c||'')+'">'+v+'</div></div>'}
function show(t){tab=t;document.querySelectorAll('section').forEach(s=>s.classList.toggle('on',s.id=='s-'+t));document.querySelectorAll('nav button').forEach(b=>b.classList.toggle('on',b.dataset.t==t));
const f=LOAD[t];if(f)f()}
const LOAD={status:status,history:()=>{if(!$('hRows').innerHTML)histLoad(true);summaries()},wifi:wifi,time:time,sensors:sensors,log:logStats,cloud:cloud,update:status};
function navDraw(){$('nav').innerHTML=TABS.map(t=>'<button data-t="'+t[0]+'" onclick="show(\''+t[0]+'\')">'+t[1]+'</button>').join('')}
navDraw();

// ---- Status: one tile per channel switched on, in the order of the Sensors page (D109, D111 section 12) ----
// With Priority: green in norm, red out of norm (exactly the server's "chv.o" bit), yellow for the hardware
// (beyond sensor range, lost). Without Priority: neutral with the value, yellow only for the hardware.
const TWARN={'beyond sensor range':1,lost:1},TNEU={'no signal':1,'not found':1,waiting:1,off:1};
function tileCls(c){if(!c.dev.found||TNEU[c.state])return 'neu';if(TWARN[c.state])return 'warn';if(!c.prio)return 'neu';return c.out?'bad':'ok'}
const tileVal=c=>c.t=='w'?(c.v===null||c.v===undefined?'—':c.v?'wet':'dry'):cv(c);
function tile(c){const cl=tileCls(c),ns=!c.dev.found||TNEU[c.state],w=ns?null:wordOf(c);
return '<div class="tile t-'+cl+'"><div class="tn">'+esc(nm(c))+'</div><div class="tv">'+(ns?'no signal':w!==null?esc(w)+' <small>'+tileVal(c)+'</small>':tileVal(c))+'</div>'+(!ns&&TWARN[c.state]?'<div class="tp">'+esc(c.state)+'</div>':'')+(c.t=='i'&&c.prio?'<div class="tp">'+(c.runsFromDay?'Today: ':'Since start: ')+c.runsToday+(c.runsToday==1?' run, ':' runs, ')+dur(c.secToday)+'</div>':'')+'</div>'}
// On, and its device found (or the channel seen since start): a module that is not fitted gives no tile.
function tilesHtml(k){const on=allCh(k).filter(c=>c.on&&(c.dev.found||c.listed));return on.length?on.map(tile).join(''):'<p class="none">No channels are on. Turn them on in Sensors.</p>'}
async function status(){try{st=await get('/api/status')}catch(e){$('hdr').textContent='offline';return}
$('hdr').textContent=st.deviceId+' · '+st.firmware;
const w=st.wifi,a=st.ap;
$('sys').innerHTML=stat('Wi-Fi',w.connected?esc(w.ssid)+' ('+w.rssi+' dBm)':'not connected',w.connected?'ok':'warn')+stat('Address',w.connected?w.ip:'—')+
stat('Access point',a.on?esc(a.ssid)+(a.secured?' (WPA2)':' (open)'):'off')+stat('Time',fmtT(st.time.utc),st.time.trust?'':'warn')+stat('Time source',TRUST[st.time.trust]+(st.time.rtc?'':' · no RTC'))+
stat('Log',st.log.fillPct+' % · '+st.log.profile)+stat('Uptime',dur(st.uptime))+stat('Free memory',Math.round(st.heap/1024)+' KB');
if(tab=='update')upd();
if(tab=='status')try{$('tiles').innerHTML=tilesHtml(await get('/api/sensors/cards'))}catch(e){}}
function upd(){const o=st.ota,v=o.server,bad=/rejected|failed|rolled/.test(v.state);$('oGrid').innerHTML=stat('Version',esc(st.firmware))+stat('Partition',esc(o.running))+stat('State',esc(o.state))+(o.last?stat('Last update',esc(o.last)):'')+(o.crash?stat('Crash before this start',esc(o.crash),'warn'):'');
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

// ---- Sensors page by device (D109) ----
let cards=null;
const ex=x=>'0x'+x.toString(16);
const kk=id=>id.replace('.','_');
const PRIOHINT='On: the normal range applies; the server will tell you if the channel stays out of range for 10 minutes. Off: the value is only shown.';
const ST={found:['found','ok'],'not found':['not found','muted'],'beyond sensor range':['beyond sensor range','warn'],'no signal':['no signal','warn'],off:['off','muted'],alarm:['out of normal range','bad'],'no voltage':['no voltage','warn'],waiting:['waiting…','muted'],lost:['lost','warn']};
const stTxt=c=>{const t=(ST[c.state]||[c.state,''])[0];return c.prio===false&&c.state=='found'?t+' · value only':t},stCls=c=>(ST[c.state]||['',''])[1];
// Name on the page and the tiles: the channel's name, else its default name (table 4.1), as the server v2 shows it.
const nm=c=>c.name||c.dname||c.id;
const UNIT={v:' V',i:' A',t:' °C',h:' %'};
function cv(c){if(c.v===null||c.v===undefined)return '—';return c.t=='v'?num(c.v,2,' V'):c.t=='i'?num(c.v,c.ina?3:2,' A'):c.t=='t'?num(c.v,1,' °C'):c.t=='h'?num(c.v,1,' %'):c.v?'WATER':'dry'}
// Value as it goes to the server (rounded to the channel's decimals, half away from zero), milli.
function rounded(v,d){const q=Math.pow(10,3-(d===undefined?3:d));return Math.sign(v)*Math.round(Math.abs(v)/q)*q}
// Word for the value now (D111 section 5): water dry / wet; else the first state whose next bound is above it.
function wordOf(c,w){w=w||c.words;if(!w||!w.t||!w.t.length||c.v===null||c.v===undefined)return null;if(c.t=='w')return w.t[c.v?1:0];
const v=rounded(c.v,c.dec);let i=0;while(i<w.b.length&&v>=w.b[i])i++;return w.t[i]}
const u8len=s=>encodeURIComponent(s).replace(/%[0-9A-F]{2}/g,'x').length;
const allCh=k=>k.devices.reduce((a,d)=>a.concat(d.ch.map(c=>Object.assign({dev:d},c))),[]);
function sumRow(c){const st=c.dev.found?c:{state:'not found'};return '<div class="sr"><b>'+esc(nm(c))+'</b><span id="sv_'+kk(c.id)+'">'+cv(c)+'</span><span id="ss_'+kk(c.id)+'" class="'+stCls(st)+'">'+stTxt(st)+'</span></div>'}
const fld=(l,id,v,ex2)=>'<label class="f"><span>'+l+'</span><input id="'+id+'" '+(ex2||'type="number"')+' value="'+esc(v)+'"></label>';
const ckb=(l,id,on,dis,ev)=>'<label class="ck"><input type="checkbox" id="'+id+'"'+(on?' checked':'')+(dis?' disabled':'')+(ev?' onchange="'+ev+'"':'')+'>'+l+'</label>';
const det=(t,body)=>'<details><summary>'+t+'</summary>'+body+'</details>';
const fx=(v,d)=>(v/1000).toFixed(d);
const isT=c=>c.t=='t'&&c.id[0]=='t',isSht=c=>c.id.indexOf('sht')==0;
// Default normal range when Priority is switched on with empty fields (D111 section 14), milli.
function normDefault(c){if(c.t=='v'){const n=(cards&&cards.nominalV||12)*1000;return [n*0.9,n*1.25]}if(isT(c))return [-10000,60000];if(c.t=='t')return [0,50000];if(c.t=='h')return [20000,80000];return [null,null]}
const nd=c=>c.t=='v'?2:c.t=='i'?2:1;
const nstep=c=>c.t=='v'||c.t=='i'?'0.01':c.t=='h'?'1':'0.1';
function normBox(c){const k=kk(c.id),u=UNIT[c.t];if(c.t=='w')return '<div class="hint">Normal: dry.</div>';
const tc=isT(c)&&!c.own;let h='';
if(isT(c))h+='<label class="ck"><input type="radio" name="tl_'+k+'" id="tc_'+k+'"'+(c.own?'':' checked')+'>Common range ('+(cards.tempLow/10)+'…'+(cards.tempHigh/10)+' °C)</label><label class="ck"><input type="radio" name="tl_'+k+'" id="to_'+k+'"'+(c.own?' checked':'')+'>Own range</label>';
h+=fld('Normal from,'+u,'lo_'+k,c.hasLo?fx(c.lo,nd(c)):'','type="number" step="'+nstep(c)+'"'+(tc?' disabled':''))+fld('Normal up to,'+u,'hi_'+k,c.hasHi?fx(c.hi,nd(c)):'','type="number" step="'+nstep(c)+'"'+(tc?' disabled':''));
h+='<div class="hint">'+(c.t=='i'?'Leave empty to count pump runs only.':'At least one bound. An empty field means no bound on that side.')+(c.limitMv==36000?' INA226 reads 0–36 V only.':'')+'</div>';
return h}
// Words instead of numbers: up to 4 rows "text / from value"; water: dry and wet.
function wordsBox(c){const k=kk(c.id),w=c.words||{b:[],t:[]};let h='';
if(c.t=='w')h+=fld('Word for dry','wt0_'+k,w.t[0]||'','maxlength="24"')+fld('Word for wet','wt1_'+k,w.t[1]||'','maxlength="24"');
else for(let i=0;i<4;i++)h+='<div class="row">'+fld(i?'Word':'Word below the first bound','wt'+i+'_'+k,w.t[i]||'','maxlength="24" oninput="wPrev(\''+c.id+'\')"')+(i?fld('from, '+UNIT[c.t].trim(),'wb'+(i-1)+'_'+k,w.b[i-1]===undefined?'':fx(w.b[i-1],c.dec),'type="number" step="any" oninput="wPrev(\''+c.id+'\')"'):'')+'</div>';
return h+'<div class="hint" id="wp_'+k+'">'+wPrevText(c,w)+'</div><div class="hint">Bounds rise; a text is 1–24 bytes. Empty: the number is shown.</div>'}
function wPrevText(c,w){const x=wordOf(c,w);return x===null?'':'now: '+cv(c)+' → '+esc(x)+' · '+cv(c)}
function wordsData(c){const k=kk(c.id),t=[],b=[];for(let i=0;i<4;i++){const x=val('wt'+i+'_'+k);if(x===undefined||x.trim()==='')break;t.push(x.trim());if(i&&c.t!='w')b.push(m1000(val('wb'+(i-1)+'_'+k)))}
const d={wn:t.length<2?0:t.length};t.forEach((x,i)=>{if(d.wn)d['wt'+i]=x});if(d.wn)b.forEach((x,i)=>{d['wb'+i]=x});return d}
function wPrev(id){const c=allCh(cards).find(x=>x.id==id),k=kk(id),d=wordsData(c),w={t:[],b:[]};for(let i=0;i<d.wn;i++){w.t.push(d['wt'+i]);if(i+1<d.wn)w.b.push(d['wb'+i])}$('wp_'+k).textContent=wPrevText(c,w).replace(/&amp;/g,'&')}
function nmCount(k){const e=document.getElementById('nm_'+k),n=e?u8len(e.value.trim()):0;$('nc_'+k).textContent=n+' / 32 bytes'}
// Priority switched on: empty norm fields get the default; the norm (and the pump block) show only with Priority.
function prioCh(id){const c=allCh(cards).find(x=>x.id==id),k=kk(id),on=chk('pr_'+k);const nb=document.getElementById('nr_'+k);if(nb)nb.style.display=on?'block':'none';const pb=document.getElementById('pb_'+k);if(pb)pb.style.display=on?'block':'none';
if(!on||c.t=='w'||c.t=='i')return;const lo=document.getElementById('lo_'+k),hi=document.getElementById('hi_'+k);if(!lo||!hi||lo.disabled||lo.value!==''||hi.value!=='')return;const d=normDefault(c);lo.value=fx(d[0],nd(c));hi.value=fx(d[1],nd(c))}
function card(c){const k=kk(c.id),i=c.t=='i',v=c.t=='v',tt=isT(c),w=c.t=='w';
let h='<div class="chc" id="cc_'+k+'"><div class="chh"><b>'+esc(nm(c))+' · '+esc(c.id)+'</b><span class="big" id="cv_'+k+'">'+cv(c)+'</span></div>';
h+='<div>State: <b id="cs_'+k+'" class="'+stCls(c)+'">'+stTxt(c)+'</b>'+(i&&c.prio?' · <span id="cr_'+k+'">'+(c.running?'Running '+dur(c.runS):'Stopped')+'</span>':'')+'</div>';
h+='<label class="f"><span>Name</span><input id="nm_'+k+'" value="'+esc(c.name)+'" placeholder="'+esc(c.dname||c.id)+'" oninput="nmCount(\''+k+'\')"></label><div class="hint">Shown here and on the server. <span id="nc_'+k+'">'+u8len(c.name||'')+' / 32 bytes</span></div>';
if(v||i)h+='<div class="hint">Reported as: '+esc(c.as||'its own channel')+' · journal '+ex(c.src)+'</div>';
if(v||i||w)h+=ckb('On','on_'+k,c.on,!c.canOff&&c.on)+(i&&c.main&&c.prio?'<div class="hint">Simple summary pump: always read.</div>':'');
h+=ckb('Priority','pr_'+k,c.prio,false,"prioCh('"+c.id+"')")+'<div class="hint">'+PRIOHINT+(i?' + pump runs and run time are counted.':'')+'</div>';
h+=ckb('Show on dashboard','sd_'+k,c.show!==false);
h+='<div id="nr_'+k+'" style="display:'+(c.prio?'block':'none')+'"><b>Normal range</b>'+normBox(c)+'</div>';
if(i)h+='<div id="pb_'+k+'" style="display:'+(c.prio?'block':'none')+'">'+det('Pump thresholds and delays',(c.internal?'<div class="hint">Built-in ADC: its own thresholds.</div>':'')+fld('Pump on above, A','on_a_'+k,fx(c.onMa,2),'type="number" step="0.01"')+fld('Pump off below, A','of_a_'+k,fx(c.offMa,2),'type="number" step="0.01"')+fld('On after, ms','on_t_'+k,c.onMs)+fld('Off after, ms','of_t_'+k,c.offMs))+'</div>';
h+=det('Words instead of numbers',wordsBox(c));
let st='';
if(i&&c.ina)st+=fld('Shunt, mΩ','sh_'+k,c.shunt/1000,'type="number" step="0.001" min="0.1" oninput="shLim(\''+k+'\')"')+'<div class="hint" id="sl_'+k+'">limit '+(c.limitMa/1000).toFixed(2)+' A</div>'+ckb('Invert direction (IN+ / IN− the other way round)','iv_'+k,c.inv);
if(w)st+=waterFields();
if(st)h+=det('Settings',st);
if(v)h+=det('Calibration',fld('Measured with a multimeter, V','cm_'+k,'','type="number" step="0.01"')+'<button class="sec" onclick="calV(\''+c.id+'\','+c.src+')">Calibrate</button> <span class="msg" id="ca_'+k+'"></span>'+fld('Gain (ppm)','ga_'+k,c.gain)+fld('Offset, mV','os_'+k,c.offset));
if(i)h+=det('Calibration','<button class="sec" onclick="zeroCh(\''+c.id+'\','+c.src+')">Calibrate zero (pump off)</button> <span class="msg" id="cz_'+k+'"></span>'+fld('Measured with a clamp meter, A (load on)','cm_'+k,'','type="number" step="0.01"')+'<button class="sec" onclick="calI(\''+c.id+'\','+c.src+')">Calibrate gain</button> <span class="msg" id="ca_'+k+'"></span>'+fld('Gain (ppm)','ga_'+k,c.gain));
let dg='';
if(v)dg='Terminal before calibration: '+(c.rawUv/1e6).toFixed(3)+' V<br>Input limit: '+c.limitMv/1000+' V';
if(i&&c.ina)dg='Shunt: '+(c.shuntNv>=0?'+':'')+(c.shuntNv/1e6).toFixed(3)+' mV'+(c.signedMa<-100?' (reversed: swap IN+ / IN− or tick Invert)':'')+'<br>Zero: '+(c.zero/1e6).toFixed(4)+' mV<br>Limit: '+(c.limitMa/1000).toFixed(2)+' A';
if(i&&!c.ina)dg='Input: '+esc(c.input)+'<br>Node: '+(c.nodeUv/1e6).toFixed(4)+' V<br>Zero: '+(c.zero/1e6).toFixed(4)+' V<br>Limit: '+c.limitMa/1000+' A';
if(tt)dg='ROM: '+esc(c.rom);
if(dg)h+=det('Diagnostics','<p id="dg_'+k+'">'+dg+'</p>');
return h+'<button onclick="saveCh(\''+c.id+'\')">Save</button> <span class="msg" id="m_'+k+'"></span></div>'}
function waterFields(){if(!cfg)return '';return fld('Check every, s (1–10)','wPer',cfg.waterPeriodS)+fld('Water below, Ω','wWet',cfg.waterWetOhm)+fld('Dry above, Ω','wDry',cfg.waterDryOhm)+fld('Water after, s','wOnD',cfg.waterOnDelayS)+fld('Dry after, s','wOffD',cfg.waterOffDelayS)+'<div class="hint">Salt water reads hundreds of ohm, fresh water a few to tens of kilo-ohm.</div>'}
const WIRE={temps:'Check the wiring (VCC, GND, DATA, 4.7 kΩ pull-up).',water:'Check the electrodes and their wires.'};
function devBlock(d){const f=d.found;let h='<div class="dev'+(f?'':' nf')+'" id="dv_'+d.dev+'"><h2>'+esc(d.title)+(d.addr?' · '+esc(d.addr):'')+'</h2><div class="dst">'+(f?'● found':'○ '+esc(d.state))+'</div>';
if(!f)return h+'<p>Not found. '+(WIRE[d.dev]||'Check the wiring (VCC, GND, SDA, SCL).')+'</p><button class="sec" onclick="probe(\''+d.dev+'\')">Check again</button> <span class="msg" id="pr_'+d.dev+'"></span></div>';
h+=d.ch.map(card).join('');
if(d.dev=='temps')h+='<div class="chc"><b>All DS18B20</b>'+fld('Common alarm below, °C','tLow',cards.tempLow/10,'type="number" step="0.1"')+fld('Common alarm above, °C','tHigh',cards.tempHigh/10,'type="number" step="0.1"')+'<button onclick="saveTemps()">Save</button> <span class="msg" id="tlMsg"></span><div class="hint">Each sensor keeps its T number across restarts (pinned to its ROM).</div><button class="sec" onclick="renumber()">Renumber (forget absent sensors)</button> <span class="msg" id="rnMsg"></span></div>';
return h+'</div>'}
function openSet(){const o=[];document.querySelectorAll('#s-sensors details[open]').forEach(e=>{const c=e.closest&&e.closest('.chc');o.push((c?c.id:'')+'|'+e.firstChild.textContent)});return o}
function cardsDraw(k){cards=k;const open=openSet();
$('allRows').innerHTML=allCh(k).map(sumRow).join('');$('devs').innerHTML=k.devices.map(devBlock).join('');$('nomV').value=k.nominalV;
$('mainLine').innerHTML=mainLine(k);
document.querySelectorAll('#s-sensors details').forEach(e=>{const c=e.closest&&e.closest('.chc');if(open.indexOf((c?c.id:'')+'|'+e.firstChild.textContent)>=0)e.open=true})}
function cardsLive(k){cards=k;allCh(k).forEach(c=>{const x=kk(c.id),st=c.dev.found?c:{state:'not found'};const set=(id,t,cl)=>{const e=document.getElementById(id);if(e){e.textContent=t;if(cl!==undefined)e.className=cl}};
set('sv_'+x,cv(c));set('ss_'+x,stTxt(st),stCls(st));set('cv_'+x,cv(c));set('cs_'+x,stTxt(c),stCls(c));if(c.t=='i'&&c.prio)set('cr_'+x,c.running?'Running '+dur(c.runS):'Stopped')})}
let sTimer=0;
async function sensors(){let k;try{k=await get('/api/sensors/cards');cfg=await get('/api/sensors/config')}catch(e){$('allRows').textContent=e.message;return}
cardsDraw(k);$('stMv').value=cfg.stepMv;$('stMc').value=cfg.stepMc;$('gap').value=cfg.gapS;$('pLong').value=cfg.pumpLongMin;$('prof').value=cfg.profile;
try{chShow(await get('/api/sensors'))}catch(e){}
clearInterval(sTimer);sTimer=setInterval(async()=>{if(tab!='sensors'){clearInterval(sTimer);return}try{cardsLive(await get('/api/sensors/cards'))}catch(e){}},5000)}
const val=id=>{const e=document.getElementById(id);return e?e.value:undefined};
const chk=id=>{const e=document.getElementById(id);return e?(e.checked?1:0):undefined};
const m1000=x=>x===undefined||x===''?undefined:Math.round(+x*1000);
const m10=x=>x===undefined||x===''?undefined:Math.round(+x*10);
function cardData(id){const c=allCh(cards).find(x=>x.id==id),k=kk(id),d={id:id};if(!c)return d;const put=(n,x)=>{if(x!==undefined&&x!=='')d[n]=x};
const nmv=val('nm_'+k);if(nmv!==undefined)d.name=nmv.trim();const on=chk('on_'+k);if(on!==undefined&&(c.canOff||!c.on))put('on',on);
put('prio',chk('pr_'+k));put('show',chk('sd_'+k));
if(c.t!='w'){if(isT(c))put('own',chk('to_'+k));const lo=document.getElementById('lo_'+k),hi=document.getElementById('hi_'+k);
if(lo&&hi&&!lo.disabled){d.hasLo=lo.value===''?0:1;d.hasHi=hi.value===''?0:1;put('lo',m1000(lo.value));put('hi',m1000(hi.value))}}
if(c.t=='v'){put('gain',val('ga_'+k));put('offset',val('os_'+k))}
if(c.t=='i'){put('onMa',m1000(val('on_a_'+k)));put('offMa',m1000(val('of_a_'+k)));put('onMs',val('on_t_'+k));put('offMs',val('of_t_'+k));put('gain',val('ga_'+k));if(c.ina){put('shunt',m1000(val('sh_'+k)));put('inv',chk('iv_'+k))}}
Object.assign(d,wordsData(c));
return d}
function saveCh(id){const k=kk(id),c=allCh(cards).find(x=>x.id==id);act('m_'+k,async()=>{if(c&&c.t=='w')await post('/api/sensors/config',{waterOn:chk('on_'+k),waterPeriodS:val('wPer'),waterWetOhm:val('wWet'),waterDryOhm:val('wDry'),waterOnDelayS:val('wOnD'),waterOffDelayS:val('wOffD')});const t=await post('/api/sensors/channel',cardData(id));await sensors();return t})}
function shLim(k){const r=+val('sh_'+k);$('sl_'+k).textContent=r>0?'limit '+(81.92/r).toFixed(2)+' A':''}
// System card: the system voltage; the simple summary pump is the first current channel with Priority (D111).
function mainLine(k){const c=allCh(k).find(x=>x.id==k.main);return 'Simple summary pump: '+(k.mainPrio&&c?esc(nm(c))+' ('+esc(c.id)+')':'none')+' (first current channel with Priority)'}
function sysChanges(){const c=[],nv=$('nomV').value;
if(+nv!=cards.nominalV)c.push(['/api/sensors/config',{nominalV:nv},'System voltage saved: '+nv+' V, voltage alarm limits set for it.']);return c}
async function sysSave(){const c=sysChanges();if(!c.length)return 'No change';const out=[];for(const x of c){await post(x[0],x[1]);out.push(x[2])}await sensors();return out.join(' ')}
function saveSys(){act('sysMsg',sysSave)}
function saveTemps(){act('tlMsg',async()=>{const t=await post('/api/sensors/config',{tempLow:m10($('tLow').value),tempHigh:m10($('tHigh').value)});await sensors();return t})}
function saveRec(){act('recMsg',async()=>{const t=await post('/api/sensors/config',{stepMv:$('stMv').value,stepMc:$('stMc').value,gapS:$('gap').value,pumpLongMin:$('pLong').value});if($('prof').value!=cfg.profile)await post('/api/log/settings',{profile:$('prof').value});await sensors();return t})}
function probe(dev){act('pr_'+dev,async()=>{const t=await post('/api/sensors/probe');await sensors();return t})}
function calV(id,src){const k=kk(id);act('ca_'+k,async()=>{const t=await post('/api/sensors/calibrate',{src:src,ref_mv:m1000(val('cm_'+k))});await sensors();return t})}
function calI(id,src){const k=kk(id);act('ca_'+k,async()=>{const t=await post('/api/sensors/calibrate',{src:src,ref_ma:m1000(val('cm_'+k))});await sensors();return t})}
function zeroCh(id,src){const k=kk(id);act('cz_'+k,async()=>{const t=await post('/api/sensors/zero',{src:src});await sensors();return t})}
// ---- Channels for the server (D108, D111): what goes out; names, Priority, norms and words are in the cards ----
let chList=[];
const SRV={v2:'v2 (names, Priority, normal ranges and words from this board)',D108:'D108 (older server: names cut to 20 bytes, no words)',none:'none (the server does not ask for channels)'};
function chRow(c){const i=c.t=='i',id=esc(c.id),val2=c.t=='w'?(c.v===null?'—':c.v?'wet':'dry'):c.t=='v'?num(c.v,2,' V'):i?num(c.v,c.ina?3:2,' A'):c.t=='h'?num(c.v,1,' %'):num(c.v,1,' °C');
return '<div class="chc"><div class="chh"><b>'+id+' · journal '+ex(c.src)+'</b><span class="big">'+val2+'</span></div><div>Priority: '+(c.prio?'<b>on</b>':'off · value only')+'</div></div>'}
function chShow(s){chList=s.channels||[];$('chSrv').textContent='Server: '+(SRV[s.chServer]||s.chServer||'—');$('chRows').innerHTML=chList.map(chRow).join('')||'<p class="hint">No channels found yet.</p>'}
function renumber(){if(confirm('Renumber the temperature sensors? Names on the server follow the numbers.'))act('rnMsg',async()=>{const t=await post('/api/sensors/renumber');sensors();return t})}

async function logStats(){try{const l=await get('/api/log/stats');$('lGrid').innerHTML=stat('Filled',l.segments+' / '+l.maxSegments+' segments')+stat('Records written',l.nextSeq-1)+stat('Written last 24 h',(l.bytes24h/1024).toFixed(1)+' KB'+(l.fullDay?'':' (since start)'))+
stat('Unsent to server',l.unsent)+stat('Profile',l.profile)+stat('Daily summaries',l.summaries)+stat('Epoch',l.epoch)+stat('Write errors',l.writeErrors,l.writeErrors?'bad':'');$('lPct').value=l.logPct}catch(e){$('lMsg').textContent=e.message}}
function saveLogPct(){act('lMsg',async()=>{const t=await post('/api/log/settings',{logPct:$('lPct').value});logStats();return t})}
function clearLog(){act('clrMsg',async()=>{const t=await post('/api/log/clear',{confirm:$('clrWord').value.trim()});$('clrWord').value='';logStats();return t})}
const C409='already linked to another account: remove this boat on the website first';
const C403='This device or e-mail is not allowed to connect. Contact support.';
const CERR={conflict:C409,limit:'Limit reached: ask the administrator to raise your limit',blocked:C403,invalid:'The server did not accept this e-mail address.'};
const CRETRY={toomany:'Too many e-mails for now. The board will try again by itself.',mailnotsent:'The e-mail could not be sent. The board will try again by itself.',mailoff:'E-mail is not set up on the server: the problem is on the server side, not on this board. The board will keep trying; tell the server administrator.',noserver:'No connection to the server. The board will try again by itself.'};
const chServer=c=>c.channels===null||c.channels===undefined?'not asked (server without channels)':c.channelsSent?'stored, rev '+c.channels+(c.channelsV==2?' (v2)':''):'not stored yet';
let cTimer=0,cLast=null,cBusy=false,cEdited=false,cErr='',cRetry=false;
function cAns(c){if(c.claimResult=='sent'){cEdited=false;cErr=''}else cErr=CERR[c.claimResult]||('Could not reach the server'+(c.lastStatus?' (answer '+c.lastStatus+')':'')+'. Try again later.')}
// 429 / 502 / 503 / no answer on claim: the board repeats it by itself; the hint stays until its final answer (then shown as usual).
function cRes(c){const r=c.claimResult,w=r in CRETRY,was=cRetry;
if(cBusy&&r!='queued'){cBusy=false;cAns(c)}else if(!cBusy&&was&&!w&&r!='queued'){if(r=='idle')cErr='';else cAns(c)}
cRetry=w&&!cBusy;if(cRetry)cErr=CRETRY[r]+(c.claimRetryInS?' Next try in '+dur(c.claimRetryInS)+'.':'')}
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
$('cGrid').innerHTML=stat('State',state,c.conflict||c.blocked?'bad':c.registered?'ok':'warn')+stat('Server',c.connected?'connected':'not connected',c.connected?'ok':'warn')+stat('Last send',c.lastSendUtc?fmtT(c.lastSendUtc):'never')+stat('Unsent records',c.unsent)+stat('Signal good for sending',c.goodLink?'yes':'no')+stat('Channels on the server',chServer(c))+(c.retryInS?stat('Next try in',dur(c.retryInS)):'');
$('cNote').textContent='Device '+c.deviceId+'. The log is sent when Wi-Fi is connected, the signal is -75 dBm or better for a minute and the time is confirmed.';
cRes(c);cShow()}catch(e){$('cNote').textContent=e.message}
if(tab=='cloud')cTimer=setTimeout(cloud,cBusy?1000:3000)}
async function claim(){if(cBusy)return;if(!$('cEmail').value.trim()){cErr='Enter the owner\'s e-mail first.';cShow();return}cBusy=true;cErr='';cShow();
try{await post('/api/cloud/claim',{email:$('cEmail').value.trim()});setTimeout(cloud,1000)}catch(e){cBusy=false;cErr=e.message;cShow()}}
function cSync(){if(!cLast)return;const on=cLast.sync?0:1;$('sBtn').disabled=true;act('sMsgC',async()=>{const t=await post('/api/cloud/sync',{on:on});await cloud();$('sBtn').disabled=false;return t})}
function unlink(){act('ulMsg',async()=>{const t=await post('/api/cloud/unlink',{confirm:$('cWord').value.trim()});$('cWord').value='';cErr='';cEdited=true;setTimeout(cloud,1500);return t})}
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
