// Update screen states, run by tests/page/run.sh in JavaScriptCore with a stub DOM.
// The marker line below is replaced by the page's script before running.
var els={},fails=0,checks=0;
function el(id){return els[id]||(els[id]={id:id,value:'',textContent:'',innerHTML:'',className:'',disabled:false,style:{},dataset:{},classList:{toggle:function(){}},insertAdjacentHTML:function(){}})}
var document={getElementById:el,querySelectorAll:function(){return []}};
function setTimeout(){return 0}function clearTimeout(){}function setInterval(){}
function fetch(){return {then:function(){return this},catch:function(){}}}
function check(c,m){checks++;if(!c){fails++;log.push('FAIL '+m)}}
var log=[];
PAGE_SCRIPT
var E=function(id){return el(id)};
var srv0={answer:true,available:false,allowed:false,version:'',size:0,at:1794846939,wait:'no newer firmware on the server',unsafe:'',state:'idle',stateVersion:'',reason:0,result:'',fails:0,retryInS:0,received:0,total:0,bad:'',checking:false,sync:true};
function mk(o){var s={};for(var k in srv0)s[k]=srv0[k];for(var k2 in o)s[k2]=o[k2];
  st={firmware:'3.5.0',ota:{running:'app0',version:'3.5.0',state:'idle',previous:'3.4.1',lastInvalid:'',last:'',keys:[true,false],server:s}};upd()}
// 1. Current version and partition.
mk({});
check(E('oGrid').innerHTML.indexOf('3.5.0')>=0&&E('oGrid').innerHTML.indexOf('app0')>=0,'version and partition');
check(E('uGrid').innerHTML.indexOf('nothing newer')>=0,'nothing newer');
check(E('uWait').textContent=='no newer firmware on the server','wait text');
// 2. No answer from the server yet.
mk({answer:false,at:0});
check(E('uGrid').innerHTML.indexOf('no heartbeat yet')>=0,'no heartbeat yet');
mk({answer:false,at:1794846939});
check(E('uGrid').innerHTML.indexOf('not reported by the server')>=0,'older server without update');
// 3. Offer not allowed.
mk({available:true,version:'3.5.1',wait:'waiting for Update now on the website'});
check(E('uGrid').innerHTML.indexOf('3.5.1 · not allowed')>=0,'not allowed');
// 4. Allowed, waiting for a safe moment: the conditions are listed.
mk({available:true,allowed:true,version:'3.5.1',wait:'waiting for a safe moment',unsafe:'pump running, weak signal'});
check(E('uGrid').innerHTML.indexOf('3.5.1 · allowed')>=0&&E('uGrid').innerHTML.indexOf('value ok')>=0,'allowed in green');
check(E('uWait').textContent=='waiting for a safe moment: pump running, weak signal','conditions listed');
// 5. Downloading with progress.
mk({available:true,allowed:true,version:'3.5.1',state:'downloading',stateVersion:'3.5.1',received:700000,total:1400000,wait:''});
check(E('uGrid').innerHTML.indexOf('downloading · 50 %')>=0,'progress');
// 6. Failed, retry later; result in warning colour.
mk({available:true,allowed:true,version:'3.5.1',state:'failed',stateVersion:'3.5.1',reason:22,result:'3.5.1: failed (download broke off)',fails:1,retryInS:3540,wait:'last attempt failed: next try within an hour'});
check(E('uGrid').innerHTML.indexOf('3.5.1: failed (download broke off)')>=0&&E('uGrid').innerHTML.indexOf('value warn')>=0,'failed result');
check(E('uWait').textContent.indexOf('(in 59 min 0 s)')>=0,'retry time');
// 7. Rolled back: listed as skipped.
mk({available:true,allowed:true,version:'3.5.1',state:'rolled_back',stateVersion:'3.5.1',reason:2,result:'3.5.1: rolled_back (no heartbeat within 10 min)',bad:'3.5.1',wait:'this version was rolled back: waiting for a newer one'});
check(E('uGrid').innerHTML.indexOf('Rolled back, skipped')>=0&&E('uGrid').innerHTML.indexOf('no heartbeat within 10 min')>=0,'rolled back');
// 8. Confirmed result in green.
mk({state:'confirmed',stateVersion:'3.5.1',result:'3.5.1: confirmed'});
check(E('uGrid').innerHTML.indexOf('3.5.1: confirmed')>=0&&E('uGrid').innerHTML.indexOf('value ok')>=0,'confirmed');
// 9. Check now pressed; sending off.
mk({checking:true});
check(E('uWait').textContent.indexOf('Asking the server… ')==0,'checking');
mk({sync:false});
check(E('uWait').textContent=='Sending to the server is off (Cloud screen).','sync off');
// 10. Server text is escaped.
mk({available:true,version:'<b>9</b>',wait:''});
check(E('uGrid').innerHTML.indexOf('<b>9</b>')<0,'escaped');
// 11. Core dump found at this start (D114): shown in warning colour, escaped; absent when there is none.
mk({});
check(E('oGrid').innerHTML.indexOf('Crash before this start')<0,'no crash line');
st.ota.crash='task t_sync, PC 0x42001234, cause 29 <x>';upd();
check(E('oGrid').innerHTML.indexOf('Crash before this start')>=0&&E('oGrid').innerHTML.indexOf('0x42001234')>=0&&E('oGrid').innerHTML.indexOf('value warn')>=0,'crash line');
check(E('oGrid').innerHTML.indexOf('<x>')<0,'crash escaped');
log.push(checks+' checks, '+fails+' failures');
log.join('\n');
