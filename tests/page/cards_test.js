// Sensors page by device (D109): summary rows, device blocks, cards, not-found block, card form data.
// Run by tests/page/run.sh in JavaScriptCore with a stub DOM; the marker line is replaced by the page's script.
var els={},fails=0,checks=0;
function el(id){return els[id]||(els[id]={id:id,value:'',textContent:'',innerHTML:'',className:'',disabled:false,checked:false,style:{},dataset:{},classList:{toggle:function(){}},insertAdjacentHTML:function(){}})}
var document={getElementById:el,querySelectorAll:function(){return []}};
function setTimeout(){return 0}function clearTimeout(){}function setInterval(){return 0}function clearInterval(){}
function fetch(){return {then:function(){return this},catch:function(){}}}
function check(c,m){checks++;if(!c){fails++;log.push('FAIL '+m)}}
var log=[];var E=el;
PAGE_SCRIPT
var has=function(h,t){return h.indexOf(t)>=0};
cfg={waterPeriodS:1,waterWetOhm:50000,waterDryOhm:80000,waterOnDelayS:10,waterOffDelayS:30};
var W0={b:[],t:[]};
var K={nominalV:12,main:'ina1.i',mainPrio:true,tempLow:-100,tempHigh:600,devices:[
 {dev:'ina1',title:'INA226 #1',addr:'0x40',state:'found',found:true,ch:[
  {id:'ina1.v',t:'v',src:17,as:'Voltage 1',name:'Аккумулятор',dname:'Battery INA226 #1',v:12840,dec:2,state:'found',on:true,canOff:true,prio:true,out:false,show:true,hasLo:true,hasHi:true,lo:11800,hi:15000,
   words:{b:[11800,12200],t:['Разряжен','Внимание','Норма']},slot:0,gain:1000000,offset:0,limitMv:36000,rawUv:12843000},
  {id:'ina1.i',t:'i',src:33,as:'Current 1',name:'Bilge pump',dname:'Current INA226 #1',v:0,dec:3,state:'found',on:true,canOff:false,prio:true,out:false,show:true,hasLo:false,hasHi:true,lo:0,hi:8000,words:W0,
   slot:0,ina:true,main:true,onMa:1000,offMa:600,onMs:1000,offMs:2000,internal:false,running:false,runS:0,shunt:10000,inv:false,gain:1000000,zero:0,limitMa:8192,shuntNv:12000,signedMa:1}]},
 {dev:'ina2',title:'INA226 #2',addr:'0x41',state:'not found',found:false,ch:[
  {id:'ina2.v',t:'v',src:22,as:'',name:'',dname:'Battery INA226 #2',v:null,state:'not found',on:true,canOff:true,prio:true,words:W0},
  {id:'ina2.i',t:'i',src:39,as:'',name:'',dname:'Current INA226 #2',v:null,state:'off',on:false,canOff:true,prio:false,words:W0}]},
 {dev:'clamps',title:'HSTS016L clamps',addr:'ADS1115 #2 0x49',state:'found',found:true,ch:[
  {id:'clamp1.i',t:'i',src:35,as:'',name:'',dname:'Clamp 1',v:1234,dec:2,state:'beyond sensor range',on:true,canOff:true,prio:true,show:true,hasLo:false,hasHi:false,lo:0,hi:0,words:W0,slot:2,ina:false,main:false,onMa:1000,offMa:600,onMs:1000,offMs:2000,internal:false,running:true,runS:75,gain:1000000,zero:2500000,limitMa:50000,nodeUv:1217000,input:'ADS1115 #2 A0'},
  {id:'clamp2.i',t:'i',src:34,as:'Current 2',name:'',dname:'Clamp 2',v:null,dec:2,state:'no signal',on:true,canOff:true,prio:false,show:false,hasLo:false,hasHi:false,lo:0,hi:0,words:W0,slot:1,ina:false,onMa:1000,offMa:600,onMs:1000,offMs:2000,gain:1000000,zero:2500000,limitMa:50000,nodeUv:0,input:'ADS1115 #2 A1'}]},
 {dev:'temps',title:'DS18B20 temperature',addr:'1-Wire',state:'found',found:true,ch:[
  {id:'t1',t:'t',src:49,name:'Engine room',dname:'Temperature 1',v:21500,dec:1,state:'found',on:true,canOff:false,prio:true,show:true,hasLo:true,hasHi:true,lo:-10000,hi:60000,words:W0,rom:'28-0316A4F2B1C3',own:false}]},
 {dev:'sht',title:'SHT31 temperature and humidity',addr:'0x44',state:'found',found:true,ch:[
  {id:'sht1.h',t:'h',src:65,name:'',dname:'Humidity',v:64200,dec:1,state:'found',on:true,canOff:false,prio:false,show:true,hasLo:true,hasHi:true,lo:20000,hi:80000,words:W0}]},
 {dev:'water',title:'Bilge water sensor',addr:'',state:'found',found:true,ch:[{id:'w1',t:'w',src:81,name:'Трюм',dname:'Bilge water',v:0,dec:0,state:'found',on:true,canOff:true,prio:true,show:true,words:{b:[],t:['Сухо','Вода!']}}]}]};
cardsDraw(K);
// 1. Summary: one line per channel with its name or default name (table 4.1); new state texts.
var sm=E('allRows').innerHTML;
check(has(sm,'<b>Аккумулятор</b>')&&has(sm,'12.84 V')&&has(sm,'<b>Bilge pump</b>')&&has(sm,'0.000 A'),'summary values');
check(has(sm,'<b>Battery INA226 #2</b>')&&has(sm,'class="muted">not found'),'summary: default name, device not found');
check(has(sm,'class="warn">beyond sensor range')&&!has(sm,'out of range<')&&has(sm,'class="warn">no signal')&&has(sm,'dry'),'summary states');
check(has(sm,'<b>Humidity</b>')&&has(sm,'found · value only'),'without Priority: value only');
// 2. Device blocks and cards.
var dv=E('devs').innerHTML;
check(has(dv,'INA226 #1 · 0x40')&&has(dv,'● found'),'device header');
check(has(dv,'class="dev nf"')&&has(dv,'Not found. Check the wiring (VCC, GND, SDA, SCL).')&&has(dv,"probe('ina2')")&&!has(dv,'id="cc_ina2_v"'),'not found: grey, no cards, Check again');
check(has(dv,'Reported as: Voltage 1')&&has(dv,'Reported as: its own channel · journal 0x23'),'reported as');
check(has(dv,'<b>Аккумулятор · ina1.v</b>')&&has(dv,'id="nm_ina1_v" value="Аккумулятор" placeholder="Battery INA226 #1"')&&has(dv,'Shown here and on the server. <span id="nc_ina1_v">22 / 32 bytes</span>'),'name at the top, byte counter, default as placeholder');
check(!has(dv,'>Pump</label>')&&has(dv,'id="pr_ina1_v" checked onchange="prioCh(\'ina1.v\')">Priority</label>')&&has(dv,'On: the normal range applies; the server will tell you if the channel stays out of range for 10 minutes. Off: the value is only shown.')&&!has(dv,'e-mail'),'Priority instead of Pump; no e-mail promised');
check(has(dv,'Off: the value is only shown. + pump runs and run time are counted.'),'current: pump hint');
check(has(dv,'id="sd_ina1_v" checked>Show on dashboard')&&has(dv,'id="sd_clamp2_i">Show on dashboard'),'show on dashboard');
check(has(dv,'id="on_ina1_i" checked disabled')&&has(dv,'Simple summary pump: always read.'),'summary pump cannot be switched off');
check(has(dv,'id="lo_ina1_v" type="number" step="0.01" value="11.80"')&&has(dv,'id="hi_ina1_v" type="number" step="0.01" value="15.00"'),'voltage norm');
check(has(dv,'id="lo_ina1_i" type="number" step="0.01" value=""')&&has(dv,'value="8.00"')&&has(dv,'Leave empty to count pump runs only.'),'current norm optional');
check(has(dv,'id="nr_clamp2_i" style="display:none"')&&has(dv,'id="pb_clamp2_i" style="display:none"')&&has(dv,'id="pb_ina1_i" style="display:block"'),'without Priority: norm and pump hidden');
check(has(dv,'Normal: dry.'),'water norm');
check(has(dv,'limit 8.19 A')&&has(dv,'Shunt: +0.012 mV')&&has(dv,'Node: 1.2170 V')&&has(dv,'Input: ADS1115 #2 A0'),'diagnostics');
check(has(dv,'Running 1 min 15 s')&&has(dv,'<summary>Pump thresholds and delays</summary>')&&has(dv,'<summary>Calibration</summary>')&&has(dv,'Calibrate zero (pump off)'),'pump and calibration sections');
check(has(dv,'ROM: 28-0316A4F2B1C3')&&has(dv,'Common range (-10…60 °C)')&&has(dv,'id="lo_t1" type="number" step="0.1" disabled value="-10.0"')&&has(dv,'Renumber (forget absent sensors)'),'DS18B20 card');
check(has(dv,'Check every, s (1–10)')&&has(dv,'Water below, Ω'),'water card');
check(has(dv,"saveCh('ina1.i')")&&has(dv,'id="m_ina1_i"'),'save per card');
// 3. Words: rows, preview, water dry / wet.
check(has(dv,'<summary>Words instead of numbers</summary>')&&has(dv,'id="wt2_ina1_v"')&&has(dv,'value="Норма"')&&has(dv,'id="wb1_ina1_v"')&&has(dv,'value="12.20"'),'word rows');
check(has(dv,'now: 12.84 V → Норма · 12.84 V'),'preview');
check(has(dv,'Word for dry')&&has(dv,'value="Вода!"'),'water words');
var c1=allCh(K)[0];
check(wordOf(Object.assign({},c1,{v:11790}))=='Разряжен'&&wordOf(Object.assign({},c1,{v:11800}))=='Внимание'&&wordOf(Object.assign({},c1,{v:12194}))=='Внимание'&&wordOf(Object.assign({},c1,{v:12195}))=='Норма','words by the rounded value (11.2 example)');
check(wordOf(Object.assign({},c1,{v:null}))===null&&wordOf(allCh(K)[1])===null,'no value or no words: no word');
// 4. System: the simple summary pump line, no choice.
check(has(E('mainLine').innerHTML,'Simple summary pump: Bilge pump (ina1.i) (first current channel with Priority)'),'summary pump line');
K.mainPrio=false;cardsDraw(K);
check(has(E('mainLine').innerHTML,'Simple summary pump: none'),'no current channel with Priority');
cards=K;E('nomV').value='12';
check(sysChanges().length==0,'nothing changed: nothing sent');
E('nomV').value='24';var ch=sysChanges();
check(ch.length==1&&ch[0][0]=='/api/sensors/config'&&ch[0][1].nominalV=='24','system voltage only');
// 5. Card form data: that card's fields in API units (milli of the value unit for the norm).
E('nm_ina1_i').value=' Трюмная помпа ';E('pr_ina1_i').checked=true;E('sd_ina1_i').checked=true;E('lo_ina1_i').value='';E('hi_ina1_i').value='8';
E('on_a_ina1_i').value='1.5';E('of_a_ina1_i').value='0.8';E('on_t_ina1_i').value='700';E('of_t_ina1_i').value='3000';
E('sh_ina1_i').value='0.5';E('iv_ina1_i').checked=true;E('ga_ina1_i').value='1010000';E('on_ina1_i').checked=false;
var d=cardData('ina1.i');
check(d.id=='ina1.i'&&d.name=='Трюмная помпа'&&d.prio==1&&d.show==1&&d.hasLo==0&&d.hasHi==1&&d.lo===undefined&&d.hi==8000,'current: name, Priority, norm');
check(d.onMa==1500&&d.offMa==800&&d.onMs=='700'&&d.offMs=='3000'&&d.shunt==500&&d.inv==1&&d.gain=='1010000'&&d.pump===undefined,'current: pump and shunt');
check(d.on===undefined&&d.wn===0,'summary pump: no on field; no words');
E('lo_ina1_v').value='11.5';E('hi_ina1_v').value='14.6';E('on_ina1_v').checked=true;E('pr_ina1_v').checked=true;
E('wt0_ina1_v').value='Low';E('wt1_ina1_v').value='OK';E('wb0_ina1_v').value='12.2';E('wt2_ina1_v').value='';E('wt3_ina1_v').value='';
d=cardData('ina1.v');
check(d.lo==11500&&d.hi==14600&&d.hasLo==1&&d.hasHi==1&&d.on==1&&d.shunt===undefined,'voltage card data');
check(d.wn==2&&d.wt0=='Low'&&d.wt1=='OK'&&d.wb0==12200&&d.wb1===undefined,'voltage words');
E('wt0_ina1_v').value='';d=cardData('ina1.v');
check(d.wn===0&&d.wt0===undefined,'words cleared');
E('to_t1').checked=true;E('lo_t1').value='2.5';E('hi_t1').value='35';E('lo_t1').disabled=false;
d=cardData('t1');
check(d.own==1&&d.lo==2500&&d.hi==35000,'temperature card data');
E('lo_t1').disabled=true;d=cardData('t1');
check(d.lo===undefined&&d.hasLo===undefined,'common range: not sent from the card');
E('pr_sht1_h').checked=true;E('lo_sht1_h').value='30';E('hi_sht1_h').value='75';
d=cardData('sht1.h');
check(d.prio==1&&d.lo==30000&&d.hi==75000,'humidity card data');
E('wt0_w1').value='Сухо';E('wt1_w1').value='Вода!';d=cardData('w1');
check(d.wn==2&&d.wt1=='Вода!'&&d.wb0===undefined&&d.lo===undefined,'water words, no bounds');
// 6. Priority on with empty fields: the defaults of section 14 (0.9 / 1.25 x system voltage).
cards=Object.assign({},K,{nominalV:24});var hv=allCh(K)[0];
E('pr_ina1_v').checked=true;E('lo_ina1_v').value='';E('hi_ina1_v').value='';E('lo_ina1_v').disabled=false;prioCh('ina1.v');
check(E('lo_ina1_v').value=='21.60'&&E('hi_ina1_v').value=='30.00'&&E('nr_ina1_v').style.display=='block','voltage defaults');
E('pr_sht1_h').checked=true;E('lo_sht1_h').value='';E('hi_sht1_h').value='';E('lo_sht1_h').disabled=false;prioCh('sht1.h');
check(E('lo_sht1_h').value=='20.0'&&E('hi_sht1_h').value=='80.0','humidity defaults');
E('lo_ina1_v').value='11';E('hi_ina1_v').value='';prioCh('ina1.v');
check(E('lo_ina1_v').value=='11'&&E('hi_ina1_v').value=='','a set field is kept');
E('pr_ina1_i').checked=true;E('lo_ina1_i').value='';E('hi_ina1_i').value='';prioCh('ina1.i');
check(E('lo_ina1_i').value==''&&E('hi_ina1_i').value==''&&E('pb_ina1_i').style.display=='block','current: no default, pump block shown');
E('pr_ina1_i').checked=false;prioCh('ina1.i');
check(E('pb_ina1_i').style.display=='none'&&E('nr_ina1_i').style.display=='none','Priority off: hidden');
check(u8len('Трюмная помпа')==25&&u8len('abc')==3,'byte count');
log.join('\n')+(log.length?'\n':'')+checks+' checks, '+fails+' failures'
