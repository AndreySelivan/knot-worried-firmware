// Every request of the page carries X-YM-Page: 1 (D103), run by tests/page/run.sh in JavaScriptCore with a stub DOM.
// The marker line below is replaced by the page's script before running.
var els={},fails=0,checks=0,calls=[],xhr=null;
function el(id){return els[id]||(els[id]={id:id,value:'',textContent:'',innerHTML:'',className:'',disabled:false,style:{},dataset:{},classList:{toggle:function(){}},insertAdjacentHTML:function(){},files:[]})}
var document={getElementById:el,querySelectorAll:function(){return []}};
function setTimeout(){return 0}function clearTimeout(){}function setInterval(){}
function fetch(u,o){calls.push({u:u,o:o||{}});return {then:function(){return this},catch:function(){}}}
function URLSearchParams(d){this.d=d}
function FormData(){this.append=function(){}}
function XMLHttpRequest(){xhr=this;this.h={};this.upload={};this.open=function(m,u){this.m=m;this.u=u};
  this.setRequestHeader=function(k,v){this.h[k]=v};this.send=function(){this.sent=true}}
var location={reload:function(){}};
function check(c,m){checks++;if(!c){fails++;log.push('FAIL '+m)}}
var log=[];
PAGE_SCRIPT
function hdr(c){var h=c.o.headers||{};return h['X-YM-Page']}
calls=[];get('/api/wifi/scan');
check(calls.length==1&&calls[0].u=='/api/wifi/scan'&&hdr(calls[0])=='1','GET carries the page header');
calls=[];post('/api/log/clear',{confirm:'CLEAR'});
check(calls.length==1&&calls[0].o.method=='POST'&&hdr(calls[0])=='1','POST carries the page header');
check(calls[0].o.headers['Content-Type']=='application/x-www-form-urlencoded','POST keeps its content type');
el('oFile').files=[{name:'x.ymfw'}];upload();
check(xhr&&xhr.m=='POST'&&xhr.u=='/api/ota'&&xhr.h['X-YM-Page']=='1'&&xhr.sent,'firmware upload carries the page header');
log.push(checks+' checks, '+fails+' failures');
log.join('\n');
