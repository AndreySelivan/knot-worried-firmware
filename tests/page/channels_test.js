// Channels card (D108): a card per listed channel, form data for
// POST /api/sensors/channels. Run by tests/page/run.sh in JavaScriptCore with a stub DOM.
var els={},fails=0,checks=0;
function el(id){return els[id]||(els[id]={id:id,value:'',textContent:'',innerHTML:'',className:'',disabled:false,checked:false,style:{},dataset:{},classList:{toggle:function(){}},insertAdjacentHTML:function(){}})}
var document={getElementById:el,querySelectorAll:function(){return []}};
function setTimeout(){return 0}function clearTimeout(){}function setInterval(){}
function fetch(){return {then:function(){return this},catch:function(){}}}
function check(c,m){checks++;if(!c){fails++;log.push('FAIL '+m)}}
var log=[];var E=el;
PAGE_SCRIPT
var has=function(h,t){return h.indexOf(t)>=0};
var s={presence:{ina2:'ok'},chServer:'v2',channels:[
 {id:'ina1.v',t:'v',src:17,v:12840,prio:true},
 {id:'ina1.i',t:'i',src:33,v:0,ina:true,prio:true},
 {id:'ina2.i',t:'i',src:39,v:2345,ina:true,prio:false},
 {id:'clamp2.i',t:'i',src:34,v:null,ina:false,prio:true},
 {id:'t1',t:'t',src:49,v:-2450,prio:true},
 {id:'w1',t:'w',src:81,v:1000,prio:true}]};
// 1. Rows: id, journal code, value, Priority; no name fields, no pump marks, no Save (all in the cards, D111).
chShow(s);
var h=E('chRows').innerHTML;
check(has(h,'<b>ina2.i · journal 0x27</b><span class="big">2.345 A</span>')&&has(h,'Priority: off · value only'),'ina2.i row');
check(has(h,'<b>ina1.v · journal 0x11</b><span class="big">12.84 V</span></div><div>Priority: <b>on</b>'),'ina1.v row');
check(!has(h,'<table')&&!has(h,'<input')&&!has(h,'Local name')&&!has(h,'Pump'),'no fields');
check(has(h,'<b>w1 · journal 0x51</b><span class="big">wet</span>')&&has(h,'<b>clamp2.i · journal 0x22</b><span class="big">—</span>'),'water and no value');
check(has(h,'-2.5 °C')||has(h,'-2.4 °C'),'temperature');
// 2. Server line.
check(E('chSrv').textContent=='Server: v2 (names, Priority, normal ranges and words from this board)','server v2');
s.chServer='D108';chShow(s);check(has(E('chSrv').textContent,'Server: D108'),'server D108');
s.chServer='none';chShow(s);check(has(E('chSrv').textContent,'Server: none'),'server none');
check(typeof chData=='undefined'&&typeof saveChannels=='undefined','no save of names / pump marks here');
// 4. Server state on the Cloud screen.
check(chServer({channels:null})=='not asked (server without channels)'&&chServer({channels:'1a2b',channelsSent:true})=='stored, rev 1a2b'&&chServer({channels:'1a2b',channelsSent:true,channelsV:2})=='stored, rev 1a2b (v2)'&&chServer({channels:'',channelsSent:false})=='not stored yet','cloud line');
log.join('\n')+(log.length?'\n':'')+checks+' checks, '+fails+' failures'
