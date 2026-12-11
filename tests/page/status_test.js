// Status screen (D109): one tile per channel switched on, in the order of the Sensors page; colour by state;
// "no signal" tiles neutral; pump line with today's runs; hint when nothing is on.
// Run by tests/page/run.sh in JavaScriptCore with a stub DOM; the marker line is replaced by the page's script.
var els={},fails=0,checks=0;
function el(id){return els[id]||(els[id]={id:id,value:'',textContent:'',innerHTML:'',className:'',disabled:false,checked:false,style:{},dataset:{},classList:{toggle:function(){}},insertAdjacentHTML:function(){}})}
var document={getElementById:el,querySelectorAll:function(){return []}};
function setTimeout(){return 0}function clearTimeout(){}function setInterval(){}
function fetch(){return {then:function(){return this},catch:function(){}}}
function check(c,m){checks++;if(!c){fails++;log.push('FAIL '+m)}}
var log=[];
PAGE_SCRIPT
var has=function(h,t){return h.indexOf(t)>=0};
var dv=function(dev,found,ch){return {dev:dev,found:found,ch:ch}};
var K={devices:[
 dv('ina1',true,[{id:'ina1.v',t:'v',name:'Battery',v:12840,dec:2,state:'found',on:true,listed:true,prio:true,out:false},
                 {id:'ina1.i',t:'i',name:'Bilge pump',v:3125,dec:3,ina:true,state:'found',on:true,listed:true,prio:true,out:false,runsToday:3,secToday:754,runsFromDay:true}]),
 dv('ina2',false,[{id:'ina2.v',t:'v',name:'',dname:'Battery INA226 #2',v:null,state:'not found',on:true,listed:false},{id:'ina2.i',t:'i',name:'',v:null,state:'off',on:false}]),
 dv('clamps',true,[{id:'clamp1.i',t:'i',name:'',dname:'Clamp 1',v:null,state:'no signal',on:true,listed:true,prio:true,runsToday:1,secToday:40,runsFromDay:false},
                   {id:'clamp2.i',t:'i',name:'Fridge',v:1234,state:'found',on:false}]),
 dv('ads1',true,[{id:'div2.v',t:'v',name:'House',v:10200,dec:2,state:'alarm',on:true,listed:true,prio:true,out:true},
                 {id:'div3.v',t:'v',name:'',dname:'Voltage 3',v:300,dec:2,state:'no voltage',on:true,listed:true,prio:true,out:true},
                 {id:'div4.v',t:'v',name:'',dname:'Voltage 4',v:300,dec:2,state:'no voltage',on:true,listed:true,prio:false,out:false}]),
 dv('temps',true,[{id:'t1',t:'t',name:'',dname:'Temperature 1',v:-2450,dec:1,state:'beyond sensor range',on:true,listed:true,prio:true,out:false},
                  {id:'t2',t:'t',name:'Fridge box',v:4000,dec:1,state:'found',on:true,listed:true,prio:false,out:false,words:{b:[5000],t:['Cold','Warm']}}]),
 dv('sht',true,[{id:'sht1.h',t:'h',name:'',dname:'Humidity',v:64200,dec:1,state:'found',on:true,listed:true,prio:false}]),
 dv('water',true,[{id:'w1',t:'w',name:'Bilge',v:1000,dec:0,state:'found',on:true,listed:true,prio:true,out:true,words:{b:[],t:['Сухо','Вода!']}}])]};
var h=tilesHtml(K);
var pos=function(t){return h.indexOf(t)};
// Only channels switched on whose device is fitted; in the order of the Sensors page.
check(!has(h,'Battery INA226 #2')&&!has(h,'ina2.i')&&!has(h,'>Fridge<'),'off and not fitted: no tile');
check(pos('Battery')<pos('Bilge pump')&&pos('Bilge pump')<pos('Clamp 1')&&pos('Clamp 1')<pos('House')&&pos('House')<pos('Temperature 1')&&pos('Temperature 1')<pos('Humidity')&&pos('Humidity')<pos('>Bilge<'),'order');
// Name (own or default of table 4.1, not the id) and value with its unit.
check(has(h,'<div class="tn">Battery</div><div class="tv">12.84 V</div>')&&has(h,'<div class="tv">3.125 A</div>'),'voltage and INA226 current');
check(has(h,'<div class="tn">Temperature 1</div>')&&!has(h,'<div class="tn">t1</div>'),'default name');
check(has(h,'<div class="tn">Humidity</div><div class="tv">64.2 %</div>'),'humidity');
// Colour: Priority green / red (= chv.o), hardware yellow, no signal neutral; without Priority neutral.
check(has(h,'tile t-ok"><div class="tn">Battery'),'normal');
check(has(h,'tile t-bad"><div class="tn">House'),'out of norm');
check(has(h,'tile t-bad"><div class="tn">Voltage 3</div><div class="tv">0.30 V</div>'),'no voltage with Priority: red');
check(has(h,'tile t-neu"><div class="tn">Voltage 4</div><div class="tv">0.30 V</div>')&&!has(h,'<div class="tp">no voltage</div>'),'no voltage without Priority: neutral with the value');
check(has(h,'tile t-warn"><div class="tn">Temperature 1</div><div class="tv">-2.5 °C</div><div class="tp">beyond sensor range</div>')||has(h,'tile t-warn"><div class="tn">Temperature 1</div><div class="tv">-2.4 °C</div><div class="tp">beyond sensor range</div>'),'hardware: yellow, reason in the small line');
check(has(h,'tile t-neu"><div class="tn">Clamp 1</div><div class="tv">no signal</div>'),'no signal: neutral');
check(has(h,'tile t-neu"><div class="tn">Humidity'),'without Priority: neutral');
// Words: the word large, the number small.
check(has(h,'tile t-bad"><div class="tn">Bilge</div><div class="tv">Вода! <small>wet</small></div>'),'water wet with words');
check(has(h,'tile t-neu"><div class="tn">Fridge box</div><div class="tv">Cold <small>4.0 °C</small></div>'),'temperature word');
K.devices[6].ch[0].v=0;K.devices[6].ch[0].out=false;K.devices[6].ch[0].words=null;
check(has(tilesHtml(K),'tile t-ok"><div class="tn">Bilge</div><div class="tv">dry</div>'),'water dry');
// Pump: one small line with today's runs and run time, on current channels with Priority.
check(has(h,'<div class="tp">Today: 3 runs, 12 min 34 s</div>'),'pump line from the day summary: Today');
check(has(h,'<div class="tp">Since start: 1 run, 40 s</div>')&&!has(h,'Today: 1 run'),'pump line counted since start: Since start');
check(!has(h.slice(pos('Battery'),pos('Bilge pump')),'Today'),'no pump line on a voltage');
K.devices[0].ch[1].prio=false;
check(!has(tilesHtml(K),'Today: 3 runs'),'no pump line without Priority');
// Nothing on.
var none={devices:[dv('ina1',true,[{id:'ina1.v',t:'v',name:'',v:null,state:'off',on:false}])]};
check(tilesHtml(none)=='<p class="none">No channels are on. Turn them on in Sensors.</p>','hint when nothing is on');
log.join('\n')+(log.length?'\n':'')+checks+' checks, '+fails+' failures'
