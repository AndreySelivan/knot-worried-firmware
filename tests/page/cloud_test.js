// Cloud screen states, run by tests/page/run.sh in JavaScriptCore with a stub DOM.
// The marker line below is replaced by the page's script before running.
var els={},fails=0,checks=0;
function el(id){return els[id]||(els[id]={id:id,value:'',textContent:'',innerHTML:'',className:'',disabled:false,style:{},dataset:{},classList:{toggle:function(){}},insertAdjacentHTML:function(){}})}
var document={getElementById:el,querySelectorAll:function(){return []}};
function setTimeout(){return 0}function clearTimeout(){}function setInterval(){}
function fetch(){return {then:function(){return this},catch:function(){}}}
function check(c,m){checks++;if(!c){fails++;log.push('FAIL '+m)}}
var log=[];
PAGE_SCRIPT
var base={sync:true,conflict:false,registered:true,claim:'none',email:'',claimSentAt:0,claimResult:'idle',lastStatus:200};
function mk(o){var c={};for(var k in base)c[k]=base[k];for(var k2 in o)c[k2]=o[k2];return c}
var E=function(id){return el(id)};
// 1. Sending indicator: text, colour class, only the opposite button.
cLast=mk({sync:true});cShow();
check(E('sInd').textContent=='Sending: ON'&&E('sInd').className=='ind on','ON indicator');
check(E('sBtn').textContent=='Turn OFF','Turn OFF button');
cLast=mk({sync:false});cShow();
check(E('sInd').textContent=='Sending: OFF'&&E('sInd').className=='ind off','OFF indicator');
check(E('sBtn').textContent=='Turn ON','Turn ON button');
// 2. Not linked: large "Not linked", button active (also with an empty field: pressing asks for the address).
cLast=mk({});cBusy=false;cEdited=false;cErr='';E('cEmail').value='';cShow();
check(E('cState').textContent=='Not linked'&&E('cState').className=='lst','not linked state');
check(!E('cLink').disabled,'not linked: button active');
claim();
check(E('cMsg').textContent=="Enter the owner's e-mail first."&&!cBusy,'empty field: asks for the address');
cErr='';E('cEmail').value='owner@example.com';cBtn();
check(!E('cLink').disabled,'address: active');
// Pressed: blocked at once, until the answer.
cBusy=true;cShow();
check(E('cLink').disabled&&E('cMsg').textContent.indexOf('Sending')==0,'blocked while sending');
// email_sent: pending with the address as typed; disabled until the field changes.
cBusy=false;cEdited=false;cLast=mk({claim:'pending',email:'o***@example.com',sentTo:'owner@example.com',claimSentAt:1794438896,claimResult:'sent'});cShow();
check(E('cLink').disabled,'pending: disabled');
check(E('cState').textContent=='Link sent to owner@example.com — waiting for confirmation'&&E('cState').className=='lst warn','pending text with typed address');
check(E('cForm').style.display=='flex','pending: form shown');
cEdited=true;cBtn();
check(!E('cLink').disabled,'pending: enabled after the field changed');
// After a restart of the board: only the masked address is known.
cEdited=false;E('cEmail').value='';cLast=mk({claim:'pending',email:'o***@example.com',sentTo:''});cShow();
check(E('cState').textContent=='Link sent to o***@example.com — waiting for confirmation','pending after restart: masked');
check(E('cLink').disabled,'pending after restart: disabled until typed');
E('cEmail').value='other@example.com';cEdited=true;cBtn();
check(!E('cLink').disabled,'typing enables');
// Errors: button active again, message shown.
cLast=mk({});cEdited=true;cErr=CERR.conflict;E('cEmail').value='owner@example.com';cShow();
check(!E('cLink').disabled&&E('cMsg').textContent==C409,'409 message, button active');
// Server answers to the Link button (D102): the text for each claimResult.
function answer(o){cBusy=true;cErr='';cRes(mk(o));cShow();return E('cMsg').textContent}
check(answer({claimResult:'limit',lastStatus:403})=='Limit reached: ask the administrator to raise your limit'&&!cBusy&&!E('cLink').disabled,'403 Limit reached message, button active');
check(answer({claimResult:'blocked',lastStatus:403})=='This device or e-mail is not allowed to connect. Contact support.'&&!E('cLink').disabled,'403 Not available message');
check(answer({claimResult:'failed',lastStatus:403})=='Could not reach the server (answer 403). Try again later.','other 403: general message');
check(answer({claimResult:'conflict',lastStatus:409})==C409,'409 message');
// 429 / 502 / 503: the board repeats the claim by itself; the hint names the next try; 503 points at the server.
check(answer({claimResult:'toomany',lastStatus:429,claimRetryInS:60})=='Too many e-mails for now. The board will try again by itself. Next try in 1 min 0 s.'&&!E('cLink').disabled,'429: repeat hint, button active');
check(answer({claimResult:'mailnotsent',lastStatus:502,claimRetryInS:120})=='The e-mail could not be sent. The board will try again by itself. Next try in 2 min 0 s.','502: repeat hint');
var m503=answer({claimResult:'mailoff',lastStatus:503,claimRetryInS:60});
check(m503.indexOf('the problem is on the server side, not on this board')>0&&m503.indexOf('Next try in 1 min 0 s.')>0,'503: server-side hint');
check(answer({claimResult:'noserver',lastStatus:-1,claimRetryInS:60})=='No connection to the server. The board will try again by itself. Next try in 1 min 0 s.'&&!E('cLink').disabled,'no answer: repeat hint');
check(answer({claimResult:'failed',lastStatus:500})=='Could not reach the server (answer 500). Try again later.','other 5xx: general message');
// While the board repeats: the countdown follows the board; the final answer replaces the hint without a click.
cBusy=false;cErr='';cRetry=false;
cRes(mk({claimResult:'mailoff',lastStatus:503,claimRetryInS:30}));cShow();
check(E('cMsg').textContent.indexOf('Next try in 30 s.')>0,'repeat countdown without a click');
cRes(mk({claim:'pending',email:'o***@example.com',claimResult:'sent'}));cShow();
check(E('cMsg').textContent==''&&!cRetry,'repeat accepted: hint gone');
cRes(mk({claimResult:'toomany',lastStatus:429,claimRetryInS:60}));cRes(mk({claimResult:'conflict',lastStatus:409}));cShow();
check(E('cMsg').textContent==C409,'repeat ends in 409: its message');
cRes(mk({claimResult:'noserver',lastStatus:-1,claimRetryInS:120}));cShow();
check(E('cMsg').textContent=='No connection to the server. The board will try again by itself. Next try in 2 min 0 s.','no answer during the repeat: its hint');
cRes(mk({claimResult:'invalid',lastStatus:422}));cShow();
check(E('cMsg').textContent=='The server did not accept this e-mail address.'&&!cRetry,'repeat ends in 422: its message');
cRes(mk({claimResult:'toomany',lastStatus:429,claimRetryInS:60}));cRes(mk({claimResult:'idle'}));cShow();
check(E('cMsg').textContent=='','unlink during the repeat: hint gone');
cBusy=true;cErr='';cRes(mk({claimResult:'queued'}));check(cBusy,'queued: still waiting');cBusy=false;
// Blocked state in the grid; it wins over the other states and goes away when the server lets it in.
check(cState(mk({blocked:true}))=='This device or e-mail is not allowed to connect. Contact support.','blocked state text');
check(cState(mk({blocked:true,conflict:true}))==C403,'blocked over conflict');
check(cState(mk({blocked:false}))=='Registered'&&cState(mk({blocked:true,sync:false}))=='Sending off','not blocked / sending off');
cErr='';
// Linked: green tick, form and button hidden.
cErr='';cEdited=false;cLast=mk({claim:'linked',email:'o***@example.com'});cShow();
check(E('cState').textContent=='✔ Linked to o***@example.com'&&E('cState').className=='lst ok','linked: green tick');
check(E('cForm').style.display=='none'&&E('cHelp').style.display=='none','linked: button hidden');
// Yacht removed on the website (linked -> none): back to "Not linked", button active.
cLast=mk({claim:'none',email:''});cShow();
check(E('cState').textContent=='Not linked'&&E('cForm').style.display=='flex'&&!E('cLink').disabled,'removed: not linked, active');
log.push(checks+' checks, '+fails+' failures');
log.join('\n');
