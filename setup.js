'use strict';
// D4: the existing sampling and save owner, with saved bindings separate from drafts.
const deviceView=document.getElementById('deviceView'),LX=window.LixingComponents;
const $=selector=>deviceView.querySelector(selector),names={steering:'方向盘',throttle:'油门',brake:'刹车',handbrake:'手刹',handbrake2:'第二手刹'};
let cfg={},state={},learning=null,buttonLearning=false,previousButtons=[],active=document.body.classList.contains('standalone-device')&&new URLSearchParams(location.search).get('embedded')!=='1',pollTimer=null,deviceStream=null,deviceDeadline=null,saving=false,baseline='',loaded=false;
let configToken=null,disposed=false,pollEpoch=0,pollRequest=null,configEpoch=0,configRequest=null,saveRequest=null,saveUncertain=false,resumeButtons=false;
function text(selector,value){const node=$(selector);if(node.textContent!==value)node.textContent=value;}
const bindings={};let savedSettings={};
function message(value,error=false){text('#message',value);$('#message').hidden=!value;$('#message').dataset.tone=error?'danger':'info';$('#message').setAttribute('role',error?'alert':'status');}
function mapping(k,value=cfg){return k==='handbrake2'?value.inputs?.handbrakeInputs?.[1]:k==='handbrake'&&value.inputs?.handbrakeInputs?value.inputs.handbrakeInputs[0]:value.inputs?.[k];}
function data(){const inputs={};for(const[k,v]of Object.entries(bindings))if(k!=='handbrake2')inputs[k]=v;if(bindings.handbrake2){inputs.handbrakeInputs=[bindings.handbrake,bindings.handbrake2];delete inputs.handbrake;}return {inputs,steeringRange:Number($('#range').value),buttonMap:cfg.buttonMap||[],ledObserver:ledSwitch.checked};}
function changed(){return loaded&&JSON.stringify(data())!==baseline;}
function refreshActions(){
 const pending=changed(),status=saving?'正在保存…':saveUncertain?'保存结果尚未确认':learning?'正在学习'+names[learning.key]:buttonLearning?'正在学习按键':pending?'有未保存修改':'';
 text('#dirtyState',status);$('#dirtyState').hidden=!status;
 $('#save').disabled=!loaded||saving||!!learning||buttonLearning||!pending&&!saveUncertain;
 $('#learnButton').disabled=!loaded||!!learning||buttonLearning;$('#clearButton').disabled=!loaded||!!learning||buttonLearning;
}
function bindingLabel(value){
 if(!value)return '自动／游戏输入';
 const device=(state.devices||[]).find(item=>item.id===value.deviceId);
 return (device?.name?device.name+' · ':'')+value.axis+' · '+value.min+'–'+value.max+(value.invert?' · 已反向':'');
}
function refreshLabels(){
 for(const k in names){
  const saved=mapping(k,savedSettings),draft=bindings[k],sampling=learning?.key===k,pending=JSON.stringify(saved??null)!==JSON.stringify(draft??null);
  text('#value-'+k,loaded?bindingLabel(saved):'正在读取…');text('#draft-'+k,bindingLabel(draft));$('#pending-'+k).hidden=!loaded||!pending;
  $('#axis-'+k).classList.toggle('is-learning',sampling);
  $('#start-'+k).textContent=sampling?'采样中':'开始学习';$('#start-'+k).disabled=!loaded||!!learning||buttonLearning;
  $('#adopt-'+k).hidden=!sampling;$('#cancel-'+k).hidden=!sampling;$('#meter-'+k).hidden=!sampling;$('#sample-'+k).hidden=!sampling;$('#old-'+k).hidden=!sampling;
  $('#clear-'+k).disabled=!loaded||!!learning||buttonLearning||!draft;
  const inv=$('#invert-'+k);if(inv){inv.checked=!!draft?.invert;inv.disabled=!loaded||!!learning||buttonLearning||!draft;}
  text('#old-'+k,sampling?'采用前保留原绑定，采用后仍需保存。':'');
 }
 refreshActions();
}
for(const[k,label]of Object.entries(names)){
 const row=document.createElement('div');row.className='axis-row';row.id='axis-'+k;
 row.innerHTML='<div class="axis-heading"><h3>'+label+'</h3><p><span class="binding-kind">已保存</span><output id="value-'+k+'">正在读取…</output></p><p id="pending-'+k+'" class="pending-binding" hidden><span class="binding-kind">待保存</span><output id="draft-'+k+'"></output></p></div><div class="axis-actions"><label class="axis-invert"><input type="checkbox" id="invert-'+k+'" data-invert="'+k+'" disabled><span>反向</span></label><button class="lx-button" id="start-'+k+'" data-start="'+k+'">开始学习</button><button class="lx-button" id="adopt-'+k+'" data-adopt="'+k+'" hidden>采用</button><button class="lx-button" id="cancel-'+k+'" data-cancel="'+k+'" hidden>取消</button><button class="lx-button" id="clear-'+k+'" data-clear="'+k+'">恢复自动</button></div><p class="axis-learning-note" id="old-'+k+'" hidden></p><output class="axis-sample" id="sample-'+k+'" aria-live="off" hidden></output><div class="lx-progress axis-meter" role="progressbar" id="meter-'+k+'" aria-label="'+label+'采样行程" hidden><span></span></div>';
 $('#axes').append(row);
}
let slot='0';new LX.Select($('#slotSelect'),{label:'通用按键位置（旧版）',options:Array.from({length:18},(_,i)=>({value:String(i),label:'位置 '+(i+1)})),value:'0',onChange:value=>{slot=value;showButton();}});
function showButton(){const v=cfg.buttonMap?.[Number(slot)];$('#buttonResult').textContent='位置 '+(Number(slot)+1)+' ← '+(Number.isInteger(v)?'按钮 '+v:'未绑定');}
function bestSample(){return Object.values(learning?.samples||{}).filter(x=>x.max-x.min>=100).sort((a,b)=>(b.max-b.min)-(a.max-a.min))[0];}
$('#axes').onclick=e=>{
 if(!loaded)return;
 const start=e.target.dataset.start,adopt=e.target.dataset.adopt,cancel=e.target.dataset.cancel,clear=e.target.dataset.clear;
 if(clear){if(learning||buttonLearning){message('请先采用或取消当前学习',true);return;}delete bindings[clear];refreshLabels();message('已将'+names[clear]+'设为自动输入；请保存设备设置');return;}
 if(cancel){if(learning?.key!==cancel)return;learning=null;refreshLabels();message('已取消本次采样，原绑定保留');return;}
 if(adopt){
  if(learning?.key!==adopt)return;const best=bestSample();if(!best){message('没有检测到足够的轴行程，请继续操作或取消',true);return;}
  bindings[adopt]={deviceId:best.deviceId,productId:best.productId,axis:best.axis,min:best.min,max:best.max,invert:adopt!=='steering'&&best.rest>(best.min+best.max)/2};learning=null;refreshLabels();message('已采用'+names[adopt]+'新绑定；请保存设备设置');return;
 }
 if(!start||learning||buttonLearning)return;
 const samples={};for(const d of state.devices||[])for(const[a,v]of Object.entries(d.axes||{}))if(Number.isFinite(v))samples[d.id+':'+a]={deviceId:d.id,productId:d.productId,axis:a,min:v,max:v,rest:v,last:v};
 learning={key:start,samples};refreshLabels();text('#sample-'+start,'等待有效行程');UIControls.setProgress($('#meter-'+start),0);message('只操作'+names[start]+'到实际两端，然后采用；取消保留原绑定。');
};
$('#axes').onchange=e=>{
 const key=e.target.dataset?.invert;
 if(!key||!loaded||learning||buttonLearning||!bindings[key])return;
 bindings[key]={...bindings[key],invert:e.target.checked};
 refreshLabels();
 message('已更新'+names[key]+'方向设置；请保存设备设置');
};
$('#learnButton').onclick=()=>{if(!loaded||learning||buttonLearning)return;buttonLearning=true;previousButtons=(state.devices||[]).flatMap(d=>(d.buttons||[]).map(b=>d.id+':'+b));$('#cancelButton').hidden=false;refreshLabels();message('请按方向盘上的一个按钮');};
$('#cancelButton').onclick=()=>{buttonLearning=false;$('#cancelButton').hidden=true;refreshLabels();message('已取消按键学习，原映射保留');};
$('#clearButton').onclick=()=>{if(!loaded||learning||buttonLearning)return;cfg.buttonMap??=[];cfg.buttonMap[Number(slot)]=null;showButton();refreshActions();message('此通用位置已清除；请保存设备设置');};
function updateDeviceDraft(){message('');refreshActions();}
const ledSwitch=new LX.Switch($('#led'),{onChange:updateDeviceDraft});
$('#range').addEventListener('input',updateDeviceDraft);
$('#save').onclick=async()=>{
 if(saving||disposed||!loaded)return;
 let submitted=null,confirmed=false,request=null,timer=null;
 try{if(learning)throw Error('请先采用或取消当前轴学习');if(buttonLearning)throw Error('请先完成或取消按键学习');if(!configToken)throw Error('尚未连接本机输入服务，请等待设备连接后再保存');if(bindings.handbrake2&&!bindings.handbrake)throw Error('第二手刹需要同时保留第一手刹绑定');const value=data();if(!Number.isFinite(value.steeringRange)||value.steeringRange<180||value.steeringRange>2520)throw Error('总转向角应为180–2520度');
  submitted=JSON.stringify(value);request=new AbortController();saveRequest=request;saving=true;refreshActions();message('正在保存设备设置…');timer=setTimeout(()=>request.abort(),10000);
  const r=await fetch('/api/settings',{method:'POST',headers:{'Content-Type':'application/json','X-Overlay-Token':configToken},body:submitted,signal:request.signal});
  if(!r.ok){let detail;try{detail=(await r.json()).error;}catch{}confirmed=true;throw Error(detail||'保存失败：'+r.status);}
  const result=await r.json();if(result?.ok!==true)throw Error('服务未确认写入');confirmed=true;
  if(disposed||saveRequest!==request)return;baseline=submitted;savedSettings=JSON.parse(submitted);saveUncertain=false;message(changed()?'已保存本次提交；保存期间的新修改尚未保存。':'已保存设备设置');refreshLabels();
 }catch(e){if(disposed||saveRequest!==request)return;if(submitted!==null&&!confirmed){saveUncertain=true;message('保存结果尚未确认；当前设置保留，请重试保存。',true);}else message(e.message+'；当前设置保留',true);}
 finally{clearTimeout(timer);if(saveRequest===request){saveRequest=null;saving=false;if(!disposed)refreshActions();}}
};
let lastDevicePaint=-Infinity;
function acceptDeviceState(incoming){
 state=incoming;if(typeof incoming.configToken==='string')configToken=incoming.configToken;
  const now=performance.now(),paint=now-lastDevicePaint>=80;
  if(paint){lastDevicePaint=now;showLiveInput();refreshLabels();}
  if(learning){for(const d of state.devices||[])for(const[a,v]of Object.entries(d.axes||{})){if(!Number.isFinite(v))continue;const key=d.id+':'+a;const sample=learning.samples[key]??=( {deviceId:d.id,productId:d.productId,axis:a,min:v,max:v,rest:v,last:v} );sample.min=Math.min(sample.min,v);sample.max=Math.max(sample.max,v);sample.last=v;}if(paint){const best=bestSample();UIControls.setProgress($('#meter-'+learning.key),best?(best.max-best.min)/65535*100:0);text('#sample-'+learning.key,best?best.axis+' · '+best.min+'–'+best.max:'等待有效行程');}}
  const pressed=(state.devices||[]).flatMap(d=>(d.buttons||[]).map(b=>d.id+':'+b));
  if(buttonLearning&&!resumeButtons){const wheel=bindings.steering?.deviceId;for(const d of state.devices||[]){if(wheel&&d.id!==wheel)continue;const b=(d.buttons||[]).find(b=>!previousButtons.includes(d.id+':'+b));if(b){cfg.buttonMap??=[];cfg.buttonMap[Number(slot)]=b;buttonLearning=false;$('#cancelButton').hidden=true;showButton();refreshLabels();message('已采用按键；请保存设备设置');break;}}}
  previousButtons=pressed;resumeButtons=false;
}
function watchDevices(){
 if(typeof EventSource!=='function'){void poll();return;}
 let source;try{source=new EventSource('/events');}catch{void poll();return;}
 deviceStream=source;
 function unavailable(detail){
  state={};lastDevicePaint=-Infinity;resumeButtons=buttonLearning;showLiveInput();
  text('#devices',detail+'；设置与采样保留');
 }
 function armDeadline(){clearTimeout(deviceDeadline);deviceDeadline=setTimeout(()=>unavailable('暂无新的设备数据'),2000);}
 armDeadline();
 source.onmessage=event=>{
  if(deviceStream!==source||disposed||!active)return;
  let incoming;try{incoming=JSON.parse(event.data);}catch{return;}
  if(incoming&&typeof incoming.connected==='boolean'){armDeadline();acceptDeviceState(incoming);}
 };
 source.onerror=()=>{
  if(deviceStream!==source||disposed||!active)return;
  clearTimeout(deviceDeadline);unavailable('本机服务暂未连接，正在重连');
 };
}
async function poll(){
 pollTimer=null;if(!active||disposed||pollRequest)return;const epoch=pollEpoch,request=new AbortController();pollRequest=request;const timeout=setTimeout(()=>request.abort(),2000);
 try{const r=await fetch('/state',{cache:'no-store',signal:request.signal});if(!r.ok)throw Error('服务返回'+r.status);const incoming=await r.json();if(disposed||!active||epoch!==pollEpoch||pollRequest!==request)return;acceptDeviceState(incoming);
 }catch(e){if(!disposed&&active&&epoch===pollEpoch&&pollRequest===request){state={};lastDevicePaint=-Infinity;resumeButtons=buttonLearning;showLiveInput();text('#devices','本机服务暂未连接：'+(e.name==='AbortError'?'读取超时':e.message)+'；设置与采样保留');}}
 finally{clearTimeout(timeout);if(pollRequest===request){pollRequest=null;if(active&&!disposed&&epoch===pollEpoch)pollTimer=setTimeout(poll,80);}}
}
function setActive(value){
 const next=!!value&&!disposed;if(next===active)return;active=next;pollEpoch++;clearTimeout(pollTimer);pollTimer=null;pollRequest?.abort();pollRequest=null;clearTimeout(deviceDeadline);deviceStream?.close();deviceStream=null;
 if(!active){state={};lastDevicePaint=-Infinity;configEpoch++;configRequest?.abort();configRequest=null;}
 else{resumeButtons=buttonLearning;if(!loaded)void loadConfig();watchDevices();}
}
function showLiveInput(){
 const hardware=state.hardware,fresh=hardware&&!hardware.error&&Number.isFinite(hardware.ageMs)&&Number.isFinite(hardware.validForMs)&&hardware.ageMs>=0&&hardware.ageMs<hardware.validForMs,devices=fresh?(state.devices||[]):[];
 $('#devices').dataset.tone=fresh&&devices.length?'success':'info';
 text('#devices',!hardware?'正在读取设备…':!fresh?'设备状态暂不可用':devices.length?devices.length+' 个输入设备 · '+devices.map(item=>item.name).filter(Boolean).join(' · '):'未检测到输入设备');
 for(const [key,field,unit]of [['steering','angle','°'],['throttle','throttle','%'],['brake','brake','%'],['handbrake','handbrake','%']]){
  const value=state[field],source=state.inputSources?.[key];text('#live-'+key,Number.isFinite(value)?value.toFixed(0)+unit:'—');text('#source-'+key,Number.isFinite(value)?source==='hardware'?'设备输入':source==='game'?'游戏输入':'来源未确认':'暂无输入');
 }
}
function refuseLeave(value){
 message(value,true);refreshActions();
 if(learning)$('#axis-'+learning.key).scrollIntoView({block:'nearest'});
 else if(buttonLearning){legacyDisclosure.setExpanded(true);$('#cancelButton').scrollIntoView({block:'nearest'});}
 $('#message').scrollIntoView({block:'nearest'});$('#message').focus({preventScroll:true});return false;
}
window.InputSetup={setActive,canLeave:()=>{
 if(learning||buttonLearning)return refuseLeave('请先采用或取消正在进行的学习');
 if(saving)return refuseLeave('正在保存设备设置，请等待保存结果');
 if(saveUncertain)return refuseLeave('保存结果尚未确认，请重试保存后再离开。');
 if(changed())return refuseLeave('设备设置尚未保存，请保存后再离开');
 return true;
}};
if(document.body.classList.contains('standalone-device'))addEventListener('beforeunload',e=>{if(!window.InputSetup.canLeave()){e.preventDefault();e.returnValue=false;}});
function enableForm(enabled){for(const el of deviceView.querySelectorAll('input,button'))if(el.id!=='retryConfig')el.disabled=!enabled;if(enabled)refreshLabels();else $('#save').disabled=true;}
async function loadConfig(){
 if(disposed||!active||saving||loaded&&changed())return;const epoch=++configEpoch;configRequest?.abort();const request=new AbortController();configRequest=request;const timeout=setTimeout(()=>request.abort(),5000);enableForm(false);message('正在读取设备设置…');
 try{const r=await fetch('/api/settings',{cache:'no-store',signal:request.signal});if(!r.ok)throw Error('读取设置失败：'+r.status);const incoming=await r.json();if(disposed||!active||epoch!==configEpoch||configRequest!==request)return;
  cfg=incoming;cfg.inputs??={};for(const key of Object.keys(bindings))delete bindings[key];for(const k in names){const m=mapping(k);if(m)bindings[k]=m;}$('#range').value=cfg.steeringRange||900;ledSwitch.setChecked(cfg.ledObserver);showButton();loaded=true;baseline=JSON.stringify(data());savedSettings=JSON.parse(baseline);enableForm(true);$('#retryConfig').hidden=true;message('');
 }catch(e){if(!disposed&&active&&epoch===configEpoch&&configRequest===request){message((e.name==='AbortError'?'读取设置超时':e.message)+'；未改动现有设置',true);$('#retryConfig').hidden=false;}}
 finally{clearTimeout(timeout);if(configRequest===request)configRequest=null;}
}
addEventListener('pagehide',event=>{if(event.persisted)return;disposed=true;active=false;pollEpoch++;configEpoch++;clearTimeout(pollTimer);pollRequest?.abort();clearTimeout(deviceDeadline);deviceStream?.close();configRequest?.abort();saveRequest?.abort();});
const legacyDisclosure=new LX.Disclosure($('#legacyToggle'),$('#legacyContent'));
new LX.Disclosure($('#lightsToggle'),$('#lightsContent'));
$('#retryConfig').onclick=loadConfig;enableForm(false);if(document.body.classList.contains('standalone-device'))document.documentElement.dataset.theme=localStorage.getItem('sro-ui-theme')==='light'?'light':'dark';
if(active){void loadConfig();watchDevices();}
