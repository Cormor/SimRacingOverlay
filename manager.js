'use strict';
(function(){
 const $=id=>document.getElementById(id),U=window.UIControls,LX=window.LixingComponents,L=window.OverlayLayout,api=window.desktopOverlay;
 let host=window.opener&&!window.opener.closed?window.opener.OverlayUIHost:null;
 if(!host||!api){$('page-overview').hidden=false;$('page-overview').replaceChildren(Object.assign(document.createElement('p'),{textContent:'请从开始菜单或托盘打开 SimRacingOverlay。'}));return;}
 const tooltipText=new WeakMap();
 function setTooltip(trigger,label){
  trigger.dataset.tooltip=label;
  const text=tooltipText.get(trigger);
  if(text&&text.textContent!==label)text.textContent=label;
 }
 function mountTooltip(trigger,label){
  const text=document.createElement('div');
  text.textContent=label;
  document.body.append(text);
  tooltipText.set(trigger,text);
  const tooltip=new LX.Tooltip(trigger,text);
  return ()=>{
   tooltip.destroy();
   text.remove();
   tooltipText.delete(trigger);
  };
 }
 const navButtons=document.querySelectorAll('[data-page]');
 const narrowNav=matchMedia('(max-width:999px)');
 const navTooltipDisposers=[];
 function syncNavigationTooltips(){
  const iconOnly=narrowNav.matches||document.body.classList.contains('direct-edit-mode');
  if(iconOnly&&!navTooltipDisposers.length){
   for(const button of navButtons)navTooltipDisposers.push(mountTooltip(button,names[button.dataset.page]));
  }else if(!iconOnly){
   for(const dispose of navTooltipDisposers.splice(0))dispose();
  }
 }
 const clone=v=>JSON.parse(JSON.stringify(v)),canvas=$('preview'),undo=[],redo=[];
 let page='overview',selected=[],drag=null,dirty=false,revision=0,saveTimer=null,saveFailed=false,suspended=false,frame=0,reference='ghost',mapLearning=null,mapSignature='',catalog=[],choice=null,faceRequest=0,downloadingFace=null;
 let primarySelection=null,selectionRevealFrame=0,shortcutSaved={layout:'',visibility:'',resetGPeak:''},shortcutDrafts={layout:'',visibility:'',resetGPeak:''},shortcutErrors={layout:'',visibility:'',resetGPeak:''},shortcutNativeErrors={layout:'',visibility:'',resetGPeak:''},shortcutBusy={layout:false,visibility:false,resetGPeak:false},shortcutRecording=false,shortcutRecordingAction=null,shortcutRecordingPendingAction=null,shortcutRecordingStartDraft='',shortcutQueue=Promise.resolve(),shortcutRecordingRevision=0,shortcutStopPromise=null,shortcutStatusSignatures={layout:null,visibility:null,resetGPeak:null};
 let referenceTimer=null,lastReferenceSignature='',directPaneState=null,selectionNeedsReveal=false;
 let nativeState={visible:false,displays:[],monitor:0,maximized:false},data=host.snapshot(),alive=true,lastFrameId=null,catalogRequest=0,capabilitiesKey=null,pendingSelection=null;
 L.set(data.layout);L.setDesktopStage(data.layout.stage);
 const snapshot=()=>JSON.stringify({controls:L.get().controls,wheel:L.get().wheel});
 const ids=()=>selected.filter(id=>!L.get().controls[id].locked);
 const names={overview:'概览',layout:'布局编辑',inputs:'方向盘',devices:'设备输入',connections:'显示与连接',components:'组件样式',updates:'版本与更新',support:'支持开发'};
 function message(text,error=false){$('notice').textContent=text;$('notice').dataset.tone=error?'danger':dirty?'warning':'success';$('notice').setAttribute('role',error?'alert':'status');saveFailed=error;$('retrySave').hidden=!error;}
 function remember(before){if(before===snapshot())return;undo.push(before);if(undo.length>80)undo.shift();redo.length=0;for(const id of ['undo','redo'])$(id).disabled=id==='undo'?!undo.length:!redo.length;}
 function applyMemory(value){if(!data.loaded){message('布局尚未读取，请等待或重新打开管理窗口',true);return false;}const canonical=host.applyDraft({...value,stage:data.layout.stage});L.set(canonical);dirty=true;revision++;sync();message('待保存');return true;}
 function scheduleSave(){if(!data.loaded){message('布局尚未读取，未写入任何修改',true);return;}clearTimeout(saveTimer);message('正在保存…');saveTimer=setTimeout(async()=>{const token=revision,value=L.get();try{const result=await api.saveLayout(value);if(!result?.ok)throw Error(result?.error||'写入未完成');if(alive&&token===revision){dirty=false;message('已保存');}}catch(e){if(alive&&token===revision)message('保存失败：'+e.message+'；修改仍保留',true);}},180);}
 function flush(){endGesture();clearTimeout(saveTimer);if(!dirty)return true;revision++;try{const r=api.saveLayoutNow(L.get());if(!r?.ok)throw Error(r?.error||'写入未完成');dirty=false;message('已保存');return true;}catch(e){message('保存失败：'+e.message+'；内容保留，请重试',true);return false;}}
 function apply(value,before=snapshot(),history=true){if(!applyMemory(value))return;if(history)remember(before);scheduleSave();}
 function edit(fn){const before=snapshot(),v=L.get();fn(v,ids());apply(v,before);}
 function transform(options){if(ids().length)apply(L.transform(L.get(),ids(),options));}
 function choose(next,primary=null){const previous=selected.join('|'),previousPrimary=primarySelection;selected=[...new Set(next)].filter(id=>L.byId.has(id));primarySelection=selected.includes(primary)?primary:selected.includes(primarySelection)?primarySelection:selected.at(-1)||null;sync();if((previous!==selected.join('|')||previousPrimary!==primarySelection)&&drag?.mode!=='marquee')revealSelection();}
 function revealSelection(){selectionNeedsReveal=true;if(document.hidden||selectionRevealFrame)return;selectionRevealFrame=requestAnimationFrame(()=>{selectionRevealFrame=0;if(document.hidden||page!=='layout'||!selected.length||$('modulesPane').classList.contains('collapsed'))return;const pane=$('moduleContent');for(const row of $('modules').querySelectorAll('.module-row'))if(selected.includes(row.dataset.id)){const group=row.parentElement;if(group.hidden)group.previousElementSibling.click();}const r=pane.getBoundingClientRect(),height=pane.clientHeight;if(!height)return;const rows=[...$('modules').querySelectorAll('.module-row')].filter(row=>selected.includes(row.dataset.id)).map(row=>{const b=row.getBoundingClientRect();return {id:row.dataset.id,top:b.top-r.top+pane.scrollTop,bottom:b.bottom-r.top+pane.scrollTop};});if(!rows.length)return;const first=Math.min(...rows.map(row=>row.top)),last=Math.max(...rows.map(row=>row.bottom)),current=pane.scrollTop,max=Math.max(0,pane.scrollHeight-height),clamp=n=>Math.max(0,Math.min(max,n));let target=current;if(last-first<=height){target=first<current?first:last>current+height?last-height:current;}else{const primary=rows.find(row=>row.id===primarySelection)||rows.at(-1),low=Math.max(0,primary.bottom-height),high=Math.min(max,primary.top),candidates=[current,low,high,...rows.flatMap(row=>[row.top,row.bottom-height])].map(n=>Math.max(low,Math.min(high,clamp(n))));target=candidates.sort((a,b)=>{const count=n=>rows.filter(row=>row.top>=n-.5&&row.bottom<=n+height+.5).length;return count(b)-count(a)||Math.abs(a-current)-Math.abs(b-current);})[0];}pane.scrollTop=clamp(target);selectionNeedsReveal=false;});}
 function travel(from,to){endGesture();if(!from.length)return;to.push(snapshot());const old=JSON.parse(from.pop());apply({...L.get(),...old},snapshot(),false);}
 function geometry(){const r=canvas.getBoundingClientRect(),s=L.stage(),fit=Math.min(r.width/s.width,r.height/s.height);return {r,s,fit,x:(r.width-s.width*fit)/2,y:(r.height-s.height*fit)/2};}
 function worldPoint(e){return L.point(e.clientX,e.clientY,canvas.getBoundingClientRect());}
 function screenPoint(p,g){return {x:g.x+(g.s.originX+p.x*g.s.scale)*g.fit,y:g.y+(g.s.originY+p.y*g.s.scale)*g.fit};}
 function facePreviewBounds(){const v=L.get(),c=v.controls.wheel,g=data.face?.geometry;if(!g)return L.box(L.byId.get('wheel'),c);const scale=740/1315,radius=Math.max(...[0,g.size[0]].flatMap(px=>[0,g.size[1]].map(py=>Math.hypot((px-g.center[0])*scale*g.calibration[0],(py-g.center[1])*scale*g.calibration[1]))));const a=c.rotation*Math.PI/180,co=Math.cos(a),si=Math.sin(a),ex=radius*Math.hypot(c.sx*co,c.sy*si),ey=radius*Math.hypot(c.sx*si,c.sy*co),points=[{x:500+c.x-ex,y:450+c.y-ey},{x:500+c.x+ex,y:450+c.y+ey}];if(v.controls.dashboard.enabled&&v.wheel.dashboardMode==='separate')points.push(...L.corners(L.byId.get('dashboard'),v.controls.dashboard));const x=Math.min(...points.map(p=>p.x))-8,y=Math.min(...points.map(p=>p.y))-8;return {x,y,w:Math.max(...points.map(p=>p.x))-x+8,h:Math.max(...points.map(p=>p.y))-y+8};}
 function draw(target,selection=false){const r=target.getBoundingClientRect();if(!r.width||!r.height)return;const dpr=devicePixelRatio||1,w=r.width,h=r.height,pw=Math.round(w*dpr),ph=Math.round(h*dpr);if(target.width!==pw||target.height!==ph){target.width=pw;target.height=ph;}const ctx=target.getContext('2d');ctx.setTransform(dpr,0,0,dpr,0,0);ctx.clearRect(0,0,w,h);const s=L.stage(),fit=Math.min(w/s.width,h/s.height),g={s,fit,x:(w-s.width*fit)/2,y:(h-s.height*fit)/2};if(target.id==='faceCanvas'){const focus=facePreviewBounds(),pad=16,zoom=Math.min((w-pad*2)/(focus.w*s.scale),(h-pad*2)/(focus.h*s.scale));const crop={x:s.originX+focus.x*s.scale,y:s.originY+focus.y*s.scale,w:focus.w*s.scale,h:focus.h*s.scale};if(data.face?.geometry)host.paintPreview(ctx,{x:(w-crop.w*zoom)/2,y:(h-crop.h*zoom)/2,w:crop.w*zoom,h:crop.h*zoom},crop);else host.paintPreview(ctx,{x:w/2-(s.originX+(focus.x+focus.w/2)*s.scale)*zoom,y:h/2-(s.originY+(focus.y+focus.h/2)*s.scale)*zoom,w:s.width*zoom,h:s.height*zoom});return;}host.paintPreview(ctx,{x:g.x,y:g.y,w:s.width*fit,h:s.height*fit});ctx.strokeStyle=getComputedStyle(document.documentElement).getPropertyValue('--border');ctx.lineWidth=1;ctx.strokeRect(g.x+.5,g.y+.5,s.width*fit-1,s.height*fit-1);
  if(!selection)return;const v=L.get(),accent=getComputedStyle(document.documentElement).getPropertyValue('--accent').trim();for(const id of selected){const c=v.controls[id],corners=L.corners(L.byId.get(id),c).map(p=>screenPoint(p,g));ctx.beginPath();ctx.moveTo(corners[0].x,corners[0].y);for(const p of corners.slice(1))ctx.lineTo(p.x,p.y);ctx.closePath();ctx.strokeStyle=accent;ctx.lineWidth=2;ctx.setLineDash(c.locked?[4,4]:[]);ctx.stroke();}ctx.setLineDash([]);const b=L.bounds(ids());if(b){const p=screenPoint({x:b.x,y:b.y},g),q=screenPoint({x:b.x+b.w,y:b.y+b.h},g);ctx.strokeStyle=accent;ctx.lineWidth=1;ctx.setLineDash([5,3]);ctx.strokeRect(p.x,p.y,q.x-p.x,q.y-p.y);ctx.setLineDash([]);ctx.fillStyle=accent;ctx.fillRect(q.x-4,q.y-4,8,8);}if(drag?.mode==='marquee'&&drag.source==='canvas'){ctx.fillStyle=accent+'22';ctx.strokeStyle=accent;const a=drag.screen,b=drag.currentScreen||a;ctx.fillRect(Math.min(a.x,b.x)-r.left,Math.min(a.y,b.y)-r.top,Math.abs(a.x-b.x),Math.abs(a.y-b.y));ctx.strokeRect(Math.min(a.x,b.x)-r.left,Math.min(a.y,b.y)-r.top,Math.abs(a.x-b.x),Math.abs(a.y-b.y));}}
 function paint(now){frame=0;if(!alive||suspended||document.hidden)return;if(page==='layout')draw(canvas,true);else if(page==='overview')draw($('overviewCanvas'));else if(page==='inputs')draw($('faceCanvas'));else if(page==='components')paintComponents(now);}
 function startPaint(){if(alive&&!frame&&!suspended&&!document.hidden)frame=requestAnimationFrame(paint);}
 function frameChanged(display){if(display?.frameId===lastFrameId)return;lastFrameId=display?.frameId;startPaint();}
 function directRegions(){const v=L.get(),s=L.stage(),regions=[];for(const d of L.definitions){const c=v.controls[d.id];if(!c.enabled)continue;const [x,y,w,h]=d.bounds,padded={...d,bounds:[x-32,y-32,w+64,h+64]},points=L.corners(padded,c);if(d.id==='wheel'&&data.face?.geometry){const g=data.face.geometry,k=740/1315,radius=Math.max(...[0,g.size[0]].flatMap(px=>[0,g.size[1]].map(py=>Math.hypot((px-g.center[0])*k*g.calibration[0],(py-g.center[1])*k*g.calibration[1]))))+8,a=c.rotation*Math.PI/180,ex=radius*Math.hypot(c.sx*Math.cos(a),c.sy*Math.sin(a)),ey=radius*Math.hypot(c.sx*Math.sin(a),c.sy*Math.cos(a));points.push({x:500+c.x-ex,y:450+c.y-ey},{x:500+c.x+ex,y:450+c.y+ey});}const x0=Math.max(0,Math.floor(s.originX+Math.min(...points.map(p=>p.x))*s.scale-12)),y0=Math.max(0,Math.floor(s.originY+Math.min(...points.map(p=>p.y))*s.scale-12)),x1=Math.min(s.width,Math.ceil(s.originX+Math.max(...points.map(p=>p.x))*s.scale+12)),y1=Math.min(s.height,Math.ceil(s.originY+Math.max(...points.map(p=>p.y))*s.scale+12));if(x1>x0&&y1>y0)regions.push({x:x0,y:y0,width:x1-x0,height:y1-y0});}return regions;}
 // Native minimization completes this page before suspending its rendering.
 function syncSupportMotion(){document.documentElement.classList.toggle('manager-motion-paused',suspended||document.hidden);}
 function renderReferenceHint(){$('referenceHint').textContent=nativeState.referenceSuppressed?'已暂停屏幕参考，选择显示方式可继续。':reference==='normal'?'直接在屏幕上拖动组件；Esc返回窗口编辑。':reference==='hidden'?'桌面不显示参考画面，窗口内仍可编辑。':'参考画面不接收鼠标操作。';}
 function setReference(explicit=false){clearTimeout(referenceTimer);referenceTimer=null;const active=alive&&page==='layout',payload={active,mode:reference,regions:active&&reference==='normal'?directRegions():[],gestureActive:active&&!suspended&&!!drag},signature=JSON.stringify(payload);if(explicit||signature!==lastReferenceSignature){lastReferenceSignature=signature;api.setReference(explicit?{...payload,explicit:true}:payload);}renderReferenceHint();}
 function queueReference(){if(referenceTimer!==null)return;referenceTimer=setTimeout(setReference,16);}
 function setReferenceMode(mode){if(!['ghost','normal','hidden'].includes(mode))return false;endGesture();if(mode==='normal'&&reference!=='normal')directPaneState={left:$('modulesPane').classList.contains('collapsed'),right:$('propertiesPane').classList.contains('collapsed')};reference=mode;if(referenceModes.value!==mode)referenceModes.setValue(mode);setReference(true);if(mode!=='normal')revealSelection();return true;}
 function setDirectControls(compact){const before=document.body.classList.contains('direct-edit-mode');if(before===compact)return;document.body.classList.toggle('direct-edit-mode',compact);syncNavigationTooltips();const controls=$('stageControls');$('directControlsHost').hidden=!compact;if(compact){directPaneState||={left:$('modulesPane').classList.contains('collapsed'),right:$('propertiesPane').classList.contains('collapsed')};$('directControlsHost').prepend(controls);setCollapsed('left',false,false);setCollapsed('right',false,false);}else{$('stage').parentElement.append(controls);if(directPaneState){setCollapsed('left',directPaneState.left,false);setCollapsed('right',directPaneState.right,false);directPaneState=null;}}revealSelection();startPaint();}
 function setCollapsed(side,collapsed,focus=true){const left=side==='left',pane=$(left?'modulesPane':'propertiesPane'),collapse=$(left?'collapseLeft':'collapseRight'),expand=$(left?'expandLeft':'expandRight');pane.classList.toggle('collapsed',collapsed);$('page-layout').classList.toggle(left?'left-collapsed':'right-collapsed',collapsed);expand.hidden=!collapsed;collapse.setAttribute('aria-expanded',String(!collapsed));if(!collapsed&&left)revealSelection();if(focus){if(!left&&!collapsed&&innerWidth<1200){const target=$('propertyContent').querySelector('input:not(:disabled)')||$('selectionTitle');if(target===$('selectionTitle'))target.tabIndex=-1;target.focus();}else (collapsed?expand:collapse).focus();}startPaint();}
 function loadStatus(){if(!data.loaded)message(data.loadError||'正在读取布局…',!!data.loadError);$('retrySave').textContent=data.loaded?'重试保存':'重试读取布局';}
 function hostChanged(){if(!alive)return;const incoming=host.snapshot(),wasLoaded=data.loaded,selection=pendingSelection;
  const committed=selection&&!selection.committed&&incoming.layout.wheel.faceId===selection.id&&incoming.layout.wheel.faceId!==data.layout.wheel.faceId;
  const before=committed?snapshot():null;data=incoming;L.setDesktopStage(incoming.layout.stage);L.set(incoming.layout);
  // The host notifies during its commit, before selectFace's Promise resumes.
  if(committed){selection.committed=true;remember(before);dirty=true;revision++;scheduleSave();}
  sync();if(!data.loaded)loadStatus();else if(!wasLoaded&&!dirty){message('修改后自动保存');loadStatus();}
 }
 function clearMapLearning(){const had=!!mapLearning;mapLearning=null;$('cancelMapping').hidden=true;host.highlight(null);return had;}
 function cancelFaceIntent(){const owned=pendingSelection,hadIntent=!!owned||choice!==null||clearMapLearning();faceRequest++;pendingSelection=null;choice=null;if(owned&&!owned.committed)host.cancelFace();if(hadIntent)wheelMessage('');syncFaceStatus();}

 function sync(){const v=L.get(),active=ids(),b=L.bounds(active),s=L.stage(),locked=selected.length-active.length;$('selectionTitle').textContent=selected.length===1?L.byId.get(selected[0]).label:selected.length?'已选 '+selected.length+' 项':'未选择组件';$('selectionSummary').textContent=selected.length?'已选 '+selected.length+' 项'+(locked?' · '+locked+' 项锁定':''):'';$('lockedHint').textContent=locked?'锁定项不参与位置、尺寸和方向修改':selected.length?'位置按选区左上角计算；多选围绕共同中心变换':'在画布或组件列表选择。';$('emptySelection').hidden=selected.length>0;$('selectedProperties').hidden=!selected.length;$('rotationLabel').textContent=active.length>1?'旋转增量 · °':'旋转 · °';
  const values={posX:b?s.originX+b.x*s.scale:0,posY:b?s.originY+b.y*s.scale:0,width:b?b.w*s.scale:0,height:b?b.h*s.scale:0,rotation:active.length===1?v.controls[active[0]].rotation:0,scale:100};for(const[k,value]of Object.entries(values)){const input=$(k);if(document.activeElement!==input)input.value=Number(value.toFixed(2));input.disabled=!b||(['width','height'].includes(k)&&active.length>1);}
  for(const row of $('modules').querySelectorAll('.module-row')){const c=v.controls[row.dataset.id];row.classList.toggle('selected',selected.includes(row.dataset.id));row.querySelector('.module-name').setAttribute('aria-pressed',String(selected.includes(row.dataset.id)));const enabled=row.querySelector('[data-action=enabled]'),lock=row.querySelector('[data-action=locked]');enabled.innerHTML=(c.enabled?U.icon('eye'):'<span class="hidden-eye">'+U.icon('eye')+'</span>')+'<span>'+(c.enabled?'显示':'隐藏')+'</span>';enabled.setAttribute('aria-pressed',String(c.enabled));setTooltip(enabled,c.enabled?'隐藏组件':'显示组件');enabled.setAttribute('aria-label',(c.enabled?'隐藏':'显示')+L.byId.get(row.dataset.id).label);lock.innerHTML=U.icon(c.locked?'lock':'unlock')+'<span>'+(c.locked?'锁定':'可动')+'</span>';lock.setAttribute('aria-pressed',String(c.locked));setTooltip(lock,c.locked?'解锁组件':'锁定组件');lock.setAttribute('aria-label',(c.locked?'解锁':'锁定')+L.byId.get(row.dataset.id).label);row.querySelector('.module-name').classList.toggle('primary',row.dataset.id===primarySelection);}
  for(const key of ['opacity','textOpacity','imageOpacity']){const input=$(key),value=active.length?v.controls[active[0]][key]:1,mixed=active.some(id=>v.controls[id][key]!==value);if(document.activeElement!==input)input.value=Math.round(value*100);input.disabled=!active.length;$(key+'Value').textContent=mixed?'混合':Math.round(value*100)+'%';}
  dashboardSelect.update(dashboardSelect.options,v.wheel.dashboardMode);if(!choice)faceSelect.update(faceSelect.options,v.wheel.faceId);$('undo').disabled=!undo.length;$('redo').disabled=!redo.length;for(const id of ['recover','rotateLeft','rotateRight','alignLeft','alignTop','alignCenter','back','front','bottom','top','resetOpacity','resetPosition','resetSize','resetRotation','resetWidth','resetHeight','resetSelected'])$(id).disabled=!active.length;$('selectionVisibility').disabled=!selected.length;$('selectionLock').disabled=!selected.length;$('selectionVisibility').textContent=selected.length&&selected.every(id=>v.controls[id].enabled)?'隐藏所选':'显示所选';$('selectionLock').textContent=selected.length&&selected.every(id=>v.controls[id].locked)?'解锁所选':'锁定所选';$('stageLabel').textContent=s.width+' × '+s.height+' px';$('gPeakProperties').hidden=!selected.includes('gBall');$('propertiesComponent').hidden=selected.length!==1||!L.byId.has(selected[0]);const visible=selected.filter(id=>v.controls[id].enabled).length;const states=[['state-visible','eye','显示 '+visible],['state-hidden','eye','隐藏 '+(selected.length-visible)],['state-locked','lock','锁定 '+locked],['state-unlocked','unlock','可移动 '+active.length]];$('selectionStates').replaceChildren(...states.filter((_,i)=>i===0?visible:i===1?selected.length-visible:i===2?locked:active.length).map(([kind,icon,label])=>{const n=document.createElement('span');n.className=kind;n.innerHTML=U.icon(icon);n.append(document.createTextNode(label));return n;}));syncFaceStatus();syncMappings();host.selectionChanged?.();if(page==='layout'&&reference==='normal')queueReference();startPaint();}
 function initModules(){
  const groups=[['方向盘与仪表',['wheel','dashboard']],['踏板与输入',['brake','throttle','handbrake']],['车辆与轮胎',['slip0','slip1','slip2','slip3','frontResponse','rearResponse','frontLateral','rearLateral','handling','decel']],['状态与G力',['statuses','gBall','flags']]];
  groups.forEach(([label,items],index)=>{const section=document.createElement('section'),toggle=document.createElement('button'),content=document.createElement('div');toggle.className='lx-disclosure module-disclosure';toggle.innerHTML=U.icon('chevron');const title=document.createElement('span');title.textContent=label;const count=document.createElement('span');count.className='group-count';count.textContent=String(items.length);toggle.append(title,count);content.id='module-group-'+index;section.append(toggle,content);$('modules').append(section);LX.disclosure(toggle,content);
   for(const id of items){const d=L.byId.get(id),row=document.createElement('div');row.className='module-row';row.dataset.id=d.id;const name=document.createElement('button');name.className='module-name';name.textContent=d.label;name.title=d.label;name.onclick=e=>choose(e.ctrlKey||e.shiftKey?selected.includes(d.id)?selected.filter(id=>id!==d.id):[...selected,d.id]:[d.id],d.id);const show=document.createElement('button');show.className='module-action';show.dataset.action='enabled';show.innerHTML=U.icon('eye');show.onclick=()=>edit(v=>{v.controls[d.id].enabled=!v.controls[d.id].enabled;if(d.id==='dashboard')v.wheel.dashboardMode=v.controls.dashboard.enabled?'separate':'auto';});const lock=document.createElement('button');lock.className='module-action';lock.dataset.action='locked';lock.setAttribute('aria-label','锁定或解锁'+d.label);lock.onclick=()=>edit(v=>{v.controls[d.id].locked=!v.controls[d.id].locked;});row.append(name,show,lock);content.append(row);}
  });
 }

 const ranges=[];
 function slider(key,title,target){
  const field=document.createElement('div');field.className='slider-field';field.innerHTML='<label for="'+key+'">'+title+'<output id="'+key+'Value"></output></label><input class="lx-range" id="'+key+'" type="range" min="0" max="100" step="1">';$(target).append(field);const input=$(key);
  let before=null,targets=[],pointer=false,keyboard=false,cancelled=false,wasDirty=false;
  const begin=()=>{if(before===null){before=snapshot();wasDirty=dirty;targets=ids().slice();clearTimeout(saveTimer);}cancelled=false;};
  const commit=()=>{if(cancelled)return;if(before!==null){const changed=snapshot()!==before,old=JSON.parse(before),v=L.get();for(const id of targets)if(old.controls[id]&&v.controls[id])v.controls[id][key]=old.controls[id][key];const historyBefore=JSON.stringify({controls:v.controls,wheel:v.wheel});before=null;targets=[];if(changed){remember(historyBefore);scheduleSave();}else if(wasDirty)scheduleSave();sync();}};
  const cancel=()=>{cancelled=true;keyboard=false;if(before!==null){const changed=snapshot()!==before,old=JSON.parse(before),v=L.get();before=null;for(const id of targets)if(old.controls[id]&&v.controls[id])v.controls[id][key]=old.controls[id][key];targets=[];if(changed){const canonical=host.applyDraft({...v,stage:data.layout.stage});L.set(canonical);if(wasDirty){dirty=true;revision++;scheduleSave();}else{dirty=false;message('已保存');}}else if(wasDirty)scheduleSave();}const first=ids()[0];input.value=first?Math.round(L.get().controls[first][key]*100):100;sync();};
  input.onpointerdown=()=>{begin();pointer=true;};
  input.onkeydown=e=>{if(e.key==='Escape'){e.preventDefault();e.stopPropagation();cancel();return;}if(['ArrowLeft','ArrowRight','ArrowUp','ArrowDown','Home','End','PageUp','PageDown'].includes(e.key)){begin();keyboard=true;}};
  input.oninput=()=>{if(cancelled){sync();input.value=ids().length?Math.round(L.get().controls[ids()[0]][key]*100):100;return;}begin();const v=L.get();for(const id of targets)v.controls[id][key]=Number(input.value)/100;applyMemory(v);};
  input.onchange=()=>{if(!keyboard&&!cancelled)commit();};input.onpointerup=()=>{pointer=false;if(!cancelled)commit();};
  input.onkeyup=e=>{if(e.key==='Escape'){e.stopPropagation();keyboard=false;return;}keyboard=false;if(!cancelled)commit();};
  input.onblur=()=>{if(!cancelled)commit();};input.onpointercancel=()=>{pointer=false;cancel();};ranges.push({commit});
 }

 function endGesture(){if(drag)endDrag({pointerId:drag.pointerId});for(const range of ranges)range.commit();}
 function fieldNumber(id){const raw=$(id).value.trim();return raw===''?NaN:Number(raw);}
 function setupFields(){for(const[id,axis]of[['posX','x'],['posY','y']])$(id).onchange=()=>{const value=fieldNumber(id),b=L.bounds(ids()),s=L.stage();if(b&&Number.isFinite(value))transform({[axis==='x'?'dx':'dy']:(value-s[axis==='x'?'originX':'originY'])/s.scale-b[axis]});};for(const[id,axis]of[['width','sx'],['height','sy']])$(id).onchange=()=>{const n=fieldNumber(id),active=ids();if(active.length!==1||!(n>0))return;edit(v=>{const c=v.controls[active[0]],d=L.byId.get(active[0]),b=L.box(d,c),a=c.rotation*Math.PI/180,dimension=axis==='sx'?d.bounds[2]*Math.abs(Math.cos(a)):d.bounds[3]*Math.abs(Math.cos(a));if(dimension<1e-6){message('此方向旋转后请使用等比缩放',true);return;}c[axis]+=(n/L.stage().scale-(axis==='sx'?b.w:b.h))/dimension;});};$('scale').onchange=()=>{const value=fieldNumber('scale')/100;if(value>0&&Number.isFinite(value))transform({scaleX:value});$('scale').value=100;};$('rotation').onchange=()=>{const value=fieldNumber('rotation'),active=ids();if(Number.isFinite(value))transform({rotation:active.length===1?value-L.get().controls[active[0]].rotation:value});$('rotation').blur();sync();};for(const input of document.querySelectorAll('input[type=number]')){input.addEventListener('focus',()=>{input.dataset.before=input.value;});input.addEventListener('keydown',e=>{if(e.key==='Escape'){input.value=input.dataset.before||input.value;input.blur();sync();e.stopPropagation();}});input.addEventListener('blur',sync);}}
 function fitGroup(v,active){let b=L.bounds(active,v);if(!b)return v;const view=L.viewport(),ratio=Math.min(1,(view.w-32)/b.w,(view.h-32)/b.h);v=L.transform(v,active,{scaleX:ratio});b=L.bounds(active,v);return L.transform(v,active,{dx:view.x+view.w/2-b.x-b.w/2,dy:view.y+view.h/2-b.y-b.h/2});}
 function align(axis){const active=ids(),b=L.bounds(active);if(!b)return;edit(v=>{for(const id of active){const c=v.controls[id],r=L.box(L.byId.get(id),c);if(axis==='left')c.x+=b.x-r.x;else if(axis==='top')c.y+=b.y-r.y;else c.x+=b.x+b.w/2-r.x-r.w/2;}});}
 function layer(dir){edit((v,active)=>{const order=L.definitions.map(d=>d.id).sort((a,b)=>v.controls[a].z-v.controls[b].z),set=new Set(active);if(dir==='top'||dir==='bottom'){const a=order.filter(id=>set.has(id)),b=order.filter(id=>!set.has(id));order.splice(0,order.length,...(dir==='top'?[...b,...a]:[...a,...b]));}else if(dir>0){for(let i=order.length-2;i>=0;i--)if(set.has(order[i])&&!set.has(order[i+1]))[order[i],order[i+1]]=[order[i+1],order[i]];}else for(let i=1;i<order.length;i++)if(set.has(order[i])&&!set.has(order[i-1]))[order[i],order[i-1]]=[order[i-1],order[i]];order.forEach((id,z)=>v.controls[id].z=z);});}
 function resetSelected(){edit((v,active)=>{for(const id of active)v.controls[id]=L.defaults(id);if(active.includes('dashboard'))v.wheel.dashboardMode='auto';});}
 function resetAll(){edit(v=>{for(const d of L.definitions)v.controls[d.id]=L.defaults(d.id);v.wheel.dashboardMode='auto';const all=L.definitions.map(d=>d.id),s=L.stage(),target=L.screenStage(s.width,s.height);v.controls=L.transform(v,all,{scaleX:target.scale/s.scale,center:{x:0,y:0},dx:(target.originX-s.originX)/s.scale,dy:(target.originY-s.originY)/s.scale}).controls;});}
 function endDrag(e,cancel=false){if(!drag||e.pointerId!==drag.pointerId)return;const old=drag;drag=null;if(cancel){if(old.mode==='marquee')choose(old.selection,old.primary);else if(snapshot()!==old.before){const canonical=host.applyDraft({...old.value,stage:data.layout.stage});L.set(canonical);if(old.wasDirty){dirty=true;revision++;scheduleSave();}else{dirty=false;message('已保存');}}else if(!old.wasDirty){dirty=false;message('已保存');}}else if(old.mode!=='marquee'&&snapshot()!==old.before){remember(old.before);scheduleSave();}else if(old.mode!=='marquee'&&!old.wasDirty){dirty=false;message('已保存');}if(old.source==='canvas'&&canvas.hasPointerCapture(e.pointerId))canvas.releasePointerCapture(e.pointerId);sync();if(reference==='normal')setReference();if(old.mode==='marquee')revealSelection();}
 function pointerPoint(e,source){const s=L.stage();return source==='scene'?{x:(e.x-s.originX)/s.scale,y:(e.y-s.originY)/s.scale}:worldPoint(e);}
 function pointerDown(e,source='canvas'){if((e.button??0)!==0||!data.loaded||data.face?.pending||drag)return false;if(source==='canvas')canvas.focus({preventScroll:true});const p=pointerPoint(e,source),g=geometry(),active=ids(),b=L.bounds(active),threshold=12/(L.stage().scale*(source==='scene'?1:g.fit)),resize=b&&Math.hypot(p.x-b.x-b.w,p.y-b.y-b.h)<threshold,hit=L.hit(p.x,p.y,true);if(!resize){if(hit){if(e.shiftKey||e.ctrlKey){choose(selected.includes(hit)?selected.filter(id=>id!==hit):[...selected,hit],hit);return true;}if(!selected.includes(hit))choose([hit],hit);else choose(selected,hit);}else if(!e.shiftKey&&!e.ctrlKey)choose([]);}if(hit&&!ids().length)return true;drag={source,pointerId:e.pointerId,start:p,screen:{x:e.clientX??e.x,y:e.clientY??e.y},before:snapshot(),wasDirty:dirty,value:L.get(),ids:ids(),mode:resize?'scale':hit?'move':'marquee',selection:selected.slice(),primary:primarySelection,b:L.bounds(ids())};if(source==='canvas')canvas.setPointerCapture(e.pointerId);setReference();host.selectionChanged?.();return true;}
 function pointerMove(e,source='canvas'){if(!drag||drag.source!==source||e.pointerId!==drag.pointerId)return false;const p=pointerPoint(e,source),dx=p.x-drag.start.x,dy=p.y-drag.start.y;if(drag.mode==='marquee'){drag.currentScreen={x:e.clientX??e.x,y:e.clientY??e.y};drag.current=p;const x0=Math.min(p.x,drag.start.x),y0=Math.min(p.y,drag.start.y),x1=Math.max(p.x,drag.start.x),y1=Math.max(p.y,drag.start.y);choose([...drag.selection,...L.definitions.filter(d=>{const c=L.get().controls[d.id],b=L.box(d,c);return c.enabled&&!c.locked&&b.x>=x0&&b.y>=y0&&b.x+b.w<=x1&&b.y+b.h<=y1;}).map(d=>d.id)]);return true;}let options;if(drag.mode==='move'){const grid=snapSwitch.checked?8/L.stage().scale:0;options={dx:grid?Math.round(dx/grid)*grid:dx,dy:grid?Math.round(dy/grid)*grid:dy};if(e.shiftKey){if(Math.abs(dx)>Math.abs(dy))options.dy=0;else options.dx=0;}}else{const b=drag.b,ratio=Math.max(.05,1+(Math.abs(dx/b.w)>Math.abs(dy/b.h)?2*dx/b.w:2*dy/b.h));options={scaleX:ratio};}applyMemory(L.transform(drag.value,drag.ids,options));return true;}
 function sceneReady(){return alive&&page==='layout'&&reference==='normal'&&!suspended;}
 function scenePointer(type,e){if(!sceneReady())return false;if(type==='down')return pointerDown(e,'scene');if(type==='move')return pointerMove(e,'scene');if((type==='up'||type==='cancel')&&drag?.source==='scene'&&e.pointerId===drag.pointerId){endDrag(e,type==='cancel');return true;}return false;}
 function sceneSelection(){return {regions:directRegions(),selected:selected.slice(),movable:ids(),bounds:L.bounds(ids()),grid:gridSwitch.checked,snap:snapSwitch.checked,marquee:drag?.source==='scene'&&drag.mode==='marquee'?{start:drag.start,end:drag.current||drag.start}:null};}
 canvas.onpointerdown=e=>pointerDown(e);canvas.onpointermove=e=>pointerMove(e);canvas.onpointerup=e=>endDrag(e);canvas.onpointercancel=e=>endDrag(e,true);
 function syncMappings(){const value=L.get(),face=data.face;if(!face)return;const signature=JSON.stringify([face.id,face.pending,value.wheel.faceId,value.wheel.buttonMaps[face.id]]);if(signature===mapSignature)return;mapSignature=signature;clearMapLearning();const mappingBusy=!!face.pending||face.id!==value.wheel.faceId;$('resetButtonMaps').disabled=mappingBusy;const nodes=[...face.controls,...face.encoders].map(c=>{const row=document.createElement('div');row.className='mapping-row';const label=document.createElement('span');label.textContent=c.label;const input=document.createElement('input');input.className='lx-input';input.type='text';input.inputMode='numeric';input.setAttribute('aria-label',c.label+'按钮编号');const savedText=()=>(L.get().wheel.buttonMaps[face.id]?.[c.id]??c.b).join(',');input.value=savedText();input.placeholder='未映射';input.disabled=mappingBusy;input.onchange=()=>{const text=input.value.trim(),values=text?text.split(/[,，\s]+/).map(Number):[];if(values.length>32||values.some(n=>!Number.isInteger(n)||n<1||n>512)){input.value=savedText();wheelMessage('按钮编号应为1–512，以逗号分隔',true);return;}if(!writeMapping(c.id,values,face.id))input.value=savedText();};const learn=document.createElement('button');learn.className='lx-button';learn.textContent='录入';learn.disabled=mappingBusy;learn.onclick=()=>{mapLearning={id:c.id,faceId:face.id,held:new Set(host.getLive().state.buttons||[])};$('cancelMapping').hidden=false;host.highlight(c.id);wheelMessage('请按下 '+c.label+' 对应的设备按键');};const clear=document.createElement('button');clear.className='lx-button';clear.textContent='清空';clear.disabled=mappingBusy;clear.onclick=()=>writeMapping(c.id,[],face.id);row.onpointerenter=()=>host.highlight(c.id);row.onpointerleave=()=>host.highlight(mapLearning?.id??null);row.append(label,input,learn,clear);return row;});$('buttonMaps').replaceChildren(...nodes);}
 function syncFaceStatus(){const face=data.face,target=L.get().wheel.faceId,current=face?.id==='default'?'默认':face?.name||'盘面信息待更新',targetName=catalog.find(f=>f.id===target)?.name||target;let active='正在使用：'+current+(catalog.find(f=>f.id===face?.id)?.source==='local'?' · 本地导入':'');if(!face?.id)active='正在读取实际盘面…';else if(face.id!==target){const state=face.pending===target?'正在载入':face.error&&!face.pending?'载入失败（'+face.error+'）':'尚未载入';active+='；设置为 '+targetName+'，'+state;}$('activeFaceStatus').textContent=active;const browsing=catalog.find(f=>f.id===choice),different=browsing&&browsing.id!==face?.id;$('browsingFaceStatus').hidden=!different;$('facePreviewHint').textContent='盘面已隐藏，可在布局页显示。';$('facePreviewHint').hidden=L.get().controls.wheel.enabled;if(different)$('browsingFaceStatus').textContent='正在浏览：'+browsing.name+' · '+(!browsing.installed?'尚未下载，下载完成后使用':face?.pending===browsing.id?'正在载入…':face?.error?'载入失败，可重试':'已下载，可载入');syncFaceAction();}
 function syncFaceAction(){const id=choice||faceSelect.value||L.get().wheel.faceId,entry=catalog.find(f=>f.id===id),busy=!!pendingSelection||data.face?.pending===id||!!downloadingFace,canLoad=entry?.installed&&data.face?.id!==id;$('downloadFace').hidden=!!entry?.installed&&!canLoad&&!busy;$('downloadFace').textContent=downloadingFace?'正在下载并校验…':entry?.installed?(busy?'正在载入盘面…':data.face?.error?'重试载入':'使用所选盘面'):'下载并使用';$('downloadFace').disabled=!entry||busy||entry.installed&&!canLoad;}
 function wheelMessage(text,error=false){$('wheelStatus').textContent=text;$('wheelStatus').dataset.tone=error?'danger':'info';}
 function writeMapping(id,values,faceId=data.face?.id){if(data.face?.pending||faceId!==L.get().wheel.faceId){wheelMessage('盘面正在切换，请载入完成后再修改映射',true);return false;}edit(v=>{const face=v.wheel.faceId;v.wheel.buttonMaps[face]||={};v.wheel.buttonMaps[face][id]=values;});return true;}
 const faceSelect=new LX.Select($('faceSelect'),{label:'可选盘面',options:[],onChange:id=>{const owned=pendingSelection;faceRequest++;pendingSelection=null;choice=id;const face=catalog.find(f=>f.id===id);if(face?.installed)switchFace(id);else if(owned&&!owned.committed)host.cancelFace();if(!face?.installed)wheelMessage('下载后使用此款，当前盘面暂不改变。');syncFaceStatus();}});
 const dashboardSelect=new LX.Select($('dashboardSelect'),{label:'仪表显示方式',options:[{value:'auto',label:'跟随盘面（有屏才显示）'},{value:'separate',label:'独立显示'},{value:'hidden',label:'隐藏仪表'}],value:L.get().wheel.dashboardMode,onChange:value=>edit(v=>{v.wheel.dashboardMode=value;v.controls.dashboard.enabled=value==='separate';})});
 const dashboardPageSelect=new LX.Select($('dashboardPageSelect'),{label:'仪表页面',options:[{value:'1',label:'挡位保持朝上'},{value:'2',label:'挡位随盘面转动'}],value:'1',onChange:async value=>{const previous=String(nativeState.page||1);try{const result=await api.setDashboardPage(Number(value));if(!alive)return;if(!result?.ok)throw Error(result?.error||'挡位方向切换未完成');setNativeState(result);wheelMessage('');}catch(e){if(alive){dashboardPageSelect.update(dashboardPageSelect.options,previous);wheelMessage('挡位方向设置失败：'+e.message,true);}}}});
 async function refreshCatalog(){const token=++catalogRequest;try{const r=await api.listWheelFaces();if(!alive||token!==catalogRequest)return false;if(!r?.ok)throw Error(r?.error||'清单读取失败');catalog=[{id:'default',name:'默认',installed:true},...r.faces];faceSelect.update(catalog.map(f=>({value:f.id,label:f.id==='default'?'默认':f.name+' · '+(f.source==='local'?'本地导入':f.installed?'已下载':'可下载')})),choice||L.get().wheel.faceId);syncFaceStatus();return true;}catch(e){if(alive&&token===catalogRequest)wheelMessage('盘面清单读取失败：'+e.message,true);return false;}}
 async function switchFace(id){if(!data.loaded){wheelMessage('请先等待读取当前布局',true);return;}endGesture();const token=++faceRequest,selection={token,id,committed:false};pendingSelection=selection;wheelMessage('正在载入盘面…');try{const r=await host.selectFace(id);if(!alive||token!==faceRequest)return;if(!r?.ok){if(!r?.cancelled)throw Error(r?.error||'载入失败');return;}choice=null;hostChanged();wheelMessage('');syncFaceStatus();faceSelect.update(faceSelect.options,L.get().wheel.faceId);}catch(e){if(alive&&token===faceRequest){wheelMessage('盘面切换失败：'+e.message,true);choice=id;faceSelect.update(faceSelect.options,id);}}finally{if(pendingSelection===selection)pendingSelection=null;if(alive)syncFaceStatus();}}
 $('downloadFace').onclick=async()=>{if(downloadingFace)return;const id=choice||faceSelect.value||L.get().wheel.faceId,token=faceRequest;if(catalog.find(f=>f.id===id)?.installed){await switchFace(id);return;}downloadingFace=id;syncFaceAction();wheelMessage('正在下载并校验…');try{const r=await api.downloadWheelFace(id);if(!alive)return;if(!r?.ok)throw Error(r?.error||'下载未完成');await refreshCatalog();if(alive&&token===faceRequest&&(choice||faceSelect.value||L.get().wheel.faceId)===id){downloadingFace=null;await switchFace(id);}}catch(e){if(alive&&token===faceRequest&&(choice||faceSelect.value||L.get().wheel.faceId)===id)wheelMessage('下载失败：'+e.message+'；当前盘面保留，可重试',true);}finally{downloadingFace=null;if(alive)syncFaceAction();}};
 function displayMessage(value,error=false){const node=$('displayFeedback');node.textContent=value;node.hidden=!value;node.dataset.tone=error?'danger':'info';node.setAttribute('role',error?'alert':'status');}
 const displaySelect=new LX.Select($('displaySelect'),{label:'显示器',options:[],onChange:async value=>{endGesture();if(!flush()){setNativeState(nativeState);displayMessage('布局尚未保存，请先重试保存布局。',true);return;}displaySelect.button.disabled=true;displayMessage('正在切换显示器…');try{const r=await api.selectDisplay(Number(value));if(!alive)return;if(!r?.ok)throw Error(r?.error||'显示器切换未完成');setNativeState(r);displayMessage('');}catch(e){if(alive){setNativeState(nativeState);displayMessage('未能切换显示器：'+e.message+'；请重新选择。',true);}}finally{if(alive)displaySelect.button.disabled=false;}}});
 function setNativeState(value){nativeState={...nativeState,...value};if(value.directEditor)setDirectControls(value.directEditor.active&&value.directEditor.compact);dashboardPageSelect.update(dashboardPageSelect.options,String(nativeState.page||1));windowBar.update({maximized:nativeState.maximized});setTooltip($('maximize'),nativeState.maximized?'还原':'最大化');$('desktopStatus').textContent=nativeState.visible?'桌面 HUD 已开启':'桌面 HUD 已关闭';$('toggleVisible').textContent=nativeState.visible?'隐藏桌面 HUD':'显示桌面 HUD';desktopSwitch.setChecked(nativeState.visible);$('obsAddress').value=nativeState.baseUrl||location.origin+'/';displaySelect.update([{value:'0',label:'自动：鼠标所在显示器'},...(nativeState.displays||[]).map(d=>({value:String(d.index),label:d.label+' · '+d.bounds.width+'×'+d.bounds.height+' · '+Math.round(d.scaleFactor*100)+'%'}))],String(nativeState.monitor||0));if(value.shortcuts)syncShortcutStatus(value.shortcuts);if(Object.prototype.hasOwnProperty.call(value,'referenceSuppressed'))renderReferenceHint();}
 function text(id,value){const node=$(id);if(node.textContent!==value)node.textContent=value;}
 function processButtonInput(live=host.getLive()){
  const s=live.state,pressed=s.connected?s.buttons||[]:[];
  text('inputButtons',pressed.length?'当前按下：'+pressed.join(' · '):'当前没有按键按下');
  if(mapLearning){
   const fresh=pressed.filter(n=>!mapLearning.held.has(n));
   mapLearning.held=new Set(pressed);
   if(fresh.length){
    const id=mapLearning.id,faceId=mapLearning.faceId;
    clearMapLearning();
    if(writeMapping(id,fresh,faceId))wheelMessage('按键映射已更新');
   }
  }
 }
 function updateStatus(){const live=host.getLive(),{state:s}=live,g=s.game||{},summary=window.ManagerStatus.describe(live);text('gameStatus',summary.game.label);text('gameSource',summary.game.detail||(g.available?'':'进入赛道后接收驾驶数据。'));text('deviceStatus',summary.device.label);text('deviceNames',summary.device.detail);text('connectionSource',summary.game.label+(g.source?' · '+g.source:''));text('connectionHint',g.available?'':'进入赛道后接收驾驶数据。');$('connectionSource').dataset.tone=summary.game.tone; window.Fh6Manager?.receiveRelay(s.horizonRelay);text('overviewPreviewSource',summary.game.label+(summary.device.tone==='success'&&Object.values(s.hardware?.channels||{}).some(channel=>channel.state==='valid'&&Number.isFinite(channel.value))?' · 设备输入':''));$('gameStatus').dataset.tone=summary.game.tone;$('deviceStatus').dataset.tone=summary.device.tone;

  const capabilityNames={forces:'轮胎受力',loads:'轮胎载荷',slipRatio:'纵向滑移',slipAngle:'轮胎侧偏角',slipFeedback:'滑移反馈',roadOrientation:'路面方向',linearWheelSpeed:'车轮线速度',contactGeometry:'车轮接地点',bodyVelocity:'车身速度',nativeMotion:'原生运动数据'};
  const entries=Object.entries(g.capabilities||{}).filter(([key,value])=>capabilityNames[key]&&typeof value==='boolean').map(([key,value])=>[capabilityNames[key],value?'提供':'未提供']),signature=JSON.stringify(entries);if(signature!==capabilitiesKey){capabilitiesKey=signature;$('capabilities').replaceChildren(...(entries.length?entries:[['游戏数据','暂无能力信息']]).map(([key,value])=>{const row=document.createElement('div');row.className='capability-row';const name=document.createElement('span'),state=document.createElement('span');name.textContent=key;state.textContent=value;row.append(name,state);return row;}));}
  processButtonInput(live);
 }

 const SHORTCUT_DEFINITIONS={layout:{label:'编辑布局',accelerator:'Control+Alt+M'},visibility:{label:'显示/隐藏 HUD',accelerator:'Control+Alt+V'},resetGPeak:{label:'重置 G 峰值',accelerator:'Control+Alt+G'}};
 function normalizeShortcut(value){return String(value||'').replace(/\bCommandOrControl\b/gi,'Control').replace(/\bCtrl\b/gi,'Control').replace(/\bMeta\b/gi,'Win').replace(/\bSuper\b/gi,'Win');}
 function renderShortcutHint(){
  const hint=$('shortcutHint'),saved=shortcutSaved.layout;
  hint.textContent=shortcutNativeErrors.layout?'编辑布局快捷键未生效':saved?normalizeShortcut(saved)+' 编辑布局':'布局快捷键未绑定';
  if(shortcutNativeErrors.layout)hint.dataset.tone='danger';else delete hint.dataset.tone;
 }
 function syncShortcutStatus(shortcuts){
  if(!shortcuts||typeof shortcuts!=='object')return;
  let changed=false;
  for(const action of Object.keys(SHORTCUT_DEFINITIONS)){
   const entry=shortcuts[action];
   if(!entry||entry.accelerator!==null&&typeof entry.accelerator!=='string')continue;
   const disabled=entry.accelerator===null;
   const signature=JSON.stringify([entry.accelerator,!disabled&&entry.ok,entry.error||'']);
   if(signature===shortcutStatusSignatures[action])continue;
   shortcutStatusSignatures[action]=signature;
   const oldNativeError=shortcutNativeErrors[action];
   shortcutSaved[action]=entry.accelerator;
   shortcutNativeErrors[action]=!disabled&&entry.ok===false?entry.error||'快捷键冲突，请更换组合键。':'';
   if(shortcutNativeErrors[action]){
    if(!shortcutDrafts[action])shortcutDrafts[action]=entry.accelerator;
    shortcutMessage(action,shortcutNativeErrors[action],true);
   }else if(oldNativeError&&!shortcutErrors[action])shortcutMessage(action,'');
   renderShortcut(action);
   changed=true;
  }
  if(changed)renderShortcutHint();
 }
 function shortcutMessage(action,value,error=false){const status=$('shortcut-status-'+action);status.textContent=value;status.dataset.tone=error?'danger':'info';status.setAttribute('role',error?'alert':'status');}
 function shortcutGlobalMessage(value,error=false){const status=$('shortcutGlobalStatus');status.textContent=value;status.dataset.tone=error?'danger':'info';status.setAttribute('role',error?'alert':'status');}
 function renderShortcut(action){
  const saved=shortcutSaved[action],draft=shortcutDrafts[action],active=shortcutRecordingAction===action,busy=shortcutBusy[action];
  const input=document.querySelector('[data-shortcut-input='+action+']'),record=document.querySelector('[data-shortcut-record='+action+']');
  $('shortcut-current-'+action).textContent=saved===null?'未绑定':saved?normalizeShortcut(saved):'读取中…';
  input.value=draft||'';input.placeholder=active?'按下组合键，Esc取消':'点击录入';
  record.disabled=busy;record.setAttribute('aria-pressed',String(active));
  document.querySelector('[data-shortcut-save='+action+']').disabled=busy||!draft||draft===saved&&!shortcutErrors[action]&&!shortcutNativeErrors[action];
  document.querySelector('[data-shortcut-default='+action+']').disabled=busy;
  document.querySelector('[data-shortcut-unbind='+action+']').disabled=busy||!saved;
 }
 function renderShortcuts(){for(const action of Object.keys(SHORTCUT_DEFINITIONS))renderShortcut(action);}
 function enqueueShortcut(run){const request=shortcutQueue.then(run);shortcutQueue=request.catch(()=>{});return request;}
 function stopShortcutRecording({cancelDraft=true,statusText='录入已取消'}={}){if(shortcutStopPromise)return shortcutStopPromise;const action=shortcutRecordingAction||shortcutRecordingPendingAction;if(!action&&!shortcutRecording)return Promise.resolve(true);const revision=++shortcutRecordingRevision;shortcutRecordingAction=null;shortcutRecordingPendingAction=null;if(action){if(cancelDraft){shortcutDrafts[action]=shortcutRecordingStartDraft;shortcutErrors[action]='';}renderShortcut(action);if(cancelDraft&&shortcutNativeErrors[action])shortcutMessage(action,shortcutNativeErrors[action],true);else if(cancelDraft&&statusText)shortcutMessage(action,statusText);}shortcutRecordingStartDraft='';shortcutRecording=false;const request=(async()=>{try{const r=await enqueueShortcut(()=>api.setShortcutRecording(false));if(revision!==shortcutRecordingRevision)return false;shortcutRecording=!!r?.recording;if(r?.shortcuts)syncShortcutStatus(r.shortcuts);if(!r?.ok||shortcutRecording)throw Error(r?.error||'快捷键录入未结束');if(!action)shortcutGlobalMessage('');return true;}catch(e){if(alive&&revision===shortcutRecordingRevision){const text='无法结束录入：'+e.message;if(action)shortcutMessage(action,text,true);else shortcutGlobalMessage(text,true);}return false;}})();shortcutStopPromise=request.finally(()=>{shortcutStopPromise=null;});return shortcutStopPromise;}
 async function startShortcutRecording(action){if(shortcutBusy[action]||shortcutRecordingAction===action||shortcutRecordingPendingAction===action)return;if(!await stopShortcutRecording()||shortcutBusy[action])return;shortcutRecordingPendingAction=action;shortcutRecordingStartDraft=shortcutDrafts[action];shortcutErrors[action]='';const revision=++shortcutRecordingRevision;renderShortcut(action);shortcutMessage(action,'正在准备录入…');try{const r=await enqueueShortcut(()=>api.setShortcutRecording(true));if(!alive||revision!==shortcutRecordingRevision||shortcutRecordingPendingAction!==action)return;shortcutRecording=!!r?.recording;if(r?.shortcuts)syncShortcutStatus(r.shortcuts);if(!r?.ok||!shortcutRecording)throw Error(r?.error||'快捷键录入未启动');shortcutRecordingPendingAction=null;shortcutRecordingAction=action;renderShortcut(action);shortcutMessage(action,'按下 Ctrl 或 Alt 与另一个键；可加 Shift，Esc取消。');document.querySelector('[data-shortcut-input='+action+']').focus();}catch(e){if(alive&&revision===shortcutRecordingRevision){shortcutRecordingAction=null;shortcutRecordingPendingAction=null;shortcutRecordingStartDraft='';shortcutRecording=false;renderShortcut(action);shortcutMessage(action,'无法开始录入：'+e.message,true);}}}
 async function loadShortcuts(){try{const r=await api.getShortcuts();if(!alive)return;if(!r?.ok)throw Error(r?.error||'快捷键读取失败');syncShortcutStatus(r.shortcuts);shortcutRecording=!!r.recording;renderShortcuts();shortcutGlobalMessage('');if(shortcutRecording){shortcutGlobalMessage('正在结束未完成的快捷键录入…');await stopShortcutRecording({cancelDraft:false,statusText:null});}}catch(e){if(alive){for(const action of Object.keys(SHORTCUT_DEFINITIONS))shortcutMessage(action,'读取失败：'+e.message,true);shortcutGlobalMessage('快捷键读取失败：'+e.message,true);}}}
 async function saveShortcut(action,value=shortcutDrafts[action]){
  if(shortcutBusy[action]||value==='')return;
  const unbind=value===null;
  shortcutBusy[action]=true;
  renderShortcut(action);
  try{
   const recordingHere=shortcutRecordingAction===action||shortcutRecordingPendingAction===action;
   if((!unbind||recordingHere)&&!await stopShortcutRecording())return;
   if(!unbind)shortcutDrafts[action]=value;
   shortcutMessage(action,unbind?'正在取消绑定…':'正在保存…');
   const result=await enqueueShortcut(()=>api.setShortcut(action,value));
   if(!alive)return;
   if(!result?.ok)throw Error(result?.error||'快捷键设置未完成');
   shortcutDrafts[action]='';
   shortcutErrors[action]='';
   syncShortcutStatus({[action]:result});
   shortcutMessage(action,unbind?'已释放组合键':'已保存');
  }catch(e){
   if(alive){
    shortcutErrors[action]=e.message;
    shortcutMessage(action,(unbind?'取消绑定失败：':'保存失败：')+e.message,true);
   }
  }finally{
   shortcutBusy[action]=false;
   if(alive)renderShortcut(action);
  }
 }
 function captureShortcutKey(action,e){const modifiers=e.ctrlKey||e.altKey||e.shiftKey||e.metaKey;if(e.key==='Tab'&&!modifiers)return;if(shortcutRecordingAction!==action){if(e.key==='Enter'||e.key===' '){e.preventDefault();e.stopPropagation();void startShortcutRecording(action);}return;}e.preventDefault();e.stopPropagation();if(e.key==='Escape'){void stopShortcutRecording({cancelDraft:true,statusText:'已取消录入'});return;}if(e.metaKey||e.key==='Meta'){shortcutMessage(action,'此 Windows 版本不能绑定 Win 键；草稿未更改。',true);return;}if(['Control','Alt','Shift'].includes(e.key))return;if(!e.ctrlKey&&!e.altKey){shortcutMessage(action,'组合键需要 Ctrl 或 Alt，可加 Shift。',true);return;}const named={Space:'Space',ArrowUp:'Up',ArrowDown:'Down',ArrowLeft:'Left',ArrowRight:'Right',Backspace:'Backspace',Delete:'Delete',Enter:'Enter',Tab:'Tab',Home:'Home',End:'End',PageUp:'PageUp',PageDown:'PageDown',Insert:'Insert',' ':'Space'},key=/^Key[A-Z]$/.test(e.code)?e.code.slice(3):/^Digit[0-9]$/.test(e.code)?e.code.slice(5):/^F(?:[1-9]|1[0-9]|2[0-4])$/.test(e.key)?e.key:named[e.key]||named[e.code]||(/^[a-z0-9]$/i.test(e.key)?e.key.toUpperCase():null);if(!key){shortcutMessage(action,'无法识别此按键，请使用字母、数字、方向键或功能键。',true);return;}const value=[e.ctrlKey?'Control':null,e.altKey?'Alt':null,e.shiftKey?'Shift':null,key].filter(Boolean).join('+');shortcutDrafts[action]=value;shortcutErrors[action]='';renderShortcut(action);shortcutMessage(action,'待保存');void stopShortcutRecording({cancelDraft:false,statusText:null}).then(stopped=>{if(stopped&&alive)document.querySelector('[data-shortcut-save="'+action+'"]').focus();});}
 for(const action of Object.keys(SHORTCUT_DEFINITIONS)){const input=document.querySelector('[data-shortcut-input="'+action+'"]');input.onkeydown=e=>captureShortcutKey(action,e);input.onclick=()=>{if(shortcutRecordingAction!==action&&shortcutRecordingPendingAction!==action)void startShortcutRecording(action);};input.onblur=()=>{if(shortcutRecordingAction===action||shortcutRecordingPendingAction===action)void stopShortcutRecording({cancelDraft:true,statusText:'录入已结束'});};document.querySelector('[data-shortcut-record="'+action+'"]').onclick=()=>void startShortcutRecording(action);document.querySelector('[data-shortcut-save="'+action+'"]').onclick=()=>void saveShortcut(action);document.querySelector('[data-shortcut-default="'+action+'"]').onclick=()=>void saveShortcut(action,SHORTCUT_DEFINITIONS[action].accelerator);document.querySelector('[data-shortcut-unbind="'+action+'"]').onclick=()=>void saveShortcut(action,null);}
 async function resetGPeak(button){button.disabled=true;const status=$('gPeakResetStatus');try{const r=await host.resetGPeak();if(r?.ok===false)throw Error(r.error||'重置未完成');$('overviewResetG').textContent='重置本段G峰值';status.textContent='本段G峰值已重置';status.dataset.tone='success';$('overviewGStatus').textContent='本段G峰值已重置';$('overviewGStatus').dataset.tone='success';}catch(e){status.textContent='重置失败：'+e.message;status.dataset.tone='danger';$('overviewGStatus').textContent=status.textContent;$('overviewGStatus').dataset.tone='danger';}finally{button.disabled=false;}}
 const settingsDisclosures=new Map();
 for(const section of document.querySelectorAll('[data-settings-disclosure]')){
  const button=section.firstElementChild.firstElementChild;
  const disclosure=new LX.Disclosure(button,section.lastElementChild);
  if(button.id)settingsDisclosures.set(button.id,disclosure);
 }
 $('overviewConnectionHelp').onclick=async()=>{if(await navigate('connections')){connectionTabs.setValue('connection-telemetry');highlightConnectionAction('connection-telemetry');settingsDisclosures.get('connectionHelp').setExpanded(true);$('connectionHelp').focus();}};$('overviewResetG').onclick=()=>resetGPeak($('overviewResetG'));$('propertyResetG').onclick=()=>resetGPeak($('propertyResetG'));

 let updateState={},updateBusy=false,updateError='',updateEvents=0,releaseNotesKey='';
 const updateIsBusy=()=>updateBusy||['checking','downloading','applying','installing'].includes(updateState.phase);
 function renderUpdate(value){
  if(!alive)return;updateState=value||{};const v=updateState,p=v.pending,busy=updateIsBusy();
  $('updateCurrent').textContent='版本 '+(v.currentVersion||'未知')+(v.effectiveVersion&&v.effectiveVersion!==v.currentVersion?' · 算法版本 '+v.effectiveVersion:'');
  const installation=v.installation,installing=v.phase==='installing';
  const installationText=({preparing:'正在准备更新…',stopping:'正在更新…',copying:'正在更新…',finalizing:'正在更新…',restarting:'正在更新…',error:'更新未完成'}[installation?.phase])||'正在更新…';
  const copied=installation?.copied,total=installation?.total;
  const installProgress=installing&&installation?.phase==='copying'&&Number.isSafeInteger(copied)&&Number.isSafeInteger(total)&&total>0&&copied>=0&&copied<=total;
  const {receivedBytes,totalBytes}=v,downloading=v.phase==='downloading';
  const downloadProgress=Number.isSafeInteger(receivedBytes)&&receivedBytes>=0&&Number.isSafeInteger(totalBytes)&&totalBytes>0;
  const downloadText='正在下载…';
  const checkedCurrent=v.phase==='current'&&v.checkedAt&&v.release,latest=checkedCurrent&&v.release.version===v.currentVersion;
  const appliedText=({'components-applied':'组件包已应用，可在组件页选择。','algorithms-applied':'算法包已应用。','wheel-applied':'盘面已导入，可在盘面页选择。','defaults-restored':'已恢复默认算法与组件。'})[v.result]||'';
  const status=updateError||v.error||(installing?installationText:'')||({checking:'正在检查更新…',downloading:downloadText,applying:'正在应用…',current:checkedCurrent?(latest?'已是最新':v.canSetup?'可更新完整版本':'无需更新'):'',ready:p?.kind==='setup'?'可以安装更新':p?'请确认包内容后应用':'',idle:appliedText||v.message||'',available:v.available&&!v.canSetup&&!v.canHotfix?(v.message?v.message+'；请打开发布说明下载安装包。':'请打开发布说明下载安装包。'):(v.message||'')}[v.phase])||'';
  $('updateStatus').textContent=status;$('updateStatus').hidden=!status;$('updateStatus').dataset.tone=updateError||v.error?'danger':latest?'success':'info';
  $('updateProgress').hidden=!installing&&!downloading;
  const progress=installProgress?copied:downloading&&downloadProgress?receivedBytes:null;
  const progressTotal=installProgress?total:totalBytes;
  U.setProgress($('updateProgress'),progress,progressTotal);
  $('updateProgress').setAttribute('aria-label',downloading?'下载进度':'安装进度');
  $('updateProgressText').hidden=progress===null;
  $('updateProgressText').textContent=progress===null?'':Math.min(100,Math.floor(progress/progressTotal*100))+'%';
  $('page-updates').setAttribute('aria-busy',String(busy));
  $('updateChecked').textContent=v.checkedAt?'上次检查：'+new Date(v.checkedAt).toLocaleString():'';
  $('updateNavBadge').hidden=!v.available;document.querySelector('[data-page=updates]').setAttribute('aria-label',v.available?'版本与更新，有可用更新':'版本与更新');$('updateReleaseCard').hidden=!v.release;$('updateReleaseTitle').textContent=v.release?(v.available?'更新至 '+v.release.version+' · 发布说明':'发布说明 · '+v.release.version):'发布说明';const releaseKey=String(v.release?.version||'')+':'+String(!!v.available);if(releaseKey!==releaseNotesKey){releaseNotesKey=releaseKey;settingsDisclosures.get('releaseNotesDisclosure').setExpanded(!!v.available);}$('updateImpact').hidden=!v.available&&p?.kind!=='setup';
  const notes=$('updateNotes'),release=v.release;notes.replaceChildren();
  if(release){
   const history=release.history||release.versionHistory||[];
   if(v.available&&release.notesStatus!=='complete'){const message=document.createElement('p');message.className='muted';message.textContent=release.notesError?'历史记录暂不可用，以下为目标版本说明。':'此发布未提供完整历史，以下为目标版本说明。';notes.append(message);}
   if(release.notesStatus==='complete'&&history.length){
    for(const item of history){const section=document.createElement('section'),title=document.createElement('h3'),body=document.createElement('pre');title.textContent='版本 '+item.version;body.textContent=item.notes;section.append(title,body);notes.append(section);}
   }else{const body=document.createElement('pre');body.textContent=v.available&&release.notesStatus==='complete'?'此更新区间没有单独的变更记录。':release.notes||'此版本未提供版本说明。';notes.append(body);}
  }
  $('updateRelease').hidden=!v.release?.url;$('updateHotfix').hidden=!v.canHotfix;$('updateSetup').hidden=p?.kind!=='setup'&&!v.canSetup;
  $('updatePending').hidden=!p||p.kind==='setup';$('updatePendingTitle').textContent=p?((p.kind==='wheel'?'盘面包':p.kind==='components'?'组件包':'算法包')+' · '+(p.version||p.name||'本地包')):'';
  $('updatePendingWarning').textContent=p?.executable?'此包包含可执行代码，仅应用你信任的来源。应用后会刷新画面。':'应用后可在盘面页选择。';
  const definitionNames={component:'组件',algorithm:'算法',presentation:'样式',animation:'动画',theme:'配色'};$('updateDefinitions').replaceChildren(...(p?.definitions||[]).map(d=>Object.assign(document.createElement('li'),{textContent:(definitionNames[d.kind]||'扩展')+' · '+d.label})));
  $('updateFiles').replaceChildren(...(p?.files||[]).map(file=>Object.assign(document.createElement('li'),{textContent:file})));
  const packages=v.components?.packages||[];$('updateActive').hidden=!v.active&&!packages.length&&!v.components?.error;$('updateActiveText').textContent=[v.active?'当前算法：'+v.active.version+' · '+(v.active.source==='local'?'本地导入':'官方热更新'):'',packages.length?'已安装组件包：'+packages.map(p=>p.id+' '+p.version).join('、'):'',v.components?.error?'组件配置无法读取：'+v.components.error:''].filter(Boolean).join('；');
  const primary=p?.kind==='setup'?'updateSetup':!$('updatePending').hidden?'updateApply':
   !$('updateSetup').hidden?'updateSetup':!$('updateHotfix').hidden?'updateHotfix':'updateCheck';
  for(const id of ['updateCheck','updateHotfix','updateSetup','updateApply'])
   $(id).classList.toggle('lx-button--primary',id===primary);
  for(const id of ['updateCheck','updateHotfix','updateSetup','updateImport','updateApply','updateClear','updateRelease'])$(id).disabled=busy;
 }
 // Pushed state is authoritative; a delayed initial read or action reply cannot replace newer progress.
 async function updateAction(action){if(updateIsBusy())return;updateBusy=true;updateError='';updateEvents++;renderUpdate(updateState);const events=updateEvents;try{const r=await action();if(!alive)return;if(r?.state&&events===updateEvents)renderUpdate(r.state);if(r?.ok===false&&!r.cancelled)updateError=r.error||'操作未完成';}catch(e){if(alive)updateError=e.message;}finally{updateBusy=false;if(alive)renderUpdate(updateState);}}
 async function installFullUpdate(){
  if(updateState.pending?.kind!=='setup'){
   const downloaded=await api.downloadUpdate('setup');
   if(!alive||downloaded?.ok===false||downloaded?.cancelled)return downloaded;
   if(downloaded?.state?.pending?.kind!=='setup')throw Error('完整更新尚未准备好，请重试');
  }
  if(!alive)return;
  return api.installUpdate();
 }
 function prepareUpdate(){if(!canLeaveDevice())return false;cancelFaceIntent();return flush();}
 $('updateCheck').onclick=()=>updateAction(()=>api.checkUpdates());$('updateHotfix').onclick=()=>updateAction(()=>api.downloadUpdate('hotfix'));$('updateSetup').onclick=()=>updateAction(installFullUpdate);$('updateImport').onclick=()=>updateAction(()=>api.importUpdate());$('updateApply').onclick=()=>updateAction(()=>api.applyUpdate());$('updateClear').onclick=()=>updateAction(()=>api.clearUpdateModules());$('updateRelease').onclick=()=>updateAction(()=>api.openUpdateRelease());
 api.onUpdateState(value=>{updateEvents++;updateError='';renderUpdate(value);});const initialUpdateEvents=updateEvents;api.getUpdateState().then(r=>{if(alive&&initialUpdateEvents===updateEvents&&!updateBusy)renderUpdate(r.state||r);}).catch(e=>{if(alive&&initialUpdateEvents===updateEvents&&!updateBusy){updateError=e.message;renderUpdate(updateState);}});
 function setDeviceActive(){window.InputSetup.setActive(alive&&!suspended&&!document.hidden&&page==='devices');}
 // Component choices are drafts; grouped components share one unified choice while persisting per-component selections.
 const componentAxes=[['algorithm','算法','algorithms'],['presentation','样式','presentations'],['animation','动画','animations'],['theme','配色','themes'],['assistance','辅助','assistances']];
 const COMPONENT_GROUPS=[
  {id:'group.pedals',label:'油门与刹车响应',members:['throttle','brake'],summary:'同步配置油门、刹车的轮胎响应算法与边框样式'},
  {id:'group.lateral-response',label:'转向与横向裕度',members:['frontResponse','rearResponse'],summary:'同步配置左、右四条横向裕度条的算法与样式'},
  {id:'group.lateral-angle',label:'前后轴侧滑角',members:['frontLateral','rearLateral'],summary:'同步配置前轴、后轴侧滑角的显示策略与样式'},
  {id:'group.wheel-slip',label:'四轮滑移',members:['slip0','slip1','slip2','slip3'],summary:'同步配置四个车轮的滑移率与锁止样式'},
  {id:'handling',label:'推头 / 甩尾 / 侧摆',members:['handling']},
  {id:'gBall',label:'G 力球',members:['gBall']},
  {id:'wheel',label:'方向盘盘面',members:['wheel']},
  {id:'dashboard',label:'独立仪表',members:['dashboard']},
  {id:'decel',label:'实际减速',members:['decel']},
  {id:'handbrake',label:'手刹',members:['handbrake']},
  {id:'statuses',label:'ABS / TC / ESC',members:['statuses']},
  {id:'flags',label:'iRacing 旗语',members:['flags']}
 ];
 const groupForComponent=id=>COMPONENT_GROUPS.find(g=>g.id===id||g.members.includes(id))?.id||id;
 let componentCatalog=null,componentId='group.pedals',componentBusy=false,componentRequest=0,componentError='',componentCatalogUsable=false,algoExplainMode='summary';
 const componentDrafts=new Map(),componentControls=new Map();
 const componentOptions=(items=[],selected)=>{const current=items.find(item=>item.id===selected);return items.filter(item=>item.id===selected||!item.deprecated&&!(current?.deprecated&&item.id===current.replacement));};
 const componentChoice=value=>({...value,assistance:value?.assistance===undefined?'none':value.assistance,...(value?.params?{params:{...value.params}}:{})});

 // Adaptive choice control: 2-4 options use LX.Segments (direct visible buttons); >4 options fall back to LX.Select.
 function createAdaptiveChoice(container,{label,onChange}){
  const segHost=document.createElement('div');
  const selHost=document.createElement('div');
  container.append(segHost,selHost);
  const select=new LX.Select(selHost,{label,options:[],onChange});
  let segments=null,segSig='';
  return {
   update(options,value,disabled){
    const useSegments=options.length>=2&&options.length<=4;
    segHost.hidden=!useSegments;
    selHost.hidden=useSegments;
    if(useSegments){
     const sig=JSON.stringify(options.map(o=>[o.value,o.label,!!o.disabled]));
     if(sig!==segSig){
      segments?.destroy();
      segHost.replaceChildren(...options.map(o=>{
       const b=document.createElement('button');
       b.type='button';b.dataset.segment=o.value;b.textContent=o.label;b.disabled=disabled||!!o.disabled;
       return b;
      }));
      segments=new LX.Segments(segHost,{label,value,onChange});
      segSig=sig;
     }else{
      for(const b of segHost.querySelectorAll('[data-segment]')){
       const opt=options.find(o=>o.value===b.dataset.segment);
       b.disabled=disabled||!!opt?.disabled;
      }
      segments?.setValue(value);
     }
    }else{
     if(segments){segments.destroy();segments=null;segSig='';segHost.replaceChildren();}
     select.update(options,value);
     select.button.disabled=disabled;
    }
   },
   setHidden(hidden){segHost.hidden=hidden||segHost.hidden;selHost.hidden=hidden||selHost.hidden;if(hidden){segHost.hidden=true;selHost.hidden=true;}},
   focus(){if(!segHost.hidden)segHost.querySelector('[data-segment]')?.focus();else select.button.focus();}
  };
 }

 const componentSelect=new LX.Select($('componentSelect'),{label:'组件分组',options:[],onChange:id=>{componentId=id;componentError='';resetComponentPreview();renderComponents();}});
 function currentGroup(){
  const list=componentCatalog?.components||[];
  const present=new Set(list.map(c=>c.id));
  const groups=COMPONENT_GROUPS.map(g=>({...g,members:g.members.filter(m=>present.has(m))})).filter(g=>g.members.length);
  const known=new Set(groups.flatMap(g=>g.members));
  for(const c of list)if(!known.has(c.id))groups.push({id:c.id,label:c.label,members:[c.id]});
  return {groups,active:groups.find(g=>g.id===componentId)||groups.find(g=>g.members.includes(componentId))||groups[0]||null};
 }
 function canonicalAlgo(entry,algoId){
  const list=entry?.algorithms||[],item=list.find(a=>a.id===algoId);
  if(item?.deprecated&&item.replacement)return item.replacement;
  if(list.length===1&&list[0].id===algoId)return '__fixed__';
  return algoId;
 }
 function adaptChoiceForMember(targetEntry,sourceEntry,draft){
  const adapted=componentChoice(clone(draft));
  if(!targetEntry)return adapted;
  const targetAlgos=targetEntry.algorithms||[];
  if(!targetAlgos.some(a=>a.id===adapted.algorithm)){
   const srcItem=sourceEntry?.algorithms?.find(a=>a.id===adapted.algorithm);
   if(srcItem?.replacement&&targetAlgos.some(a=>a.id===srcItem.replacement))adapted.algorithm=srcItem.replacement;
   else if(targetEntry.selection?.algorithm&&targetAlgos.some(a=>a.id===targetEntry.selection.algorithm))adapted.algorithm=targetEntry.selection.algorithm;
   else if(targetAlgos[0])adapted.algorithm=targetAlgos[0].id;
  }
  return adapted;
 }
 function setGroupDraftAxis(group,updater){
  if(!group)return;
  const primary=componentCatalog?.components?.find(c=>c.id===group.members[0]);
  const primaryDraft=componentChoice(clone(componentDrafts.get(group.members[0])||primary?.selection));
  updater(primaryDraft,group.members[0]);
  for(const mid of group.members){
   const memberEntry=componentCatalog?.components?.find(c=>c.id===mid);
   componentDrafts.set(mid,adaptChoiceForMember(memberEntry,primary,primaryDraft));
  }
 }
 for(const [axis,label]of componentAxes.filter(([axis])=>axis!=='theme')){
  const field=document.createElement('div');field.className='lx-field';
  const title=document.createElement('span');title.textContent=label;
  const container=document.createElement('div');field.append(title,container);
  const description=document.createElement('p');description.className='component-description';
  const group=$(axis==='algorithm'?'componentAlgorithmFields':axis==='assistance'?'componentAccessFields':'componentDisplayFields');
  const fixedValue=document.createElement('p');fixedValue.className='component-fixed-value';fixedValue.hidden=true;
  field.append(fixedValue);group.append(field,description);
  componentControls.set(axis,{
   title,label,fixedValue,
   control:createAdaptiveChoice(container,{label,onChange:value=>{
    const {active}=currentGroup();
    setGroupDraftAxis(active,draft=>{draft[axis]=value;});
    componentError='';renderComponents();
   }}),
   description
  });
 }
 const algoDetailToggle=createAdaptiveChoice($('componentAlgoDetailToggle'),{
  label:'算法说明详略',
  onChange:value=>{algoExplainMode=value;renderComponents();}
 });
 const themeField=document.createElement('div');themeField.className='lx-field';const themeTitle=document.createElement('span');themeTitle.textContent='配色';const themeContainer=document.createElement('div');themeField.append(themeTitle,themeContainer);$('componentAccessFields').append(themeField);
 const themeTypeField=document.createElement('div');themeTypeField.className='lx-field component-theme-type';const themeTypeTitle=document.createElement('span');themeTypeTitle.textContent='色弱类型';const themeTypeContainer=document.createElement('div');themeTypeField.append(themeTypeTitle,themeTypeContainer);$('componentAccessFields').append(themeTypeField);
 const themeDescription=document.createElement('p');themeDescription.className='component-description';$('componentAccessFields').append(themeDescription);
 const themeFamily=t=>t?.family||'standard',themeTypeLabels={protan:'Protan（红弱）',deutan:'Deutan（绿弱）',tritan:'Tritan（蓝黄弱）'};
 const componentThemeControl=createAdaptiveChoice(themeContainer,{label:'配色',onChange:value=>{
  const {active}=currentGroup(),c=componentEntry(),themes=c?.themes||[],currentDraft=c&&componentDrafts.get(c.id);
  const item=themes.find(t=>themeFamily(t)===value&&t.id===currentDraft?.theme)||themes.find(t=>themeFamily(t)===value);
  if(item){setGroupDraftAxis(active,draft=>{draft.theme=item.id;});componentError='';renderComponents();}
 }});
 const componentThemeTypeControl=createAdaptiveChoice(themeTypeContainer,{label:'色弱类型',onChange:value=>{
  const {active}=currentGroup();
  setGroupDraftAxis(active,draft=>{draft.theme=value;});
  componentError='';renderComponents();
 }});
 let componentPreviewLeft=null,componentPreviewRight=null,componentPreviewPlaying=true,componentPreviewTime=0,componentPreviewLast=null,componentPreviewSource='demo';
 const previewSourceHolder=document.createElement('div');previewSourceHolder.className='component-preview-source-select';$('componentPreviewSource').before(previewSourceHolder);
 const componentSourceControl=createAdaptiveChoice(previewSourceHolder,{label:'预览数据',onChange:value=>{componentPreviewSource=value;resetComponentPreview();}});
 componentSourceControl.update([{value:'demo',label:'演示数据'},{value:'auto',label:'实时输入'}],'demo',false);
 function disposeComponentPreview(){componentPreviewLeft?.dispose();componentPreviewRight?.dispose();componentPreviewLeft=null;componentPreviewRight=null;componentPreviewLast=null;}
 function resetComponentPreview(){componentPreviewLeft?.reset();componentPreviewRight?.reset();componentPreviewTime=0;componentPreviewLast=null;startPaint();}
 function paintComponents(now){
  if(componentPreviewPlaying&&componentPreviewLast!==null)componentPreviewTime+=Math.max(0,now-componentPreviewLast);componentPreviewLast=componentPreviewPlaying?now:null;
  const c=componentEntry(),draft=c&&componentDrafts.get(c.id);if(!c||!draft)return;
  try{componentPreviewLeft||=host.createComponentPreview();componentPreviewRight||=host.createComponentPreview();const results=[];
   for(const [target,controller,selection]of [[$('componentCanvas'),componentPreviewLeft,c.selection],[$('componentDraftCanvas'),componentPreviewRight,draft]]){const rect=target.getBoundingClientRect(),width=rect.width,height=rect.height;if(!width||!height)continue;const dpr=devicePixelRatio||1,pw=Math.round(width*dpr),ph=Math.round(height*dpr);if(target.width!==pw||target.height!==ph){target.width=pw;target.height=ph;}const ctx=target.getContext('2d');ctx.setTransform(dpr,0,0,dpr,0,0);ctx.clearRect(0,0,width,height);results.push(controller.draw(ctx,{component:c.id,selection:componentChoice(clone(selection)),time:componentPreviewTime,width,height,source:componentPreviewSource}));}
   const failure=results.find(r=>r?.ok===false);if(failure)throw Error(failure.error||'当前组合暂无法预览');const input=results[0];$('componentPreviewSource').textContent='暂无实时数据，正在演示';$('componentPreviewSource').hidden=componentPreviewSource!=='auto'||input?.source==='live';$('componentPreviewStatus').textContent='';$('componentPreviewStatus').dataset.tone='info';
  }catch(e){$('componentPreviewStatus').textContent='预览暂不可用：'+e.message;$('componentPreviewStatus').dataset.tone='danger';}
  if(componentPreviewPlaying)startPaint();
 }
 $('componentPreviewPlay').onclick=()=>{componentPreviewPlaying=!componentPreviewPlaying;componentPreviewLast=null;$('componentPreviewPlay').textContent=componentPreviewPlaying?'暂停':'播放';$('componentPreviewPlay').setAttribute('aria-pressed',String(componentPreviewPlaying));startPaint();};$('componentPreviewReset').onclick=resetComponentPreview;
 const componentEntry=()=>{const {active}=currentGroup();return active?componentCatalog?.components?.find(c=>c.id===active.members[0]):null;};
 const componentDirty=c=>{
  if(!c)return false;
  const draft=componentChoice(componentDrafts.get(c.id)),applied=componentChoice(c.selection);
  if(componentAxes.some(([axis])=>draft[axis]!==applied[axis]))return true;
  if(c.params?.length)return c.params.some(p=>(draft.params?.[p.id]??p.default)!==(applied.params?.[p.id]??p.default));
  return false;
 };
 const groupDirty=g=>!!g&&g.members.some(id=>componentDirty(componentCatalog?.components?.find(c=>c.id===id)));
 const groupDiverged=g=>{
  if(!g||g.members.length<2)return false;
  const firstEntry=componentCatalog?.components?.find(c=>c.id===g.members[0]);
  const first=componentChoice(firstEntry?.selection);
  return g.members.slice(1).some(id=>{
   const curEntry=componentCatalog?.components?.find(c=>c.id===id);
   const cur=componentChoice(curEntry?.selection);
   return componentAxes.some(([axis])=>axis==='algorithm'
    ? canonicalAlgo(curEntry,cur.algorithm)!==canonicalAlgo(firstEntry,first.algorithm)
    : cur[axis]!==first[axis]);
  });
 };
 function componentResult(c,selection){
  // The catalog supplies compatibility as data; never execute imported modules in the manager.
  if(!c||!selection)return {ok:false,reason:'尚未读取组件配置'};selection=componentChoice(selection);
  for(const [axis,,key]of componentAxes){const item=c[key]?.find(o=>o.id===selection[axis]);if(!item)return {ok:false,reason:'所选配置已不可用，请重新选择'};if(item.compatible===false)return {ok:false,reason:item.reason||'此选项与当前组件不兼容'};}
  const pair=c.compatibility?.find(row=>componentAxes.filter(([axis])=>axis!=='assistance').every(([axis])=>row[axis]===selection[axis]));
  if(!pair)return {ok:false,reason:'此组合暂不可用'};return {ok:pair.ok===true,reason:pair.reason|| (pair.ok?'组合可用':'此组合不兼容')};
 }
 function groupResult(g){
  if(!g)return {ok:false,reason:'尚未读取组件配置'};
  for(const id of g.members){
   const entry=componentCatalog?.components?.find(c=>c.id===id);
   const r=componentResult(entry,componentDrafts.get(id));
   if(!r.ok)return r;
  }
  return {ok:true,reason:'组合可用'};
 }
  let paramRenderedSig='';
  function renderComponentParams(c,draft){
   const box=$('componentParamFields');
   const defs=c?.params||[];
   box.hidden=!defs.length;
   if(!defs.length){if(paramRenderedSig){box.replaceChildren();paramRenderedSig='';}return;}
   const sig=c.id+':'+defs.map(p=>p.id).join(',');
   if(sig!==paramRenderedSig){
    box.replaceChildren(...defs.map(p=>{
     const row=document.createElement('div');row.className='component-param-row';
     const head=document.createElement('div');head.className='component-param-head';
     const label=document.createElement('span');label.textContent=p.label;
     const val=document.createElement('output');val.className='component-param-value';val.dataset.paramOutput=p.id;
     head.append(label,val);
     const input=document.createElement('input');input.className='lx-range';input.type='range';input.min=String(p.min);input.max=String(p.max);input.step=String(p.step);input.dataset.paramInput=p.id;input.setAttribute('aria-label',p.label);
     input.oninput=()=>{
      const {active}=currentGroup();
      const digits=Number.isInteger(p.precision)?p.precision:2;
      const num=Number(Number(input.value).toFixed(digits));
      setGroupDraftAxis(active,d=>{d.params={...(d.params||{}),[p.id]:num};});
      componentError='';renderComponents();
     };
     row.append(head,input);
     if(p.description){const desc=document.createElement('p');desc.className='component-description';desc.textContent=p.description;row.append(desc);}
     return row;
    }));
    paramRenderedSig=sig;
   }
   for(const p of defs){
    const digits=Number.isInteger(p.precision)?p.precision:2;
    const cur=draft?.params?.[p.id]??p.default;
    const input=box.querySelector('[data-param-input="'+p.id+'"]');
    const out=box.querySelector('[data-param-output="'+p.id+'"]');
    if(input){if(Number(input.value)!==cur)input.value=String(cur);input.disabled=componentBusy||!c;}
    if(out)out.textContent=Number(cur).toFixed(digits);
   }
  }
  function renderComponents(){
  const {groups,active}=currentGroup();
  if(active)componentId=active.id;
  const c=componentEntry(),draft=c&&componentChoice(componentDrafts.get(c.id)),result=groupResult(active);
  if(c&&active){for(const id of active.members)if(!componentDrafts.has(id)){const m=componentCatalog?.components?.find(x=>x.id===id);componentDrafts.set(id,adaptChoiceForMember(m,c,draft));}}
  const previewBounds=c&&L.byId.get(c.id)?.bounds;if(previewBounds)$('page-components').style.setProperty('--component-preview-aspect',Math.max(1,Math.min(3,previewBounds[2]/previewBounds[3])));
  componentSelect.update(groups.map(g=>({value:g.id,label:g.label+(g.members.length>1?'（'+g.members.length+'项同组）':'')})),active?.id||'');
  componentSelect.button.disabled=componentBusy||!groups.length;
  const membersText=active&&active.members.length>1?(active.summary||('包含：'+active.members.map(id=>componentCatalog?.components?.find(x=>x.id===id)?.label||id).join('、'))):'';
  $('componentGroupMembers').textContent=membersText;$('componentGroupMembers').hidden=!membersText;
  const diverged=groupDiverged(active);
  $('componentGroupDivergence').textContent=diverged?'检测到该组内旧配置存在差异；点击“应用”后将统一为当前选择。':'';
  $('componentGroupDivergence').hidden=!diverged;
  for(const [axis,,key]of componentAxes.filter(([axis])=>axis!=='theme')){
   const ctl=componentControls.get(axis),options=componentOptions(c?.[key]||[],draft?.[axis]).map(o=>{
    const compatibility=componentResult(c,{...draft,[axis]:o.id});
    return {value:o.id,label:o.label+(!compatibility.ok?' · 不可用':''),disabled:o.compatible===false};
   });
   const item=c?.[key]?.find(o=>o.id===draft?.[axis]);
   const fixed=!!c&&options.length===1&&options[0].value===draft?.[axis];
   ctl.control.update(options,draft?.[axis],componentBusy||!c||fixed);
   ctl.control.setHidden(fixed);
   ctl.fixedValue.hidden=!fixed;ctl.fixedValue.textContent=fixed?options[0].label:'';
   ctl.title.textContent=fixed?ctl.label+'（固定）':ctl.label;
   if(axis==='algorithm'){
    ctl.description.textContent='';ctl.description.hidden=true;
    const summaryText=item?.summary||item?.description||'';
    const detailText=item?.detail||summaryText;
    const hasDetail=!!item?.detail&&item.detail!==summaryText;
    $('componentAlgoDetailToggle').hidden=!hasDetail;
    if(hasDetail)algoDetailToggle.update([{value:'summary',label:'简略'},{value:'detail',label:'详尽（含公式）'}],algoExplainMode,componentBusy);
    const explainNode=$('componentAlgoExplain');
    const shown=algoExplainMode==='detail'&&hasDetail?detailText:summaryText;
    explainNode.textContent=shown;
    explainNode.dataset.mode=algoExplainMode==='detail'&&hasDetail?'detail':'summary';
    explainNode.hidden=!shown;
   }else{
    ctl.description.textContent=options.length>1&&!(axis==='assistance'&&item?.id==='none')?(item?.description||''):'';
    ctl.description.hidden=!ctl.description.textContent;
   }
  }
  renderComponentParams(c,draft);
  const themes=c?.themes||[],selectedTheme=themes.find(t=>t.id===draft?.theme),family=themeFamily(selectedTheme),families=[['standard','默认'],['colorblind','色弱'],['contrast','高对比']];
  const familyOptions=families.filter(([id])=>themes.some(t=>themeFamily(t)===id)).map(([value,label])=>{
   const groupThemes=themes.filter(t=>themeFamily(t)===value);
   const anyCompatible=groupThemes.some(t=>componentResult(c,{...draft,theme:t.id}).ok);
   const allDisabled=groupThemes.every(t=>t.compatible===false);
   return {value,label:label+(!anyCompatible?' · 不可用':''),disabled:allDisabled};
  });
  componentThemeControl.update(familyOptions,family,componentBusy||!c);
  const subtypes=themes.filter(t=>themeFamily(t)===family);
  themeTypeTitle.textContent=family==='colorblind'?'色弱类型':'配色方案';
  themeTypeField.hidden=family!=='colorblind'&&subtypes.length<2;
  if(!themeTypeField.hidden){
   componentThemeTypeControl.update(subtypes.map(t=>{
    const compatibility=componentResult(c,{...draft,theme:t.id});
    const baseLabel=family==='colorblind'?(themeTypeLabels[t.type]||t.label):t.label;
    return {value:t.id,label:baseLabel+(!compatibility.ok?' · 不可用':''),disabled:t.compatible===false};
   }),draft?.theme,componentBusy||subtypes.length<2);
  }
  themeDescription.textContent='';themeDescription.hidden=true;
  $('componentCurrentTitle').textContent=c&&!componentCatalogUsable?'上次读取':'已应用';
  const dirty=groupDirty(active)||diverged;
  const otherDrafts=groups.filter(g=>g.id!==active?.id&&groupDirty(g));
  $('componentDraftDirectory').hidden=!otherDrafts.length;
  $('componentDraftSummaryText').textContent='另有'+otherDrafts.length+'组未应用草稿';
  $('componentDraftList').replaceChildren(...otherDrafts.map(g=>{const b=document.createElement('button');b.className='lx-button';b.textContent=g.label+' · 未应用';b.onclick=()=>{componentId=g.id;componentError='';resetComponentPreview();renderComponents();componentSelect.button.focus();};return b;}));
  $('componentApply').textContent=active?'应用到'+active.label:'应用到此组件';
  $('componentCompatibility').textContent=componentError||(componentBusy?'正在应用…':!c?'正在读取组件…':!result.ok?result.reason:dirty?active.label+'有未应用修改':'');
  $('componentCompatibility').dataset.tone=componentError||c&&!result.ok?'danger':!c||dirty?'info':'success';$('componentCompatibility').setAttribute('role',componentError?'alert':'status');$('componentCompatibility').hidden=!$('componentCompatibility').textContent;
  $('componentApply').disabled=componentBusy||!componentCatalogUsable||!result.ok||!dirty;$('componentReset').disabled=componentBusy||!groupDirty(active);$('componentRetry').hidden=!componentError;startPaint();
 }
 async function loadComponents(){
  if(componentBusy)return;const token=++componentRequest;try{const value=await api.components();if(!alive||token!==componentRequest)return;if(value?.ok===false)throw Error(value.error||'组件读取失败');const catalog=value.catalog||value;
   if(catalog.error)throw Error(catalog.error);if(!catalog.revision)throw Error('组件信息暂不可用');
   if(!Array.isArray(catalog.components))throw Error('组件信息暂不可用');
   const old=componentCatalog;for(const c of catalog.components){const previous=old?.components?.find(o=>o.id===c.id);if(!componentDrafts.has(c.id)||previous&&!componentDirty(previous))componentDrafts.set(c.id,componentChoice(clone(c.selection)));else componentDrafts.set(c.id,componentChoice(componentDrafts.get(c.id)));}
   componentCatalog=catalog;componentCatalogUsable=true;componentId=groupForComponent(componentId);if(!currentGroup().active)componentId=currentGroup().groups[0]?.id||'';componentError='';renderComponents();
  }catch(e){if(alive&&token===componentRequest){componentCatalogUsable=false;componentError='读取失败：'+e.message+'。请重试，或到版本与更新恢复默认组件';renderComponents();}}
 }
 $('componentReset').onclick=()=>{const {active}=currentGroup();if(active){for(const id of active.members){const c=componentCatalog?.components?.find(x=>x.id===id);if(c)componentDrafts.set(id,componentChoice(clone(c.selection)));}componentError='';renderComponents();}};
 $('componentRetry').onclick=()=>loadComponents();
 $('componentApply').onclick=async()=>{const {active}=currentGroup();const c=componentEntry();if(!active||!c||componentBusy||!componentCatalogUsable||!groupResult(active).ok||!prepareUpdate())return;const primaryDraft=componentChoice(clone(componentDrafts.get(c.id)));componentBusy=true;componentRequest++;componentError='';renderComponents();try{
   const memberSet=new Set(active.members);
   const selection=Object.fromEntries(componentCatalog.components.map(entry=>[entry.id,memberSet.has(entry.id)?adaptChoiceForMember(entry,c,primaryDraft):clone(entry.selection)]));
   const r=await api.applyComponents({selection,revision:componentCatalog.revision});if(r?.ok!==true)throw Error(r?.error||'应用未完成');if(!alive)return;
   for(const id of active.members){const current=componentCatalog.components.find(entry=>entry.id===id);const applied=selection[id];if(current)current.selection=clone(applied);componentDrafts.set(id,clone(applied));}
  }catch(e){if(alive){componentCatalogUsable=false;componentError='应用未完成：'+e.message+'；选择已保留，请重新读取后重试';}}finally{componentBusy=false;if(alive){renderComponents();if(!componentError)void loadComponents();}}
 };
 $('componentImport').onclick=async()=>{if(!await navigate('updates'))return;await updateAction(()=>api.importUpdate());};
 const componentMotion=matchMedia('(prefers-reduced-motion: reduce)');function motionHint(){$('componentMotionHint').textContent=componentMotion.matches?'已遵循系统的减少动画设置':'';$('componentMotionHint').hidden=!componentMotion.matches;}motionHint();componentMotion.addEventListener('change',motionHint);
 let layoutFilesPopover=null,layoutResetPopover=null;
 function hasOpenLayoutPopover(){return !$('layoutFilesPanel').hidden||!$('layoutResetPanel').hidden;}
 function closeLayoutDisclosures(){layoutFilesPopover?.close?.();layoutResetPopover?.close?.();}
 async function navigate(next) {
  if(!names[next])next='overview';
  if(page!==next){
   if(!canLeaveDevice()||!await stopShortcutRecording())return false;
   cancelFaceIntent();
   if(!flush())return false;
  }
  endGesture();closeLayoutDisclosures();LX.closePopups();page=next;componentPreviewLast=null;
  for(const node of document.querySelectorAll('main>.page'))node.hidden=node.id!=='page-'+next;
  for(const button of navButtons){
   if(button.dataset.page===next)button.setAttribute('aria-current','page');
   else button.removeAttribute('aria-current');
  }
  $('windowSubtitle').textContent=names[next];
  setReference();setDeviceActive();host.refreshLayout();
  if(next==='layout')revealSelection();
  if(next==='components')void loadComponents();
  startPaint();
  return true;
 }

 async function finishEditing(){if(!canLeaveDevice())return false;cancelFaceIntent();if(!flush())return false;return navigate('overview');}
 async function prepareMinimize(){
  if(!canLeaveDevice())return false;cancelFaceIntent();if(!flush())return false;
  if(page!=='layout')return true;
  if(!nativeState.referenceSuppressed&&reference!=='hidden'){
   // Editing temporarily reveals the HUD even when its saved setting was off.
   // Commit that visible result before leaving the editor or minimizing it.
   try{const result=await api.setDesktopVisible(true);if(!result?.ok)throw Error(result?.error||'桌面显示设置未保存');}
   catch(error){message('无法完成编辑：'+error.message+'；编辑仍保留，请重试',true);return false;}
  }
  return navigate('overview');
 }
 function canLeaveDevice(){return page!=='devices'||window.InputSetup.canLeave();}
 function requestClose(){if(!canLeaveDevice())return false;void stopShortcutRecording();cancelFaceIntent();if(!flush())return false;suspended=true;setReference();setDeviceActive();if(frame)cancelAnimationFrame(frame);frame=0;return true;}
 async function reconnectHost(){const next=window.opener&&!window.opener.closed?window.opener.OverlayUIHost:null;if(!next)return false;disposeComponentPreview();host=next;host.attachManager(window);hostChanged();setReference();startPaint();await refreshCatalog();return true;}
 window.OverlayManager={prepareUpdate,navigate,hostChanged,frameChanged,buttonsChanged:()=>{if(alive&&!suspended&&!document.hidden)processButtonInput();},reconnectHost,finishEditing,prepareMinimize,requestClose,setReferenceMode,scenePointer,sceneSelection,sceneKey:e=>sceneReady()?handleLayoutKey(e,true):false,ownsLayout:()=>dirty||!!drag||page==='layout'||page==='inputs'};
 for(const el of document.querySelectorAll('[data-icon]'))el.innerHTML=U.icon(el.dataset.icon);$('minimize').innerHTML=U.icon('minus');$('close').innerHTML=U.icon('close');
 $('maximize').innerHTML='<span data-window-icon="maximize">'+U.icon('maximize')+'</span><span data-window-icon="restore">'+U.icon('restore')+'</span>';
 const windowBar=new LX.WindowBar(document.querySelector('.app-title'),{
  labels:{close:'关闭管理窗口'},onCommand:command=>{
   if(command==='minimize')endGesture();
   void api.windowAction(command==='restore'?'maximize':command);
  }
 });
 const origWindowBarUpdate=windowBar.update.bind(windowBar);
 windowBar.update=opts=>{origWindowBarUpdate(opts);$('maximize').removeAttribute('title');};
 $('maximize').removeAttribute('title');
 const connectionActions={'connection-picture':'vrApply','connection-telemetry':'fh6Apply','connection-obs':'copyObs'};
 function highlightConnectionAction(panel){
  for(const [id,action] of Object.entries(connectionActions))$(action).classList.toggle('lx-button--primary',id===panel);
 }
 const connectionTabs=new LX.Tabs($('connectionTabs'),{label:'显示与连接',activation:'automatic',onChange:panel=>{
  LX.closePopups();
  highlightConnectionAction(panel);
 }});
 const toasts=new LX.ToastManager(document.body,{placement:'bottom'});
$('collapseLeft').innerHTML=U.icon('left');$('expandLeft').innerHTML=U.icon('right');$('collapseRight').innerHTML=U.icon('right');$('expandRight').innerHTML=U.icon('left');
 const supportNav=$('supportNav');
 new LX.SupportButton(supportNav,{onClick:()=>navigate('support')});
 supportNav.lastElementChild.classList.add('nav-label');
 for(const button of navButtons){
  button.setAttribute('aria-label',names[button.dataset.page]);
  if(button!==supportNav)button.onclick=()=>navigate(button.dataset.page);
 }
 narrowNav.addEventListener('change',syncNavigationTooltips);
 syncNavigationTooltips();
 for(const button of document.querySelectorAll('[data-go]'))button.onclick=()=>navigate(button.dataset.go);
 $('collapseLeft').onclick=()=>setCollapsed('left',true);$('expandLeft').onclick=()=>setCollapsed('left',false);$('collapseRight').onclick=()=>setCollapsed('right',true);$('expandRight').onclick=()=>setCollapsed('right',false);LX.disclosure($('advancedToggle'),$('advanced'));LX.disclosure($('mappingToggle'),$('mappingContent'));LX.disclosure($('alignmentToggle'),$('alignmentContent'));LX.disclosure($('opacityToggle'),$('opacityContent'));LX.disclosure($('resetToggle'),$('resetContent'));LX.disclosure($('componentDraftSummary'),$('componentDraftList'));
 layoutFilesPopover=new LX.Popover($('layoutFiles'),$('layoutFilesPanel'),{label:'布局文件'});
 layoutResetPopover=new LX.Popover($('layoutResetActions'),$('layoutResetPanel'),{label:'整套布局操作'});
 $('selectAll').onclick=()=>{endGesture();choose(L.definitions.map(d=>d.id));};$('moveAll').onclick=()=>{endGesture();choose(L.definitions.filter(d=>{const c=L.get().controls[d.id];return c.enabled&&!c.locked;}).map(d=>d.id));canvas.focus({preventScroll:true});};
 $('undo').onclick=()=>travel(undo,redo);$('redo').onclick=()=>travel(redo,undo);$('recover').onclick=()=>{if(ids().length)apply(fitGroup(L.get(),ids()));};$('rotateLeft').onclick=()=>transform({rotation:-90});$('rotateRight').onclick=()=>transform({rotation:90});for(const[id,axis]of[['alignLeft','left'],['alignTop','top'],['alignCenter','center']])$(id).onclick=()=>align(axis);for(const[id,dir]of[['back',-1],['front',1],['bottom','bottom'],['top','top']])$(id).onclick=()=>layer(dir);
 $('selectionVisibility').onclick=()=>edit(v=>{const enable=!selected.every(id=>v.controls[id].enabled);for(const id of selected)v.controls[id].enabled=enable;if(selected.includes('dashboard'))v.wheel.dashboardMode=enable?'separate':'auto';});$('selectionLock').onclick=()=>edit(v=>{const locked=!selected.every(id=>v.controls[id].locked);for(const id of selected)v.controls[id].locked=locked;});
 for(const[id,keys]of[['resetPosition',['x','y']],['resetSize',['sx','sy']],['resetRotation',['rotation']],['resetWidth',['sx']],['resetHeight',['sy']]])$(id).onclick=()=>edit((v,active)=>{for(const name of active){const d=L.defaults(name);for(const key of keys)v.controls[name][key]=d[key];}});$('resetSelected').onclick=resetSelected;$('resetOpacity').onclick=()=>edit((v,active)=>active.forEach(id=>Object.assign(v.controls[id],{opacity:1,textOpacity:1,imageOpacity:1})));
 $('importLayout').onclick=()=>{endGesture();layoutFilesPopover.close();$('layoutFile').click();};$('exportLayout').onclick=()=>{endGesture();layoutFilesPopover.close();const a=document.createElement('a'),url=URL.createObjectURL(new Blob([JSON.stringify(L.get(),null,2)+'\n'],{type:'application/json'}));a.href=url;a.download='racing-overlay-layout.json';a.click();setTimeout(()=>URL.revokeObjectURL(url),1000);};$('resetAllLayout').onclick=()=>{endGesture();layoutResetPopover.close();resetAll();};
 $('layoutFile').onchange=async()=>{try{const file=$('layoutFile').files[0];if(!file)return;if(file.size>1024*1024)throw Error('布局文件超过1MiB');const value=JSON.parse(await file.text());if(!value.controls||typeof value.controls!=='object'||!Object.keys(value.controls).some(id=>L.byId.has(id)))throw Error('文件中没有可识别组件');apply({...L.clean(value),stage:L.stage()});}catch(e){message('导入失败：'+e.message,true);}finally{$('layoutFile').value='';}};
 const gridSwitch=new LX.Switch($('grid'),{onChange:checked=>{
  $('stage').classList.toggle('grid',checked);host.selectionChanged?.();
 }});
 const snapSwitch=new LX.Switch($('snap'),{onChange:()=>host.selectionChanged?.()});
 // An explicit re-selection resumes a reference mode that the native window temporarily suppressed.
 for(const button of $('referenceModes').querySelectorAll('[data-segment]')){
  button.addEventListener('click',()=>{
   if(button.dataset.segment===reference)setReferenceMode(reference);
  });
 }
 const referenceModes=new LX.Segments($('referenceModes'),{
  label:'桌面参考',value:reference,onChange:setReferenceMode
 });
 $('returnToPreview').onclick=()=>setReferenceMode('ghost');$('propertiesFace').onclick=()=>navigate('inputs');$('propertiesComponent').onclick=()=>{componentId=groupForComponent(selected[0]);resetComponentPreview();void navigate('components');};$('finish').onclick=finishEditing;$('retrySave').onclick=()=>data.loaded?flush():host.reloadLayout();
 $('cancelMapping').onclick=()=>{clearMapLearning();wheelMessage('已取消录入，原映射保留');};$('resetButtonMaps').onclick=()=>edit(v=>{delete v.wheel.buttonMaps[v.wheel.faceId];});
 let visibilityBusy=false;
 async function toggleVisible(visible=!nativeState.visible){
  if(visibilityBusy)return;
  visibilityBusy=true;
  const feedback=page==='overview'?$('visibilityFeedback'):$('displayFeedback');
  feedback.hidden=true;
  for(const id of ['toggleVisible','connectionVisible'])$(id).disabled=true;
  try{
   const result=await api.setDesktopVisible(visible);
   if(!alive)return;
   if(!result?.ok)throw Error(result?.error||'显隐切换未完成');
   setNativeState(result);
  }catch(error){
   if(alive){
    desktopSwitch.setChecked(nativeState.visible);
    feedback.textContent='未能切换桌面 HUD：'+error.message;
    feedback.dataset.tone='danger';
    feedback.setAttribute('role','alert');
    feedback.hidden=false;
   }
  }finally{
   visibilityBusy=false;
   if(alive)for(const id of ['toggleVisible','connectionVisible'])$(id).disabled=false;
  }
 }
 const desktopSwitch=new LX.Switch($('connectionVisible'),{onChange:toggleVisible});
 $('toggleVisible').onclick=()=>toggleVisible();
 $('copyObs').onclick=async()=>{
  try{
   await navigator.clipboard.writeText($('obsAddress').value);
   toasts.show('已复制地址',{tone:'success'});
  }catch{
   $('obsAddress').select();
   toasts.show('无法自动复制，请手动复制地址。',{tone:'warning'});
  }
 };
 new LX.SupportDevelopment($('supportDevelopment'),{codes:{
  alipay:{src:'assets/support/alipay-code.png',marks:'assets/support/alipay-marks.png'},
  wechat:{src:'assets/support/wechat-code.png',marks:'assets/support/wechat-marks.png'}
 }});
 function syncThemeButton(){
  const theme=document.documentElement.dataset.theme==='light'?'light':'dark';
  $('theme').textContent=theme==='dark'?'切换浅色':'切换深色';
 }
 $('theme').onclick=()=>{
  const theme=document.documentElement.dataset.theme==='dark'?'light':'dark';
  document.documentElement.dataset.theme=theme;
  syncThemeButton();
  try{localStorage.setItem('sro-ui-theme',theme);}catch{}
  startPaint();
 };
 try{if(localStorage.getItem('sro-ui-theme')==='light')document.documentElement.dataset.theme='light';}catch{}
 syncThemeButton();
 function handleLayoutKey(e,scene=false){if(e.defaultPrevented||page!=='layout')return false;const target=e.target,editingField=target?.matches?.('input,select,textarea,[role=combobox]');if(editingField)return false;const stop=()=>{e.preventDefault?.();e.stopPropagation?.();};if(e.key==='Escape'){if(hasOpenLayoutPopover()){closeLayoutDisclosures();stop();return true;}if(drag){endDrag({pointerId:drag.pointerId},true);stop();return true;}if(reference==='normal'){setReferenceMode('ghost');stop();return true;}if(!scene&&innerWidth<1200&&!$('propertiesPane').classList.contains('collapsed')){setCollapsed('right',true);stop();return true;}choose([]);stop();return true;}const mod=e.ctrlKey||e.metaKey;if(mod&&e.key.toLowerCase()==='a'){stop();endGesture();choose(L.definitions.map(d=>d.id));return true;}if(mod&&e.key.toLowerCase()==='z'){stop();(e.shiftKey?$('redo'):$('undo')).click();return true;}if(mod&&e.key.toLowerCase()==='y'){stop();$('redo').click();return true;}if(['ArrowLeft','ArrowRight','ArrowUp','ArrowDown'].includes(e.key)&&!hasOpenLayoutPopover()){stop();endGesture();const step=(e.shiftKey?10:1)/L.stage().scale;transform({dx:e.key==='ArrowLeft'?-step:e.key==='ArrowRight'?step:0,dy:e.key==='ArrowUp'?-step:e.key==='ArrowDown'?step:0});return true;}return false;}
 addEventListener('keydown',e=>handleLayoutKey(e));
 api.onManagerState(setNativeState);api.onSuspended(value=>{suspended=value;syncSupportMotion();setDeviceActive();if(value){void stopShortcutRecording();componentPreviewLast=null;if(drag)endDrag({pointerId:drag.pointerId},true);endGesture();setReference();if(frame)cancelAnimationFrame(frame);frame=0;}else{setReference();startPaint();revealSelection();}});document.addEventListener('visibilitychange',()=>{syncSupportMotion();setDeviceActive();if(document.hidden){componentPreviewLast=null;if(reference!=='normal')endGesture();void stopShortcutRecording();if(frame)cancelAnimationFrame(frame);frame=0;}else{startPaint();if(selectionNeedsReveal)revealSelection();}});addEventListener('beforeunload',e=>{if(!canLeaveDevice()){e.preventDefault();e.returnValue=false;return;}cancelFaceIntent();if(!flush()){e.preventDefault();e.returnValue=false;}});
 let previousWidth=innerWidth;addEventListener('resize',()=>{if(!document.body.classList.contains('direct-edit-mode')&&innerWidth<1200&&previousWidth>=1200)setCollapsed('right',true,false);if(!document.body.classList.contains('direct-edit-mode')&&innerWidth<1000&&previousWidth>=1000)setCollapsed('left',true,false);previousWidth=innerWidth;startPaint();});
 syncSupportMotion();initModules();slider('opacity','整体透明度','mainOpacity');slider('textOpacity','文字透明度','advancedOpacity');slider('imageOpacity','图形透明度','advancedOpacity');setupFields();sync();for(const trigger of document.querySelectorAll('[data-tooltip]'))mountTooltip(trigger,trigger.dataset.tooltip);loadStatus();void loadShortcuts();if(innerWidth<1200)setCollapsed('right',true,false);if(innerWidth<1000)setCollapsed('left',true,false);api.getManagerState().then(r=>{if(alive&&r?.ok)setNativeState(r);});refreshCatalog();const statusTimer=setInterval(()=>{if(alive&&!suspended&&!document.hidden)updateStatus();},80);updateStatus();navigate(new URLSearchParams(location.search).get('page')||'overview');startPaint();
 const resizeObserver=typeof ResizeObserver==='function'?new ResizeObserver(startPaint):null;for(const id of ['preview','overviewCanvas','faceCanvas','componentCanvas','componentDraftCanvas'])resizeObserver?.observe($(id));
 addEventListener('blur',()=>{void stopShortcutRecording();});
 addEventListener('pagehide',event=>{if(event.persisted)return;alive=false;narrowNav.removeEventListener('change',syncNavigationTooltips);void stopShortcutRecording();disposeComponentPreview();componentRequest++;componentMotion.removeEventListener('change',motionHint);clearTimeout(referenceTimer);faceRequest++;catalogRequest++;clearTimeout(saveTimer);clearInterval(statusTimer);if(frame)cancelAnimationFrame(frame);if(selectionRevealFrame)cancelAnimationFrame(selectionRevealFrame);resizeObserver?.disconnect();setDeviceActive();});
})();
