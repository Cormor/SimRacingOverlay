'use strict';
const {app,BrowserWindow,screen,ipcMain,globalShortcut,Tray,Menu,nativeImage,net,dialog,shell}=require('electron');
const fs=require('node:fs'),path=require('node:path');
const {spawn}=require('node:child_process');
const {performance}=require('node:perf_hooks');
const {setTimeout:delay}=require('node:timers/promises');
const {createDisplayController}=require('./desktop-display');
const {watchFiles}=require('./desktop-files');
const {createHudLayer}=require('./desktop-hud-layer');
const {createVr,normalizeVr,validVrPlacement}=require('./desktop-vr');
const {profileDirectory}=require('./desktop-config.cjs');
const root=__dirname,dataRoot=profileDirectory();
const config=path.join(dataRoot,'runtime','desktop.json'),statusFile=path.join(root,'runtime','desktop-status.json');
const appName='SimRacingOverlay',appIcon=path.join(root,'assets','app.ico');
app.setPath('userData',path.join(dataRoot,'runtime','desktop-profile'));app.setName(appName);
if(process.platform==='win32')app.setAppUserModelId(appName);
const port=(()=>{try{return JSON.parse(fs.readFileSync(path.join(dataRoot,'settings.json'),'utf8').replace(/^\uFEFF/,'')).httpPort||18764;}catch{return 18764;}})();
const baseUrl='http://127.0.0.1:'+port+'/',managerUrl=baseUrl+'manager.html';
const {createStore,createElectronRequest}=require('./wheel-store');
const {createDesktopTray}=require('./desktop-tray');
const {createUpdateService}=require('./desktop-updates');
const {createService:createComponentService}=require('./component-host');
const wheelCatalog=JSON.parse(fs.readFileSync(path.join(root,'assets','wheel-catalog.json'),'utf8'));
const wheelStore=createStore({request:createElectronRequest(net),root:dataRoot,catalog:wheelCatalog,validate:require('./wheel-profile').validate});
if(!app.requestSingleInstanceLock())app.quit();else{
 let updateService,componentService,updateStartup,updateTimer,moduleOperation=false;
 let lastVrDemand;
 let vrSaving=false;
 const vr=createVr(root,()=>{publishVr();publish();persistStatus();});
 let win,manager,tray,trayController,timer,displays,hudLayer,loadedRevision=null,closingManager=false,closeBusy=false,managerDisplayId=null;
 let revision=Date.now(),lastScene='',lastBounds='',lastPage=null,lastPresentation=null,lastStatus='',quitting=false;
 let reloadTimer=null,reloadAttempts=0,navigation=0,hudUrl=null,configRetry=null,quitAfterManager=false,closingReference=null;
 const unwatch=[];
 const controlSession=require('node:crypto').randomBytes(16).toString('hex');
 const controlFile=path.join(root,'runtime','desktop-control.json'),controlResult=path.join(root,'runtime','desktop-control-result.json');
 let seenControl=null,shutdownRequest=null,shutdownTimer=null,lastOpenRequest=null;
 let observedLayout=null,obsStage=null,obsRevision=0,obsStateText=null,obsStateRetry=null;
 const obsStateFile=path.join(root,'runtime','obs-state.json'),pendingPackIds=new Set();
 let fh6Handoff=null,fh6HandoffId=0;
 let desktopSettings={visible:false,width:600,x:-1,y:-1,monitor:0,page:1};
 const fh6Capture=require('./fh6-capture').create({root,save:fh6=>storeSettings({...desktopSettings,fh6Capture:fh6}),
  publish:value=>{
   if(manager&&!manager.isDestroyed())manager.webContents.send('fh6-capture-state',value);
   const handoff=fh6Handoff;
   if(handoff?.mode==='capture')queueMicrotask(()=>{
    if(fh6Handoff!==handoff||fh6Capture.state().phase!==value.phase)return;
    if(['waiting','capturing'].includes(value.phase))finishFh6Handoff(handoff);
    else if(['denied','error'].includes(value.phase))finishFh6Handoff(handoff,value.error||'旁路采集未就绪。');
   });
  }});

 let reference={active:false,paused:false,mode:'ghost'},referenceSuppressed=false,hudNavigating=true;
 const shortcuts={
  layout:{field:'layoutShortcut',label:'编辑布局',defaultKey:'Control+Alt+M',action:layoutShortcutAction},
  visibility:{field:'visibilityShortcut',label:'显示 / 隐藏桌面 HUD',defaultKey:'Control+Alt+V',action:toggleOverlayVisibility},
  resetGPeak:{field:'resetGPeakShortcut',label:'重置本段 G 峰值',defaultKey:'Control+Alt+G',action:resetGPeak}
 };
 const shortcutBindings=Object.values(shortcuts);
 let shortcutReady=false,shortcutRecording=false;
 let sceneInputCaptured=false,referenceInteracting=false,quitProcess=null,allowHudClose=false,closingHudLayer=false;
 let directEditor={active:false,compact:false,fullScreen:false,toolbarRect:null},directSaved=null,directRegions=[],directLayoutKey='';
 let lastHudShape='',restoreManagerMaximized=false;
 let referenceGestureActive=false,sceneDragging=false,minimizingManager=null;
 let applying=false,applyAgain=false,directChanging=false,lastManagerState='',lastHostState='',lastReferenceState='';
 let persistTimer=null,lastPersistAt=-Infinity,pendingStatusText=null;
 const sceneDiagnostics={epoch:controlSession,counts:{},events:[]};let lastMouseMoveRecord=-Infinity;
 function recordSceneInput(type,detail={}){
  sceneDiagnostics.counts[type]=(sceneDiagnostics.counts[type]||0)+1;
  const now=performance.now();if(type==='mouseMove'&&now-lastMouseMoveRecord<50)return;
  if(type==='mouseMove')lastMouseMoveRecord=now;
  sceneDiagnostics.events.push({wallTime:Date.now(),t:Math.round(now*1000)/1000,type,...detail});
  if(sceneDiagnostics.events.length>64)sceneDiagnostics.events.shift();
 }

 function normalizeShortcut(value){
  if(value===null)return null;
  if(typeof value!=='string'||value.length>100)throw Error('请输入有效的组合键');
  const parts=value.split('+').map(part=>part.trim());
  if(parts.length<2||parts.some(part=>!part))throw Error('组合键需要修饰键和一个按键');
  const aliases={control:'Control',ctrl:'Control',commandorcontrol:'Control',cmdorctrl:'Control',alt:'Alt',option:'Alt',shift:'Shift',super:'Super',meta:'Super',command:'Super',cmd:'Super'};
  const modifiers=new Set();let key=null;
  const named={space:'Space',tab:'Tab',escape:'Escape',esc:'Escape',enter:'Enter',return:'Enter',backspace:'Backspace',delete:'Delete',insert:'Insert',home:'Home',end:'End',pageup:'PageUp',pagedown:'PageDown',up:'Up',down:'Down',left:'Left',right:'Right',plus:'Plus',minus:'-',equal:'=',comma:',',period:'.',slash:'/',semicolon:';',quote:"'",backslash:'\\',bracketleft:'[',bracketright:']','-':'-','=':'=',',':',','.':'.','/':'/',';':';',"'":"'",'\\':'\\','[':'[',']':']'};
  for(const part of parts){const lower=part.toLowerCase(),modifier=Object.hasOwn(aliases,lower)?aliases[lower]:null;
   if(modifier){if(modifiers.has(modifier))throw Error('修饰键不能重复');modifiers.add(modifier);continue;}
   if(key)throw Error('组合键只能包含一个普通按键');
   key=/^[a-z0-9]$/i.test(part)?part.toUpperCase():/^f(?:[1-9]|1[0-9]|2[0-4])$/i.test(part)?part.toUpperCase():Object.hasOwn(named,lower)?named[lower]:null;
   if(!key)throw Error('不支持这个按键，请使用字母、数字、F1–F24或常用控制键');
  }
  if(!key||!modifiers.size)throw Error('组合键需要修饰键和一个按键');
  return ['Control','Alt','Shift','Super'].filter(part=>modifiers.has(part)).concat(key).join('+');
 }
 function configuredShortcut(value,binding){
  return Object.hasOwn(value,binding.field)?normalizeShortcut(value[binding.field]):binding.defaultKey;
 }
 function shortcutState(binding=shortcuts.layout){
  const accelerator=binding.accelerator===undefined?binding.defaultKey:binding.accelerator;
  return {ok:binding.registered===true,accelerator,disabled:accelerator===null,error:binding.error||null};
 }
 function shortcutsState(){return {ok:true,shortcuts:Object.fromEntries(Object.entries(shortcuts).map(([id,binding])=>[id,shortcutState(binding)])),recording:shortcutRecording};}
 function legacyShortcutState(){return {...shortcutState(),recording:shortcutRecording};}
 function shortcutLabel(binding=shortcuts.layout){return binding.accelerator?.replace(/Control/g,'Ctrl')||'';}
 function editShortcutTooltip(){
  const state=shortcutState();
  return state.disabled?'':state.ok?shortcutLabel()+' 编辑':'编辑快捷键未注册';
 }
 function shortcutKey(accelerator){
  // Electron expands Plus to the shifted '=' key.
  if(!accelerator?.endsWith('+Plus'))return accelerator;
  return normalizeShortcut(accelerator.split('+').filter(part=>part!=='Shift'&&part!=='Plus').concat('Shift','=').join('+'));
 }
 function layoutShortcutAction(){if(manager&&!manager.isDestroyed()&&reference.active&&!manager.isMinimized())manager.webContents.executeJavaScript('window.OverlayManager?.finishEditing()').catch(reportError);else void openManager('layout');}
 function registerNativeShortcut(binding,accelerator){
  try{
   return globalShortcut.register(accelerator,()=>{
    if(!quitting&&!closeBusy&&!closingManager&&!shortcutRecording&&shortcutKey(binding.accelerator)===shortcutKey(accelerator))binding.action();
   });
  }catch{return false;}
 }
 const shortcutUnavailable='该组合键已被占用或系统不允许注册，请换一个组合键';
 const shortcutConflict=binding=>'该组合键已用于「'+binding.label+'」，请换一个组合键';
 function shortcutUnsupported(accelerator){
  // Chromium's Windows global listener omits MOD_WIN when registering a key.
  return process.platform==='win32'&&accelerator.split('+').includes('Super')?'全局快捷键不支持 Windows 键，请使用 Ctrl、Alt 或 Shift':null;
 }
 function restoreShortcuts(resumingRecording=false){
  const assigned=new Map();
  for(const binding of shortcutBindings){
   if(binding.accelerator===null){binding.registered=false;binding.error=null;continue;}
   if(resumingRecording&&!binding.registered)continue;
   const unsupported=shortcutUnsupported(binding.accelerator);
   if(unsupported){binding.error=unsupported;continue;}
   const key=shortcutKey(binding.accelerator),conflict=assigned.get(key);
   if(conflict){binding.error=shortcutConflict(conflict);continue;}
   assigned.set(key,binding);
   if(resumingRecording||!binding.registered)binding.registered=registerNativeShortcut(binding,binding.accelerator);
   binding.error=binding.registered?null:shortcutUnavailable;
  }
 }
 function replaceShortcuts(changes,save){
  const registered=[];
  try{
   for(const [binding,accelerator] of changes){
    if(accelerator===null)continue;
    const unsupported=shortcutUnsupported(accelerator);
    if(unsupported)throw Error(unsupported);
    const key=shortcutKey(accelerator);
    if(binding.registered&&shortcutKey(binding.accelerator)===key)continue;
    const conflict=shortcutBindings.find(other=>other!==binding&&shortcutKey(other.accelerator)===key);
    const pending=registered.find(([,pendingKey])=>shortcutKey(pendingKey)===key);
    if(conflict||pending)throw Error(shortcutConflict(conflict||pending[0]));
    if(!registerNativeShortcut(binding,accelerator))throw Error(shortcutUnavailable);
    registered.push([binding,accelerator]);
   }
   save?.();
  }catch(error){
   for(const [,accelerator] of registered)globalShortcut.unregister(accelerator);
   throw error;
  }
  for(const [binding,accelerator] of changes){
   const previous=binding.accelerator;
   if(!shortcutRecording&&binding.registered&&shortcutKey(previous)!==shortcutKey(accelerator))globalShortcut.unregister(previous);
   binding.accelerator=accelerator;binding.registered=accelerator!==null;binding.error=null;
  }
  // Unbinding must not register another action as a side effect.
  if(changes.every(([,accelerator])=>accelerator!==null))restoreShortcuts();
 }
 function setShortcut(id,value){
  const binding=typeof id==='string'&&Object.hasOwn(shortcuts,id)?shortcuts[id]:null;
  if(!binding)return {ok:false,error:'未知快捷键操作'};
  try{
   const accelerator=normalizeShortcut(value);
   if(accelerator!==null&&shortcutRecording)setShortcutRecording(false);
   replaceShortcuts([[binding,accelerator]],()=>{
    try{storeSettings({...settings(),[binding.field]:accelerator});}
    catch(error){throw Error('快捷键保存失败：'+error.message);}
   });
   refreshTrayMenu();publish();persistStatus();
   return {...shortcutState(binding),ok:true};
  }catch(error){return {...shortcutState(binding),ok:false,error:error.message};}
 }
 function setShortcutRecording(active){
  if(active===shortcutRecording)return shortcutsState();
  if(active){
   if(!manager||manager.isDestroyed()||!manager.isFocused()||manager.isMinimized()||closeBusy||closingManager||quitting)return {...shortcutsState(),ok:false,error:'管理窗口当前无法录入快捷键'};
   shortcutRecording=true;
   for(const binding of shortcutBindings)if(binding.registered)globalShortcut.unregister(binding.accelerator);
  }else{
   shortcutRecording=false;
   restoreShortcuts(true);
  }
  refreshTrayMenu();publish();persistStatus();return shortcutsState();
 }
 function requestOverlayQuit(){
  if(quitting||closeBusy||closingManager||quitProcess)return;
  // The shared stop entry point requests this desktop's normal save-and-close,
  // then pauses its own launcher and stops only this installation's services.
  // Never await it here: the stop script waits for Electron to exit.
  try{
   // DETACHED_PROCESS makes Windows PowerShell exit 0 without running -File;
   // sharing Electron's console instead kills the stop script when we exit.
   // A short launcher creates a separate hidden console for the complete stop.
   const ps=path.join(process.env.SystemRoot,'System32','WindowsPowerShell','v1.0','powershell.exe');
   const quote=value=>"'"+value.replace(/'/g,"''")+"'";
   const args='-NoLogo -NoProfile -NonInteractive -ExecutionPolicy Bypass -File "'+path.join(root,'Stop-Overlay.ps1')+'"';
   const command='Start-Process -FilePath '+quote(ps)+' -WindowStyle Hidden -ArgumentList '+quote(args);
   const child=spawn(ps,['-NoLogo','-NoProfile','-NonInteractive','-ExecutionPolicy','Bypass','-Command',command],{cwd:root,windowsHide:true,stdio:'ignore'});
   quitProcess=child;
   child.once('error',error=>{if(quitProcess===child)quitProcess=null;reportError(error);});
   child.once('exit',code=>{if(quitProcess===child)quitProcess=null;if(code!==0&&!quitting)reportError(Error('退出叠加程序未完成（'+code+'）；当前编辑和运行状态已保留，可重试。'));});
   child.unref();
  }catch(error){quitProcess=null;reportError(error);}
 }
 function refreshTrayMenu(){
  if(!tray||tray.isDestroyed())return;
  trayController?.setTooltipSuffix(editShortcutTooltip());
  const update=updateService?.snapshot();
  tray.setContextMenu(Menu.buildFromTemplate([
   {label:'打开管理窗口',click:()=>openManager('overview')},
   {label:shortcuts.layout.label+(shortcutState().ok?' ('+shortcutLabel()+')':''),click:()=>openManager('layout')},
   {label:'方向盘',click:()=>openManager('inputs')},
   {label:'设备输入',click:()=>openManager('devices')},
   {label:'版本与更新'+((update?.verified&&update.available)?' · 有可用更新':''),click:()=>openManager('updates')},
   {label:shortcuts.visibility.label+(shortcutState(shortcuts.visibility).ok?' ('+shortcutLabel(shortcuts.visibility)+')':''),click:toggleOverlayVisibility},
   {label:shortcuts.resetGPeak.label+(shortcutState(shortcuts.resetGPeak).ok?' ('+shortcutLabel(shortcuts.resetGPeak)+')':''),click:resetGPeak},
   {type:'separator'},
   {label:'退出叠加程序',click:requestOverlayQuit}
  ]));
 }
 function toggleOverlayVisibility(){
  if(quitting||closeBusy||closingManager)return;
  try{storeSettings({...settings(),visible:!hudPresentation().visible});}
  catch(error){reportError(error);return;}
  // A manual toggle takes precedence over the temporary reference until
  // the user selects a reference mode again or leaves layout editing.
  referenceSuppressed=reference.active&&!reference.paused;
  apply();
 }
 function resetGPeak(){if(win&&!win.isDestroyed()&&!hudNavigating)win.webContents.executeJavaScript('window.OverlayUIHost?.resetGPeak()').catch(reportError);}
 function directRequested(){return !quitting&&!hudNavigating&&!closingManager&&!!manager&&!manager.isDestroyed()&&!manager.isMinimized()&&reference.active&&!reference.paused&&!referenceSuppressed&&reference.mode==='normal';}
 function sceneInteractive(){return directRequested()&&!closeBusy;}
 function managerBounds(){
  if(!win||win.isDestroyed()||!manager||manager.isDestroyed()||!manager.isVisible()||manager.isMinimized())return null;
  const bounds=manager.getBounds(),host=win.getContentBounds();return {x:bounds.x-host.x,y:bounds.y-host.y,width:bounds.width,height:bounds.height};
 }
 function cleanSceneRegions(value){
  if(!Array.isArray(value)||value.length>64)throw Error('现场布局区域必须为不超过64项的数组');
  return value.map(row=>{
   const x=row?.x,y=row?.y,width=row?.width??row?.w,height=row?.height??row?.h;
   if(![x,y,width,height].every(Number.isFinite)||Math.abs(x)>1000000||Math.abs(y)>1000000||width<0||height<0||width>1000000||height>1000000)throw Error('现场布局区域无效');
   return {x,y,width,height};
  }).filter(row=>row.width>0&&row.height>0);
 }
 function findDirectSpace(width,height,preferred=null){
  const host=win.getContentBounds(),work=selectedDisplay().workArea;
  const area={left:Math.max(0,work.x-host.x)+12,top:Math.max(0,work.y-host.y)+12,right:Math.min(host.width,work.x+work.width-host.x)-12,bottom:Math.min(host.height,work.y+work.height-host.y)-12};
  if(width>area.right-area.left||height>area.bottom-area.top)return null;
  const obstacles=directRegions.map(r=>({left:r.x-12,right:r.x+r.width+12,top:r.y-12,bottom:r.y+r.height+12}));
  const clear=r=>r.x>=area.left&&r.y>=area.top&&r.x+width<=area.right&&r.y+height<=area.bottom&&!obstacles.some(o=>r.x<o.right&&r.x+width>o.left&&r.y<o.bottom&&r.y+height>o.top);
  if(preferred&&preferred.width===width&&preferred.height>=height&&clear(preferred))return {x:preferred.x,y:preferred.y,width,height};
  const xs=[...new Set([area.left,area.right-width,...obstacles.map(o=>o.right)].map(Math.ceil))].filter(x=>x>=area.left&&x+width<=area.right);
  let best=null,score=Infinity;
  for(const x of xs){
   const intervals=obstacles.filter(o=>x<o.right&&x+width>o.left).sort((a,b)=>a.top-b.top);let y=area.top;
   for(const o of [...intervals,{top:area.bottom,bottom:area.bottom}]){
    if(y+height<=Math.min(o.top,area.bottom)){
     const rect={x:Math.ceil(x),y:Math.ceil(y),width,height};
     const distance=Math.abs(area.right-width-rect.x)+Math.abs(area.top-rect.y);
     if(clear(rect)&&distance<score){best=rect;score=distance;}
     break;
    }
    y=Math.max(y,o.bottom);if(y+height>area.bottom)break;
   }
  }
  return best;
 }
 function expandDirectHeight(rect){
  if(!rect)return null;
  const host=win.getContentBounds(),work=selectedDisplay().workArea;
  const bottomLimit=Math.min(host.height,work.y+work.height-host.y)-12;
  let bottom=rect.y+Math.max(rect.height,Math.min(directSaved.normalBounds.height,960,bottomLimit-rect.y));
  // Keep the same safe top-left anchor and width. Only the empty vertical
  // corridor below the minimum rectangle can add module-list height.
  for(const region of directRegions){
   const left=region.x-12,right=region.x+region.width+12,top=region.y-12;
   if(rect.x<right&&rect.x+rect.width>left&&top>=rect.y+rect.height)bottom=Math.min(bottom,top);
  }
  return {...rect,height:Math.max(rect.height,Math.floor(bottom-rect.y))};
 }
 function commitHudShape(){
  if(!win||win.isDestroyed()||quitting)return;
  const direct=directRequested(),panel=direct&&manager.isVisible()?manager.getBounds():null;
  let shape=[],scale=1;
  if(panel){
   // The HUD stays above the taskbar. The native hole leaves the normal
   // editor panel visible and clickable without raising or focusing it.
   const host=win.getBounds(),display=selectedDisplay(),work=display.workArea;
   scale=display.scaleFactor;
   const left=Math.max(0,Math.max(panel.x,work.x)-host.x);
   const top=Math.max(0,Math.max(panel.y,work.y)-host.y);
   const right=Math.min(host.width,Math.min(panel.x+panel.width,work.x+work.width)-host.x);
   const bottom=Math.min(host.height,Math.min(panel.y+panel.height,work.y+work.height)-host.y);
   if(left<right&&top<bottom){
    shape=[
     {x:0,y:0,width:host.width,height:top},
     {x:0,y:bottom,width:host.width,height:host.height-bottom},
     {x:0,y:top,width:left,height:bottom-top},
     {x:right,y:top,width:host.width-right,height:bottom-top}
    ].filter(rect=>rect.width>0&&rect.height>0);
    // An empty list means "restore the full window" in Electron.
    if(!shape.length)shape=[{x:0,y:0,width:0,height:0}];
   }
  }
  const key=JSON.stringify([shape,shape.length?scale:1]);
  if(key!==lastHudShape){win.setShape(shape);lastHudShape=key;}
 }
 function restoreDirectEditor(){
  // Preserve the normal-window snapshot until Windows restores its geometry.
  if(manager&&!manager.isDestroyed()&&manager.isMinimized()){if(!reference.active)directEditor={active:false,compact:false,fullScreen:false,toolbarRect:null};return;}
  if(!directSaved){directEditor={active:false,compact:false,fullScreen:false,toolbarRect:null};return;}
  const saved=directSaved;directSaved=null;directLayoutKey='';
  directEditor={active:false,compact:false,fullScreen:false,toolbarRect:null};sceneDragging=false;
  if(!manager||manager.isDestroyed())return;
  directChanging=true;
  try{
   manager.setResizable(saved.resizable);manager.setMaximizable(saved.maximizable);
   manager.setMinimumSize(...saved.minimumSize);manager.setBounds(saved.normalBounds);
   if(saved.maximized){
    // Maximizing a hidden normal window can activate it on Windows.
    // A visibility shortcut restores the panel without taking focus.
    if(referenceSuppressed&&!manager.isFocused())restoreManagerMaximized=true;
    else manager.maximize();
   }
   if(saved.visible&&!closingManager&&!quitting&&!manager.isMinimized())manager.showInactive();
   commitHudShape();
  }finally{directChanging=false;}
 }
 function reconcileDirectEditor(){
  if(directChanging)return;
  if(!directRequested()){restoreDirectEditor();return;}
  const entering=!directSaved,managerWasFocused=manager.isFocused();
  if(!directSaved){
   directSaved={bounds:manager.getBounds(),normalBounds:manager.getNormalBounds(),minimumSize:manager.getMinimumSize(),maximized:manager.isMaximized()||restoreManagerMaximized,resizable:manager.isResizable(),maximizable:manager.isMaximizable(),visible:manager.isVisible()};
   restoreManagerMaximized=false;
   directEditor={active:true,compact:false,fullScreen:true,toolbarRect:null};directChanging=true;
   try{if(manager.isMaximized())manager.unmaximize();manager.setMinimumSize(600,480);manager.setResizable(false);manager.setMaximizable(false);}finally{directChanging=false;}
  }
  // Pointer-down alone does not hide or reposition the panel. The real HUD
  // drag owns the hide; its mouse-up carries final regions in the same IPC.
  if(sceneDragging){if(manager.isVisible()){directChanging=true;try{manager.hide();}finally{directChanging=false;}}return;}
  if(referenceGestureActive)return;
  const host=win.getContentBounds(),key=JSON.stringify([host,selectedDisplay().workArea,directRegions]);
  if(key===directLayoutKey)return;directLayoutKey=key;
  const previous=manager.getBounds(),old={x:previous.x-host.x,y:previous.y-host.y,width:previous.width,height:previous.height};
  const compact=expandDirectHeight(findDirectSpace(620,500,old)||findDirectSpace(600,480,old));
  const enterFullScreen=!compact&&(entering||!directEditor.fullScreen);
  directEditor={active:true,compact:!!compact,fullScreen:!compact,toolbarRect:compact?null:findDirectSpace(220,44)};
  directChanging=true;
  try{
   if(compact){manager.setBounds({x:host.x+compact.x,y:host.y+compact.y,width:compact.width,height:compact.height});if(!manager.isVisible())manager.showInactive();}
   else{
    if(manager.isVisible())manager.hide();
    // This is an explicit hand-off from the focused editor, not a hover or a
    // temporary drag hide. Escape must work even before the first HUD click.
    if(enterFullScreen&&managerWasFocused){referenceInteracting=true;setSceneFocusable(true);if(!win.isFocused())win.focus();recordSceneInput('fallbackFocus',{focused:win.isFocused()});}
   }
   commitHudShape();
  }finally{directChanging=false;}
 }
 function setSceneFocusable(value){
  if(!win||win.isDestroyed()||win.isFocusable()===value)return;
  win.setFocusable(value);
  // Electron's Windows setFocusable also changes skipTaskbar. The HUD keeps
  // its overlay identity even while explicit editing makes it activatable.
  win.setSkipTaskbar(true);
 }
 function endReferenceInteraction(){
  const active=referenceInteracting;referenceInteracting=false;
  if(active&&win&&!win.isDestroyed()&&win.isFocused())win.blur();
  // Losing keyboard ownership does not revoke the next click's ability to
  // activate a normal editor. Only leaving that mode makes the HUD passive.
  setSceneFocusable(sceneInteractive());
 }
 function setSceneInputCapture(_value,reason='现场编辑已暂停'){
  // Native input belongs to the mode. Renderer hover messages cannot turn it
  // off between the first mouse move and the first actual button press.
  const capture=sceneInteractive();
  if(!win||win.isDestroyed())return false;
  const changed=sceneInputCaptured!==capture,cancelled=!capture&&referenceInteracting;
  if(changed){sceneInputCaptured=capture;win.setIgnoreMouseEvents(!capture,{forward:false});recordSceneInput('capture',{captured:capture,mode:reference.mode,reason});}
  if(capture)setSceneFocusable(true);else endReferenceInteraction();
  if(cancelled)win.webContents.send('scene-input-cancelled',{reason});
  if(changed&&!applying){publish();persistStatus();}
  return capture;
 }
 function updateSceneInput(){setSceneInputCapture(sceneInteractive());}
 function setSceneDragging(value,regions){
  if(value&&!sceneInteractive())return {ok:false,error:'现场编辑当前不可用'};
  let next=directRegions;
  try{if(regions!==undefined)next=cleanSceneRegions(regions);}catch(error){return {ok:false,error:error.message};}
  const changed=sceneDragging!==value||JSON.stringify(next)!==JSON.stringify(directRegions);
  directRegions=next;sceneDragging=value;
  if(!value){referenceGestureActive=false;directLayoutKey='';}
  if(changed||!value){recordSceneInput('dragging',{active:value,regionCount:directRegions.length});apply();}
  return {ok:true,directEditor:{...directEditor}};
 }

 function reportError(error) {
  if(quitting)return;
  try {fs.writeFileSync(path.join(root,'runtime','desktop-error.txt'),String(error?.stack||error));} catch {}
 }
 function finishShutdownRequest(state,error=null){
  if(!shutdownRequest)return;
  writeControlResult(shutdownRequest,state,error);
  clearTimeout(shutdownTimer);shutdownTimer=null;
  if(state==='cancelled')shutdownRequest=null;
 }
 function writeControlResult(request,state,error=null){
  const temp=controlResult+'.'+process.pid+'.tmp';
  try{fs.writeFileSync(temp,JSON.stringify({...request,state,error}));fs.renameSync(temp,controlResult);}catch(failure){reportError(failure);try{fs.unlinkSync(temp);}catch{}}
 }
 async function readControl(){
  let value;
  try{value=JSON.parse(fs.readFileSync(controlFile,'utf8'));}catch(error){if(error.code!=='ENOENT')reportError(error);return;}
  if(value?.pid!==process.pid||value.session!==controlSession||!['quit','open-layout','open-manager'].includes(value.action)||typeof value.id!=='string'||!/^[a-f0-9]{32}$/.test(value.id)||value.id===seenControl)return;
  seenControl=value.id;
  const request={id:value.id,session:controlSession,expiresAt:value.expiresAt};
  const remaining=request.expiresAt-Date.now();
  if(value.action==='open-layout'||value.action==='open-manager'){
   const ready=Number.isFinite(request.expiresAt)&&remaining>0&&remaining<=10000&&!quitting&&!closeBusy&&!closingManager&&!shutdownRequest;
   const outcome=ready?await openManager(value.action==='open-layout'?'layout':updateService?.snapshot().installation?.phase==='completed'?'updates':'overview',request.expiresAt,value.action!=='open-manager'||value.activate!==false):{opened:false,error:'The desktop is closing or the open request has expired.'};
   if(seenControl===request.id&&Date.now()<request.expiresAt){
    lastOpenRequest={id:request.id,action:value.action,state:outcome.opened?'opened':'declined',error:outcome.error||null,time:Date.now()};
    writeControlResult(request,lastOpenRequest.state,lastOpenRequest.error);persistStatus();
   }
   return;
  }
  shutdownRequest=request;
  if(!Number.isFinite(remaining)||remaining<=0||remaining>30000){finishShutdownRequest('cancelled','The close request expired; the current edit was kept.');return;}
  shutdownTimer=setTimeout(()=>finishShutdownRequest('cancelled','Saving or closing timed out; the current edit was kept.'),remaining);
  if(closeBusy||closingManager){finishShutdownRequest('cancelled','Another close operation is in progress; the edit was kept.');return;}
  app.quit();
 }
 function publishLayoutChange(){
  let contents,stage;
  try{
   contents=fs.readFileSync(path.join(dataRoot,'assets','layout.json'),'utf8');
   if(contents===observedLayout)return;
   stage=JSON.parse(contents)?.stage;
  }catch(error){reportError(error);return;}
  observedLayout=contents;obsStage=stage;
  publishObsState();
  if(win&&!win.isDestroyed()&&!hudNavigating)win.webContents.send('layout-change');
 }
 function publishObsState(retry=true){
  clearTimeout(obsStateRetry);obsStateRetry=null;
  if(quitting||hudNavigating)return;
  const dimension=value=>Number.isInteger(value)&&value>0?value:0;
  const contents=JSON.stringify({port,width:dimension(obsStage?.monitorPixelWidth),height:dimension(obsStage?.monitorPixelHeight),revision:controlSession+'-'+obsRevision});
  if(contents===obsStateText)return;
  const temp=obsStateFile+'.'+process.pid+'.tmp';
  try{fs.writeFileSync(temp,contents);fs.renameSync(temp,obsStateFile);obsStateText=contents;}
  catch(error){reportError(error);try{fs.unlinkSync(temp);}catch{}if(retry)obsStateRetry=setTimeout(()=>publishObsState(false),250);}
 }
 function publishWheelResources(){
  if(!pendingPackIds.size||hudNavigating||!win||win.isDestroyed())return;
  win.webContents.send('wheel-resources-change',[...pendingPackIds]);
  pendingPackIds.clear();
 }
 function readSettings(attempt=0) {
  clearTimeout(configRetry);
  try {
   const next=JSON.parse(fs.readFileSync(config,'utf8'));
   if(!next||typeof next!=='object'||Array.isArray(next))throw Error('Invalid desktop settings');
   for(const key of ['width','x','y','monitor','page'])if(next[key]!=null&&!Number.isFinite(next[key]))throw Error('Invalid desktop setting: '+key);
   if(next.monitor!=null&&(!Number.isInteger(next.monitor)||next.monitor<0))throw Error('Invalid display selection');
   if(next.page!=null&&![1,2].includes(next.page))throw Error('Invalid dashboard page');
   if(next.width!=null&&next.width<=0)throw Error('Invalid desktop width');
   if(next.visible!=null&&typeof next.visible!=='boolean')throw Error('Invalid visibility');
   if(next.placement!=null){
    if(typeof next.placement!=='object'||Array.isArray(next.placement))throw Error('Invalid desktop placement');
    for(const key of ['anchorX','bottomRatio','heightRatio','edgeRatio'])if(next.placement[key]!=null&&!Number.isFinite(next.placement[key]))throw Error('Invalid placement: '+key);
   }
   if(JSON.stringify(next)===JSON.stringify(desktopSettings))return;
   if(shortcutReady){
    const changes=shortcutBindings.filter(binding=>next[binding.field]!==desktopSettings[binding.field])
     .map(binding=>[binding,configuredShortcut(next,binding)])
     .filter(([binding,accelerator])=>accelerator!==binding.accelerator);
    if(changes.length){
     if(shortcutRecording&&changes.some(([,accelerator])=>accelerator!==null))setShortcutRecording(false);
     replaceShortcuts(changes);refreshTrayMenu();
    }
   }
   desktopSettings=next;
  }catch(error){
   reportError(error);
   const delay=[50,150,500][attempt];
   if(delay!==undefined&&!quitting)configRetry=setTimeout(()=>readSettings(attempt+1),delay);
   return;
  }
  const vrMode=normalizeVr(desktopSettings.vr).mode;
  vr.configure(desktopSettings.vr);
  if(vrMode==='openxr'&&vr.state().installed)vr.registerOpenXr(true).catch(reportError);
  apply();
 }
 function settings(){return desktopSettings;}
 function configuredFh6Relay(){
  const value=desktopSettings.fh6Relay;
  const port=(number,fallback)=>Number.isSafeInteger(number)&&number>0&&number<=65535?number:fallback;
  return {enabled:value?.enabled===true,listenPort:port(value?.listenPort,20067),forwardPort:port(value?.forwardPort,20066)};
 }
 async function getFh6Relay(){
  try{
   const response=await fetch(baseUrl+'telemetry-status',{signal:AbortSignal.timeout(1200)});
   if(response.ok){
    const value=(await response.json()).horizonRelay,current=configuredFh6Relay();
    if(value?.enabled===current.enabled&&value.listenPort===current.listenPort&&value.forwardPort===current.forwardPort)return {...value,handoff:fh6Handoff?{mode:fh6Handoff.mode,id:fh6Handoff.id}:null};
   }
  }catch{}
  const current=configuredFh6Relay();
  return {...current,phase:current.enabled?'starting':'disabled',handoff:fh6Handoff?{mode:fh6Handoff.mode,id:fh6Handoff.id}:null};
 }
 function configureFh6Relay(value){
  const previous=configuredFh6Relay();
  const invalid=message=>({ok:false,state:{...previous,phase:previous.enabled?'starting':'disabled'},error:message});
  if(previous.enabled&&value?.enabled===false){
   const next={...previous,enabled:false};
   try{storeSettings({...desktopSettings,fh6Relay:next});}
   catch{return invalid('无法保存地平线 6 转发设置。');}
   return {ok:true,state:{...next,phase:'disabled'}};
  }
  if(typeof value?.enabled!=='boolean'||![value.listenPort,value.forwardPort].every(n=>Number.isSafeInteger(n)&&n>=1&&n<=65535))
   return invalid('端口须为 1–65535 的整数。');
  if(value.listenPort===value.forwardPort)return invalid('接收端口与转发端口不能相同。');
  if(value.listenPort>=5200&&value.listenPort<=5300)return invalid('接收端口不能使用游戏的发送端口范围 5200–5300。');
  let fallback=null;
  try{fallback=Number(JSON.parse(fs.readFileSync(path.join(dataRoot,'settings.json'),'utf8').replace(/^\uFEFF/,'')).horizonForwardPort)||null;}catch{}
  if([value.listenPort,value.forwardPort].some(n=>n===20778||n===fallback))return invalid('请选择一个未被 SRO 其它遥测入口使用的端口。');
  const next={enabled:value.enabled,listenPort:value.listenPort,forwardPort:value.forwardPort};
  try{storeSettings({...desktopSettings,fh6Relay:next});}
  catch{return invalid('无法保存地平线 6 转发设置。');}
  return {ok:true,state:{...next,phase:next.enabled?'starting':'disabled'}};
 }
 function fh6ModeConfig(mode){
  const {enabled,port}=fh6Capture.state();
  return mode==='relay'?configuredFh6Relay():{enabled,port};
 }
 function configureFh6Mode(mode,value){
  return mode==='relay'?configureFh6Relay(value):fh6Capture.configure(value);
 }
 function publishFh6Handoff({mode,id},error){
  const result={mode,id,error,relay:configuredFh6Relay(),capture:fh6Capture.state()};
  if(manager&&!manager.isDestroyed())manager.webContents.send('fh6-handoff',result);
 }
 function recoverFh6Handoff(){
  const {fh6PendingMode:pending,...settings}=desktopSettings;
  if(!pending)return;
  const {mode,previous}=pending;
  const target=mode==='relay'?'fh6Relay':mode==='capture'?'fh6Capture':null;
  const other=mode==='relay'?'fh6Capture':'fh6Relay';
  // A pending marker after the previous route was disabled means the handoff already completed.
  if(target&&settings[other]?.enabled===true&&previous)settings[target]=previous;
  storeSettings(settings);
 }
 function finishFh6Handoff(handoff,error='',quiet=false){
  if(fh6Handoff!==handoff)return;
  fh6Handoff=null;
  handoff.controller.abort();
  clearTimeout(handoff.timeout);
  const {mode,other,previous}=handoff;
  if(!error){
   const result=configureFh6Mode(other,{...fh6ModeConfig(other),enabled:false});
   if(!result.ok)error=result.error||'未能关闭原采集方式。';
  }
  if(error){
   // Stop a newly started route and restore its previous saved ports, not the working route.
   const result=configureFh6Mode(mode,previous);
   if(!result.ok){
    publishFh6Handoff(handoff,error+' '+(result.error||'未能恢复设置。'));
    return false; // Keep the marker so startup can retry the rollback.
   }
  }
  try{recoverFh6Handoff();}
  catch(failure){reportError(failure);publishFh6Handoff(handoff,error||'未能清除切换记录。');return false;}
  publishFh6Handoff(handoff,quiet?'':error);
  return true;
 }
 async function watchFh6Relay(handoff,request){
  let lastError='';
  try{
   const response=await fetch(baseUrl+'events',{signal:handoff.controller.signal});
   if(!response.ok||!response.body)throw Error('无法读取直收状态。');
   let buffer='';
   for await(const chunk of response.body.pipeThrough(new TextDecoderStream())){
    buffer+=chunk;
    let newline;
    while((newline=buffer.indexOf('\n'))!==-1){
     const line=buffer.slice(0,newline).trim();
     buffer=buffer.slice(newline+1);
     if(!line.startsWith('data:'))continue;
     const relay=JSON.parse(line.slice(5)).horizonRelay;
     if(relay?.enabled!==true||relay.listenPort!==request.listenPort||relay.forwardPort!==request.forwardPort)continue;
     if(['listening','relaying'].includes(relay.phase)){
      finishFh6Handoff(handoff);
      return;
     }
     if(relay.phase==='error')lastError=relay.error||'直收与转发未就绪。';
    }
    if(buffer.length>1024*1024)throw Error('直收状态无法读取。');
   }
   throw Error('直收状态连接中断。');
  }catch(error){
   if(fh6Handoff===handoff)finishFh6Handoff(handoff,lastError||error.message);
  }
 }
 function requestFh6Mode(mode,value){
  if(fh6Handoff&&!finishFh6Handoff(fh6Handoff,'切换已取消。',true))return {ok:false,error:'未能取消上一次切换。'};
  const other=mode==='relay'?'capture':'relay';
  if(value?.enabled!==true||value.replaceOther!==true||!fh6ModeConfig(other).enabled)return configureFh6Mode(mode,value);
  const previous=fh6ModeConfig(mode);
  try{storeSettings({...desktopSettings,fh6PendingMode:{mode,previous}});}
  catch{return {ok:false,error:'未能保存采集切换。'};}
  const handoff={mode,other,previous,id:++fh6HandoffId,controller:new AbortController(),timeout:null};
  fh6Handoff=handoff;
  const reply=configureFh6Mode(mode,value);
  if(!reply.ok){finishFh6Handoff(handoff,reply.error||'未能应用采集方式。');return reply;}
  if(mode==='relay'){
   // The host keeps waiting even when the management window is closed.
   const timeout=setTimeout(()=>handoff.controller.abort(Error('未能确认直收端口已就绪。')),5000);
   handoff.timeout=timeout;
   void watchFh6Relay(handoff,reply.state);
  }else{
   handoff.timeout=setTimeout(()=>finishFh6Handoff(handoff,'未能确认管理员旁路采集已就绪。'),30000);
  }
  return {...reply,handoff:{mode,id:handoff.id}};
 }
 function storeSettings(next){
  fs.writeFileSync(config+'.tmp',JSON.stringify(next,null,2));
  fs.renameSync(config+'.tmp',config);
  desktopSettings=next;
 }
 function writeSettings(patch,refreshDisplay=false){
  storeSettings({...desktopSettings,...patch});
  if(refreshDisplay)syncDisplays(true);
  apply();
 }
 function selectedDisplay(){const s=settings(),ds=screen.getAllDisplays();return s.monitor>0?ds[Math.min(ds.length-1,s.monitor-1)]:(manager&&!manager.isDestroyed()?ds.find(d=>d.id===managerDisplayId):null)||screen.getDisplayNearestPoint(screen.getCursorScreenPoint());}
 function desktopScene(s,d){const width=Math.max(1,Math.min(1600,Math.round(s.width||600),d.bounds.width,Math.floor(d.bounds.height/.85))),area=d.bounds,p=displays?.get(d);return {...(s.placement?.mode==='relative'?require('./layout.js').screenStage(area.width,area.height,s.placement):{width:area.width,height:area.height,originX:Number.isFinite(s.x)&&s.x!==-1?s.x:area.width-width-24,originY:Number.isFinite(s.y)&&s.y!==-1?s.y:area.height-Math.round(width*.85)-24,scale:width/1000}),pixelWidth:p?.width||Math.round(area.width*d.scaleFactor),pixelHeight:p?.height||Math.round(area.height*d.scaleFactor),monitorPixelWidth:p?.width||Math.round(area.width*d.scaleFactor),monitorPixelHeight:p?.height||Math.round(area.height*d.scaleFactor)};}
 function saveScene(scene){const target=path.join(dataRoot,'assets','layout.json');try{const old=JSON.parse(fs.readFileSync(target,'utf8'));if(JSON.stringify(old.stage)===JSON.stringify(scene))return;const value=require('./layout.js').clean({...old,stage:scene});fs.writeFileSync(target+'.tmp',JSON.stringify(value,null,2));fs.renameSync(target+'.tmp',target);}catch(e){fs.writeFileSync(path.join(root,'runtime','layout-error.txt'),String(e.message));}}
 function syncDisplays(refresh=false){if(!quitting&&win&&!win.isDestroyed())displays.request(selectedDisplay(),refresh);}
 function status(){const s=settings(),d=selectedDisplay(),{shortcuts,recording}=shortcutsState();return {vr:vr.state(),control:{pid:process.pid,session:controlSession,ready:!hudNavigating,managerOpen:!!manager&&!manager.isDestroyed()},lastOpenRequest,visible:!!s.visible,page:Math.max(1,Math.min(2,s.page||1)),reference:{...reference},referenceSuppressed,layoutShortcut:shortcutState().accelerator,layoutShortcutState:legacyShortcutState(),shortcuts,recording,sceneInteractive:sceneInteractive(),sceneInputCaptured,directEditor:{...directEditor},managerBounds:managerBounds(),monitor:s.monitor||0,selectedDisplayId:d.id,displays:screen.getAllDisplays().map((d,i)=>({index:i+1,id:d.id,label:d.label||'显示器 '+(i+1),bounds:d.bounds,scaleFactor:d.scaleFactor})),maximized:!!manager&&!manager.isDestroyed()&&manager.isMaximized(),baseUrl};}
 function publishVr(){
  if(hudNavigating||!win||win.isDestroyed())return;
  const epoch=directEditor.active||reference.active?null:vr.demand();
  if(epoch===lastVrDemand)return;
  if(epoch===null)vr.pause();
  lastVrDemand=epoch;
  win.webContents.send('vr-capture',epoch);
 }
 function publish(){
  publishVr();
  if(manager&&!manager.isDestroyed()){
   const value=status(),text=JSON.stringify(value);if(text!==lastManagerState){lastManagerState=text;manager.webContents.send('manager-state',value);}
  }
  if(win&&!win.isDestroyed()){
   const interaction={sceneInteractive:sceneInteractive(),sceneInputCaptured,directEditor:{...directEditor},managerBounds:managerBounds()};
   const hostText=JSON.stringify(interaction);if(hostText!==lastHostState){lastHostState=hostText;win.webContents.send('manager-state',interaction);}
   const value={...reference,active:reference.active&&!referenceSuppressed,...interaction},text=JSON.stringify(value);if(text!==lastReferenceState){lastReferenceState=text;win.webContents.send('ui-reference',value);}
  }
 }
 function hudPresentation(){
  const active=reference.active&&!reference.paused&&!referenceSuppressed;
  const visible=active?reference.mode!=='hidden':!!settings().visible;
  // The manager consumes this renderer's canvas. A hidden native window can
  // stop its animation frames even with backgroundThrottling:false, so keep
  // the same window shown transparently while a visible manager needs frames.
  const preview=vr.demand()!==null||!!manager&&!manager.isDestroyed()&&manager.isVisible()&&!manager.isMinimized()&&!closingManager;
  return {visible,windowShown:visible||preview,opacity:visible?1:0,previewOnly:!visible&&preview};
 }
 function persistStatus(){
  if(quitting||!win||win.isDestroyed())return;
  const d=selectedDisplay(),scene=desktopScene(settings(),d),snapshot=status(),presentation=hudPresentation();
  const value=JSON.stringify({vr:snapshot.vr,control:snapshot.control,lastOpenRequest:snapshot.lastOpenRequest,pid:process.pid,visible:presentation.visible&&win.isVisible(),configuredVisible:snapshot.visible,presentation:{...presentation,windowShown:win.isVisible(),opacity:win.getOpacity()},bounds:win.getBounds(),alwaysOnTop:win.isAlwaysOnTop(),transparent:true,clickThrough:!sceneInputCaptured,sceneInteractive:sceneInteractive(),referenceInteracting,directEditor:{...directEditor},sceneDragging,layoutShortcut:snapshot.layoutShortcutState,shortcuts:snapshot.shortcuts,shortcutRecording,scene,reference:{...reference},referenceSuppressed,tray:trayController?.getStatus()||null,displays:snapshot.displays});
  if(value===lastStatus){pendingStatusText=null;return;}
  pendingStatusText=value;
  const flush=()=>{persistTimer=null;const text=pendingStatusText;pendingStatusText=null;if(text===null||text===lastStatus||quitting)return;try{fs.writeFileSync(statusFile,text);lastStatus=text;lastPersistAt=performance.now();}catch(error){reportError(error);}};
  if(persistTimer)return;
  const remaining=100-(performance.now()-lastPersistAt);if(remaining>0)persistTimer=setTimeout(flush,remaining);else flush();
 }
 function loadHud(){
  if(quitting||!win||win.isDestroyed()||manager&&!manager.isDestroyed())return;
  if(loadedRevision===revision)return;
  loadedRevision=revision;reloadAttempts=0;clearTimeout(reloadTimer);
  const s=settings(),scene=desktopScene(s,selectedDisplay());
  navigateHud(baseUrl+'?page='+Math.max(1,Math.min(2,s.page||1))+'&edit=0&desktop=1&stage='+encodeURIComponent(JSON.stringify(scene))+'&v='+revision);
 }
 function navigateHud(url){
  const epoch=++navigation;hudUrl=url;clearTimeout(reloadTimer);recordSceneInput('navigation-start',{epoch});
  hudNavigating=true;lastVrDemand=undefined;vr.pause();updateSceneInput();trayController?.invalidate();
  win.loadURL(url).then(()=>{
   if(quitting||epoch!==navigation||win.isDestroyed())return;
   clearTimeout(reloadTimer);reloadAttempts=0;hudNavigating=false;lastHostState='';lastReferenceState='';recordSceneInput('navigation-ready',{epoch});
   win.webContents.send('scene-change',desktopScene(settings(),selectedDisplay()));
   win.webContents.send('ui-page',Math.max(1,Math.min(2,settings().page||1)));publish();persistStatus();publishObsState();publishWheelResources();
  }).catch(error=>{
   if(quitting||epoch!==navigation)return;
   // Only superseded loads are disposable. The current load must report and
   // recover even when Electron aborts it, otherwise readiness stays false.
   recordSceneInput('navigation-failed',{epoch,code:error.code||null,errno:error.errno??null});reportError(error);scheduleRecovery();
  });
 }
 function apply(){
  if(quitting||!win||win.isDestroyed())return;
  if(applying){applyAgain=true;return;}applying=true;
  try{
  const s=settings(),d=selectedDisplay(),scene=desktopScene(s,d);
  const boundsKey=JSON.stringify([d.id,d.bounds,d.scaleFactor]);
  if(boundsKey!==lastBounds){
   lastBounds=boundsKey;
   win.setBounds({...d.bounds});
   const actual=win.getBounds();
   if(actual.width>d.bounds.width||actual.height>d.bounds.height)win.setBounds({x:d.bounds.x,y:d.bounds.y,width:Math.max(1,d.bounds.width-Math.max(0,actual.width-d.bounds.width)),height:Math.max(1,d.bounds.height-Math.max(0,actual.height-d.bounds.height))});
  }
  const sceneKey=JSON.stringify(scene);
  if(sceneKey!==lastScene){
   lastScene=sceneKey;saveScene(scene);
   if(!hudNavigating)win.webContents.send('scene-change',scene);
  }
  const page=Math.max(1,Math.min(2,s.page||1));
  if(page!==lastPage){lastPage=page;if(!hudNavigating)win.webContents.send('ui-page',page);}
  reconcileDirectEditor();updateSceneInput();commitHudShape();
  const presentation=hudPresentation();
  const revealing=presentation.visible&&!lastPresentation?.visible;
  if(!presentation.visible&&lastPresentation?.visible)win.setOpacity(0);
  hudLayer.setVisible(presentation.visible);
  if(!lastPresentation||presentation.windowShown!==lastPresentation.windowShown){if(presentation.windowShown)win.showInactive();else win.hide();commitHudShape();}
  if(revealing){hudLayer.raise();win.setOpacity(1);}
  lastPresentation=presentation;
  loadHud();syncDisplays();publish();persistStatus();
  }finally{applying=false;if(applyAgain){applyAgain=false;queueMicrotask(apply);}}
 }
 function requestReload(){revision++;obsRevision++;apply();publishObsState();}
 async function reloadComponentHud(expectedRevision){
  if(quitting||!win||win.isDestroyed())throw Error('叠加层已退出');
  revision++;obsRevision++;loadedRevision=revision;
  const url=new URL(hudUrl||baseUrl);url.searchParams.set('v',revision);navigateHud(url.href);
  const epoch=navigation,target=win.webContents;
  await waitPageLoaded(target,Date.now()+10000,'叠加层组件',baseUrl);
  if(epoch!==navigation||target.isDestroyed()||quitting)throw Error('组件载入已被新的页面替换');
  const result=await target.executeJavaScript('window.componentRuntimeReady || {ok:false,error:"组件页面没有初始化"}');
  if(epoch!==navigation||target.isDestroyed()||quitting)throw Error('组件载入已取消');
  if(result?.ok!==true)throw Error(result?.error||'组件注册未完成');
  if(expectedRevision&&result.revision!==expectedRevision)throw Error('组件选择版本与运行端不一致');
  if(manager&&!manager.isDestroyed()){const attached=await manager.webContents.executeJavaScript('window.OverlayManager?.reconnectHost()');if(attached!==true)throw Error('管理窗口尚未连接新的叠加层');}
  publishObsState();return result;
 }
 function scheduleRecovery(){
  clearTimeout(reloadTimer);
  if(quitting||!win||win.isDestroyed())return;
  const delays=[250,1000,3000,10000],attempt=Math.min(reloadAttempts++,delays.length-1),epoch=navigation;
  // One outstanding recovery, capped at one request per ten seconds while the
  // local bridge is unavailable. Successful navigation resets the backoff.
  reloadTimer=setTimeout(()=>{
   reloadTimer=null;
   if(quitting||epoch!==navigation||!win||win.isDestroyed())return;
   if(manager&&!manager.isDestroyed()){
    // The manager may hold an unsaved draft in the former HUD document.
    // Keep the failed navigation pending while the editor is open.
    scheduleRecovery();return;
   }
   navigateHud(hudUrl);
  },delays[attempt]);
 }
 function trustedFrame(e,target,pathname){
  if(!target||target.isDestroyed()||e.sender!==target.webContents||e.senderFrame!==target.webContents.mainFrame)return false;
  try{const url=new URL(e.senderFrame.url);return url.origin===new URL(baseUrl).origin&&url.pathname===pathname;}catch{return false;}
 }
 function trustedManager(e){return trustedFrame(e,manager,'/manager.html');}
 function trustedHost(e){return trustedFrame(e,win,'/');}
 async function showManagerAfterCloseDeclined(target,request=null){
  const current=()=>target===manager&&!target.isDestroyed()&&(!request||shutdownRequest?.id===request.id&&Date.now()<request.expiresAt);
  if(!current())return;
  // A hidden full-screen editor must reveal the page that owns save errors.
  // Change the page's mode too, so a later draft cannot reopen direct mode.
  if(directSaved||directEditor.active){const live=request?'Date.now()<'+request.expiresAt:'true';await target.webContents.executeJavaScript(live+' && window.OverlayManager?.setReferenceMode?.("ghost")');}
  if(current()){if(target.isMinimized())target.restore();target.show();}
 }
 async function closeManager(quit=false){
  if(!manager||manager.isDestroyed()||closingManager||closeBusy)return;
  const target=manager,previousReference={...reference},externalRequest=quit?shutdownRequest:null;setShortcutRecording(false);closeBusy=true;updateSceneInput();publish();
  try{
   const expression=externalRequest?'Date.now()<'+externalRequest.expiresAt+' && window.OverlayManager?.requestClose()':'window.OverlayManager?.requestClose()';
   const ok=await target.webContents.executeJavaScript(expression);
   if(externalRequest&&(shutdownRequest?.id!==externalRequest.id||Date.now()>=externalRequest.expiresAt)){quitAfterManager=false;reference=previousReference;apply();if(!target.isDestroyed())target.webContents.send('manager-suspended',false);if(shutdownRequest?.id===externalRequest.id)finishShutdownRequest('cancelled','The close request expired; the current edit was kept.');return;}
   if(ok!==true){quitAfterManager=false;await showManagerAfterCloseDeclined(target,externalRequest);if(quit&&(!externalRequest||shutdownRequest?.id===externalRequest.id))finishShutdownRequest('cancelled','Saving or closing was declined; finish the current edit and retry.');return;}
   quitAfterManager=quit;closingReference=previousReference;closingManager=true;
   reference={active:false,paused:false,mode:'ghost'};apply();target.close();
  }catch(error){quitAfterManager=false;reportError(error);try{await showManagerAfterCloseDeclined(target,externalRequest);}catch(failure){reportError(failure);}if(quit&&(!externalRequest||shutdownRequest?.id===externalRequest.id))finishShutdownRequest('cancelled',String(error.message||error));}
  finally{closingManager=false;closeBusy=false;apply();}
 }
 async function minimizeManager(target=manager){
  if(!target||target!==manager||target.isDestroyed()||closingManager||closeBusy)return false;
  // The renderer commits its gesture before capture release can cancel it.
  // closeBusy blocks new native operations without publishing a cancellation.
  minimizingManager=target;closeBusy=true;
  const nativeMinimize=target.isMinimized();
  try{
   const ok=await target.webContents.executeJavaScript('window.OverlayManager?.prepareMinimize()');
   if(target!==manager||target.isDestroyed())return false;
   setShortcutRecording(false);
   if(ok!==true){await showManagerAfterCloseDeclined(target);return false;}
   reference={active:false,paused:false,mode:'ghost'};referenceSuppressed=false;sceneDragging=false;referenceGestureActive=false;apply();
   // Native taskbar/system minimization has already happened. Preserve any
   // later explicit restore instead of replaying the older minimize intent.
   if(!nativeMinimize)target.minimize();
   target.webContents.send('manager-suspended',target.isMinimized());
   return true;
  }catch(error){reportError(error);if(target===manager&&!target.isDestroyed())await showManagerAfterCloseDeclined(target);return false;}
  finally{minimizingManager=null;closeBusy=false;apply();}
 }
 function waitPageLoaded(contents,deadline,label,expectedUrl=null){
  if(contents.isDestroyed())return Promise.reject(Error(label+' was closed before it became ready.'));
  if(!contents.isLoadingMainFrame()&&(!expectedUrl||contents.getURL().split('?')[0]===expectedUrl))return Promise.resolve();
  return new Promise((resolve,reject)=>{
   const finish=error=>{clearTimeout(timeout);contents.removeListener('did-finish-load',loaded);contents.removeListener('destroyed',closed);contents.removeListener('render-process-gone',gone);error?reject(error):resolve();};
   const loaded=()=>finish(),closed=()=>finish(Error(label+' was closed before it became ready.')),gone=()=>finish(Error(label+' renderer stopped while opening.'));
   const timeout=setTimeout(()=>finish(Error(label+' did not finish loading before the open request expired.')),Math.max(0,deadline-Date.now()));
   contents.once('did-finish-load',loaded);contents.once('destroyed',closed);contents.once('render-process-gone',gone);
  });
 }
 async function openManager(page='layout',expiresAt=null,activate=true){
  const deadline=expiresAt===null?Date.now()+5000:expiresAt;
  const beforeExpiry='Date.now()<'+deadline,argument=JSON.stringify(page);
  try{
   if(Date.now()>=deadline)return {opened:false,error:'The open request expired.'};
   let target=manager&&!manager.isDestroyed()?manager:null;
   if(!target){
    if(!win||win.isDestroyed())throw Error('The desktop window is unavailable.');
    // A provisional load can abort and retry after the previous document has
   // signaled onload. Only the current HUD navigation may open its manager.
   while(hudNavigating&&Date.now()<deadline&&!quitting&&!win.isDestroyed())await delay(50);
   if(hudNavigating||Date.now()>=deadline||quitting||win.isDestroyed())throw Error('The desktop did not become ready before the open request expired.');
   if(manager&&!manager.isDestroyed())return openManager(page,deadline,activate);
    // window.open crosses renderer/main IPC. Observe its native creation before
    // asking the new renderer to navigate; issuing the open is not completion.
    let created,timeout;
    const creation=new Promise((resolve,reject)=>{
     created=child=>resolve(child);
     win.webContents.once('did-create-window',created);
     timeout=setTimeout(()=>reject(Error('The management window was not created before the open request expired.')),Math.max(0,deadline-Date.now()));
    });
    // Handle rejection even if executeJavaScript fails before creation is awaited.
    creation.catch(()=>{});
    try{
     const invoked=await win.webContents.executeJavaScript(beforeExpiry+' && !!window.OverlayUIHost && (window.OverlayUIHost.open('+argument+','+activate+'),true)',true);
     if(invoked!==true)throw Error('The desktop page is not ready to open the management window.');
     target=manager&&!manager.isDestroyed()?manager:await creation;
    }finally{clearTimeout(timeout);win.webContents.removeListener('did-create-window',created);}
   }
   await waitPageLoaded(target.webContents,deadline,'The management page',managerUrl);
   if(Date.now()>=deadline)throw Error('The open request expired before the management page became ready.');
   if(target!==manager||target.isDestroyed())throw Error('The management window changed while opening.');
   if(activate&&target.isMinimized())target.restore();
   const outcome=await target.webContents.executeJavaScript('('+beforeExpiry+') ? (typeof window.OverlayManager?.navigate === "function" ? window.OverlayManager.navigate('+argument+').then(opened=>({ready:true,opened:opened===true})) : {ready:false}) : {expired:true}');
   if(outcome?.expired||Date.now()>=deadline)throw Error('The open request expired before navigation completed.');
   if(!outcome?.ready)throw Error('The management page did not initialize its navigation endpoint.');
   if(outcome.opened!==true)return {opened:false,error:'The management page kept the current edit because saving or leaving it was declined. Complete the edit and retry.'};
   if(target!==manager||target.isDestroyed())throw Error('The management window closed during navigation.');
   if(page!=='layout'||!directEditor.active){
    if(activate){target.show();target.focus();}
    else if(!target.isVisible())target.showInactive();
   }
   return {opened:true};
  }catch(error){reportError(error);return {opened:false,error:String(error.message||error)};}
 }
 app.whenReady().then(()=>{
  readSettings();
  try{recoverFh6Handoff();}catch(error){reportError(error);}
  fh6Capture.restore(desktopSettings.fh6Capture);
  displays=createDisplayController({screen,root,onChange:result=>{try{fs.writeFileSync(path.join(root,'runtime','display-sync.json'),JSON.stringify(result,null,2));}catch(error){reportError(error);}apply();},onError:reportError});
  // Windows must exclude the HUD when Explorer rebuilds its taskbar from window styles.
  win=new BrowserWindow({type:'toolbar',width:600,height:510,show:false,opacity:0,frame:false,transparent:true,backgroundColor:'#00000000',hasShadow:false,skipTaskbar:true,focusable:false,resizable:false,thickFrame:false,webPreferences:{preload:path.join(root,'desktop-preload.js'),nodeIntegration:false,contextIsolation:true,sandbox:true,backgroundThrottling:false}});hudLayer=createHudLayer(win,root,reportError);win.setMenu(null);win.setIgnoreMouseEvents(true,{forward:false});win.setFocusable(false);
  win.webContents.setWindowOpenHandler(({url})=>url.split('?')[0]===managerUrl?{action:'allow',overrideBrowserWindowOptions:{icon:appIcon,width:1440,height:960,minWidth:960,minHeight:640,frame:false,transparent:false,backgroundColor:'#101112',show:new URL(url).searchParams.get('inactive')!=='1',focusable:true,alwaysOnTop:false,skipTaskbar:false,resizable:true,minimizable:true,maximizable:true,fullscreenable:false,webPreferences:{preload:path.join(root,'desktop-preload.js'),nodeIntegration:false,contextIsolation:true,sandbox:true,backgroundThrottling:false}}}:{action:'deny'});
  win.webContents.on('did-create-window',(child,{url})=>{if(manager&&!manager.isDestroyed()){child.close();if(new URL(url).searchParams.get('inactive')!=='1')manager.show();return;}
    if(process.platform==='win32')child.setAppDetails({
      appId:appName,
      appIconPath:appIcon,
      relaunchCommand:`"${path.join(root,'runtime','SimRacingLauncher.exe')}" --root "${root}"`,
      relaunchDisplayName:appName
    });
    managerDisplayId=selectedDisplay().id;manager=child;lastManagerState='';child.setMenu(null);child.setParentWindow(null);child.setFocusable(true);child.setSkipTaskbar(false);commitHudShape();child.webContents.setWindowOpenHandler(()=>({action:'deny'}));child.webContents.on('will-navigate',(e,url)=>{if(url.split('?')[0]!==managerUrl)e.preventDefault();});child.on('close',e=>{if(closingManager)return;e.preventDefault();closeManager();});child.webContents.on('will-prevent-unload',()=>{finishShutdownRequest('cancelled','The edit stayed open because saving or closing was declined.');quitAfterManager=false;closingManager=false;if(closingReference)reference=closingReference;apply();child.webContents.send('manager-suspended',false);});child.on('focus',()=>{if(restoreManagerMaximized){restoreManagerMaximized=false;child.maximize();}});child.on('blur',()=>setShortcutRecording(false));child.on('closed',()=>{setShortcutRecording(false);referenceSuppressed=false;restoreManagerMaximized=false;endReferenceInteraction();directSaved=null;directEditor={active:false,compact:false,fullScreen:false,toolbarRect:null};sceneDragging=false;referenceGestureActive=false;manager=null;managerDisplayId=null;reference={active:false,paused:false,mode:'ghost'};if(quitAfterManager){app.quit();return;}apply();if(win&&!win.isDestroyed())win.webContents.executeJavaScript('window.OverlayUIHost?.managerClosed()').catch(reportError);});
   child.on('minimize',()=>{if(minimizingManager!==child)void minimizeManager(child);});child.on('restore',()=>{reference.paused=false;apply();child.webContents.send('manager-suspended',false);});for(const event of ['maximize','unmaximize'])child.on(event,publish);child.webContents.on('did-start-navigation',details=>{if(details.isMainFrame&&!details.isSameDocument)setShortcutRecording(false);});child.webContents.on('render-process-gone',()=>setShortcutRecording(false));child.webContents.on('did-finish-load',()=>{lastManagerState='';apply();});for(const event of ['move','resize'])child.on(event,()=>{if(!directChanging){updateSceneInput();commitHudShape();publish();persistStatus();}});for(const event of ['show','hide'])child.on(event,()=>{if(!directChanging)apply();});apply();
  });
  win.on('show',()=>{if(!hudNavigating&&!quitting)win.webContents.send('ui-draw-demand',true);});
  win.on('close',event=>{if(!allowHudClose&&!quitting){event.preventDefault();requestOverlayQuit();}});
  win.on('blur',()=>{if(referenceInteracting){endReferenceInteraction();recordSceneInput('blur');win.webContents.send('scene-input-cancelled',{reason:'现场编辑已失去焦点'});publish();persistStatus();}});
  win.webContents.on('before-mouse-event',(_event,mouse)=>{if(!directEditor.active)return;const type=['mouseMove','mouseDown','mouseUp','mouseWheel','mouseEnter','mouseLeave'].includes(mouse.type)?mouse.type:'mouseOther';recordSceneInput(type,{x:mouse.x,y:mouse.y,button:mouse.button,captured:sceneInputCaptured,focused:win.isFocused()});});
  win.webContents.on('did-start-navigation',details=>{if(details.isMainFrame&&!details.isSameDocument){hudNavigating=true;lastVrDemand=undefined;vr.pause();updateSceneInput();trayController?.invalidate();}});
  win.webContents.on('render-process-gone',(_event,details)=>{recordSceneInput('renderer-gone',{reason:details.reason,exitCode:details.exitCode});hudNavigating=true;lastVrDemand=undefined;vr.pause();updateSceneInput();trayController?.invalidate();scheduleRecovery();});
  win.webContents.on('will-navigate',(event,url)=>{if(!url.startsWith(baseUrl))event.preventDefault();});
  ipcMain.on('tray-input-state',(e,value)=>{if(!hudNavigating&&trustedHost(e)&&e.senderFrame===win.webContents.mainFrame)trayController?.acceptState(value);});
  const updateResult=async(e,run,mutation=false)=>{if(!trustedManager(e))return {ok:false,error:'非当前管理页面'};if(mutation&&moduleOperation)return {ok:false,error:'另一项模块更改正在应用'};if(mutation)moduleOperation=true;try{return await run();}catch(error){return {ok:false,error:error.message,state:updateService.snapshot()};}finally{if(mutation)moduleOperation=false;}};
  ipcMain.handle('fh6-relay-state',e=>trustedManager(e)?getFh6Relay():null);
  ipcMain.handle('fh6-relay-configure',(e,input)=>trustedManager(e)?requestFh6Mode('relay',input):{ok:false,error:'非当前管理页面'});
  ipcMain.handle('fh6-capture-state',e=>trustedManager(e)?fh6Capture.state():null);
  ipcMain.handle('fh6-capture-configure',(e,input)=>trustedManager(e)?requestFh6Mode('capture',input):{ok:false,error:'非当前管理页面'});
  ipcMain.handle('components-catalog',e=>trustedManager(e)?componentService.catalog():{error:'非当前管理页面',components:[]});
  ipcMain.handle('components-apply',(e,request)=>updateResult(e,()=>componentService.apply(request),true));
  ipcMain.handle('updates-state',e=>updateResult(e,()=>({ok:true,state:updateService.snapshot()})));
  ipcMain.handle('updates-check',e=>updateResult(e,()=>updateService.check(true)));
  ipcMain.handle('updates-download',(e,kind)=>updateResult(e,()=>['setup','hotfix'].includes(kind)?updateService.download(kind):{ok:false,error:'未知更新类型'}));
  ipcMain.handle('updates-import',e=>updateResult(e,async()=>{const target=manager,result=await dialog.showOpenDialog(target,{title:'导入算法、组件或盘面包',properties:['openFile'],filters:[{name:'扩展包 JSON',extensions:['json']}]});if(result.canceled)return {ok:true,cancelled:true};if(target!==manager||!trustedManager(e))return {ok:false,error:'管理窗口已变化'};return updateService.inspectLocal(result.filePaths[0]);}));
  ipcMain.handle('updates-apply',e=>updateResult(e,()=>updateService.applyPending(),true));
  ipcMain.handle('updates-install',e=>updateResult(e,()=>updateService.install()));
  ipcMain.handle('updates-clear',e=>updateResult(e,()=>updateService.clearModules(),true));
  ipcMain.handle('updates-release',e=>updateResult(e,async()=>{const url=updateService.snapshot().release?.url;if(!url||!/^https:\/\/github\.com\//i.test(url))return {ok:false,error:'发布说明暂不可用，请稍后重试'};await shell.openExternal(url);return {ok:true};}));
  const shortcutDenied={ok:false,error:'非当前管理页面'};
  ipcMain.handle('shortcuts-get',e=>trustedManager(e)?shortcutsState():shortcutDenied);
  ipcMain.handle('shortcuts-recording',(e,value)=>trustedManager(e)&&typeof value==='boolean'?setShortcutRecording(value):shortcutDenied);
  ipcMain.handle('shortcut-set',(e,id,value)=>trustedManager(e)?setShortcut(id,value):shortcutDenied);
  const legacyDenied=()=>({...shortcutDenied,accelerator:shortcutState().accelerator});
  ipcMain.handle('layout-shortcut-get',e=>trustedManager(e)?legacyShortcutState():legacyDenied());
  ipcMain.handle('layout-shortcut-recording',(e,value)=>{
   if(!trustedManager(e)||typeof value!=='boolean')return legacyDenied();
   const result=setShortcutRecording(value);
   return result.ok?legacyShortcutState():{...legacyShortcutState(),ok:false,error:result.error};
  });
  ipcMain.handle('layout-shortcut-set',(e,value)=>trustedManager(e)?setShortcut('layout',value):legacyDenied());
  ipcMain.handle('scene-dragging',(e,value,regions)=>trustedHost(e)&&typeof value==='boolean'?setSceneDragging(value,regions):{ok:false,error:'非当前现场页面'});
  ipcMain.handle('scene-input-diagnostics',e=>trustedHost(e)||trustedManager(e)?{ok:true,epoch:sceneDiagnostics.epoch,counts:{...sceneDiagnostics.counts},events:sceneDiagnostics.events.map(value=>({...value})),state:{reference:{...reference},directEditor:{...directEditor},sceneInputCaptured,referenceInteracting,sceneDragging}}:{ok:false,error:'非当前桌面页面'});
  ipcMain.handle('scene-input-capture',(e,value)=>{if(!trustedHost(e)||typeof value!=='boolean')return {ok:false,captured:false,error:'非当前现场页面'};return {ok:true,captured:setSceneInputCapture(value),interactive:sceneInteractive()};});
  ipcMain.handle('reference-interaction',(e,value)=>{
   if(!trustedHost(e)||typeof value!=='boolean')return {ok:false,error:'非当前现场页面'};
   if(!value){endReferenceInteraction();publish();persistStatus();return {ok:true};}
   if(!sceneInteractive()||!sceneInputCaptured)return {ok:false,error:'现场编辑当前不可用'};
   referenceInteracting=true;setSceneFocusable(true);if(!win.isFocused())win.focus();recordSceneInput('interaction',{active:true,focused:win.isFocused()});publish();persistStatus();return {ok:true};
  });
  ipcMain.handle('vr-frame',(e,epoch,pixels)=>!hudNavigating&&trustedHost(e)&&e.senderFrame===win.webContents.mainFrame&&
   !directEditor.active&&!reference.active&&(pixels===null||pixels instanceof ArrayBuffer)?vr.frame(epoch,pixels):false);
  ipcMain.handle('vr-configure',async(e,input)=>{
   if(!trustedManager(e)||!['off','openxr','steamvr'].includes(input?.mode))return {ok:false,error:'请选择 VR 显示模式。'};
   if(vrSaving)return {ok:false,error:'VR 设置正在保存。'};
   if(input.mode!=='off'&&!validVrPlacement(input))return {ok:false,error:'请输入有效的 VR 位置、宽度和朝向。'};
   vrSaving=true;
   try {
    const previous=normalizeVr(settings().vr);
    const next=normalizeVr(input);
    if(next.mode!=='off'&&!vr.state().installed)return {ok:false,error:'缺少 VR 运行组件。'};
    if(previous.mode!==next.mode)await vr.registerOpenXr(next.mode==='openxr');
    try {
     if(!trustedManager(e))throw Error('管理窗口已变化。');
     storeSettings({...desktopSettings,vr:next});
     vr.configure(next);
     apply();
    }catch(error){
     if(previous.mode!==next.mode)await vr.registerOpenXr(previous.mode==='openxr');
     throw error;
    }
    return {ok:true,vr:vr.state(),restart:previous.mode!==next.mode&&next.mode==='openxr'};
   }catch(error){reportError(error);return {ok:false,error:'未能保存 VR 设置，请检查安装目录及 Windows 权限。'};}
   finally{vrSaving=false;}
  });
  ipcMain.handle('vr-reanchor',e=>{
   if(!trustedManager(e)||vrSaving||!vr.reanchor())return {ok:false,error:'当前无法重新固定 HUD。'};
   return {ok:true,vr:vr.state()};
  });
  ipcMain.handle('manager-state',e=>trustedManager(e)?{ok:true,...status()}:{ok:false,error:'非当前管理页面'});
  ipcMain.handle('window-action',async(e,action)=>{if(!trustedManager(e))return {ok:false,error:'非当前管理页面'};if(action==='minimize'){const ok=await minimizeManager();return {ok,...status()};}else if(action==='maximize')manager.isMaximized()?manager.unmaximize():manager.maximize();else if(action==='close'){closeManager();return {ok:true};}else return {ok:false,error:'未知窗口操作'};return {ok:true,...status()};});
  ipcMain.handle('desktop-visible',(e,value)=>{if(!trustedManager(e))return {ok:false};writeSettings({visible:!!value});return {ok:true,...status()};});ipcMain.handle('display-select',(e,index)=>{if(!trustedManager(e)||!Number.isInteger(index)||index<0||index>screen.getAllDisplays().length)return {ok:false,error:'显示器已不可用'};writeSettings({monitor:index},true);return {ok:true,...status()};});
  ipcMain.handle('dashboard-page',(e,page)=>{if(!trustedManager(e)||![1,2].includes(page))return {ok:false};writeSettings({page});return {ok:true,...status()};});
  ipcMain.handle('ui-reference',(e,value)=>{
   if(!trustedManager(e))return {ok:false,error:'非当前管理页面'};
   const mode=['ghost','normal','hidden'].includes(value?.mode)?value.mode:'ghost',active=value?.active===true;
   let regions=directRegions;
   try{if(value?.regions!==undefined)regions=cleanSceneRegions(value.regions);else if(active&&mode==='normal'&&!directEditor.active)throw Error('现场布局区域尚未就绪');}catch(error){return {ok:false,error:error.message};}
   if(value?.gestureActive!==undefined&&typeof value.gestureActive!=='boolean')return {ok:false,error:'现场手势状态无效'};
   if(!active||value?.explicit===true)referenceSuppressed=false;
   const direct=active&&mode==='normal'&&!referenceSuppressed;
   const returnManagerFocus=directEditor.active&&!direct&&!closeBusy&&!closingManager&&!quitting&&!manager.isMinimized();
   const enterSceneFocus=!directEditor.active&&direct&&!closeBusy&&!closingManager&&!quitting&&!manager.isMinimized();
   directRegions=regions;referenceGestureActive=value?.gestureActive===true;
   reference={active,paused:manager.isMinimized(),mode};
   if(!direct){referenceGestureActive=false;sceneDragging=false;}
   apply();
   // This hand-off belongs to the explicit mode request. Layout changes and
   // automatic panel placement keep using showInactive without refocusing.
   if(enterSceneFocus&&sceneInteractive()){
    referenceInteracting=true;setSceneFocusable(true);if(!win.isFocused())win.focus();
    recordSceneInput('modeFocus',{focused:win.isFocused()});publish();persistStatus();
   }
   if(returnManagerFocus&&manager&&!manager.isDestroyed()){manager.show();manager.focus();}
   return {ok:true,...status()};
  });
  ipcMain.handle('wheel-list',e=>{if(!trustedManager(e))return {ok:false,error:'非当前管理页面'};try{return {ok:true,faces:wheelStore.list()};}catch(err){return {ok:false,error:err.message};}});ipcMain.handle('wheel-download',async(e,id)=>{if(!trustedManager(e))return {ok:false,error:'非当前管理页面'};try{return await wheelStore.install(id);}catch(err){return {ok:false,error:err.message};}});
  function writeLayout(input){try{const value=require('./layout.js').clean({...input,stage:desktopScene(settings(),selectedDisplay())}),target=path.join(dataRoot,'assets','layout.json');fs.writeFileSync(target+'.tmp',JSON.stringify(value,null,2));fs.renameSync(target+'.tmp',target);return {ok:true};}catch(err){return {ok:false,error:String(err.message)};}}
  ipcMain.handle('layout-save',(e,input)=>trustedManager(e)?writeLayout(input):{ok:false,error:'非当前管理页面'});ipcMain.on('layout-save-sync',(e,input)=>{e.returnValue=trustedManager(e)?writeLayout(input):{ok:false,error:'非当前管理页面'};});ipcMain.on('edit-finish',e=>{if(trustedManager(e))closeManager();});ipcMain.on('manager-open',(e,page)=>{if(trustedHost(e))openManager(page);});
  for(const binding of shortcutBindings){
   try{binding.accelerator=configuredShortcut(settings(),binding);}
   catch{binding.accelerator=binding.defaultKey;}
  }
  restoreShortcuts();shortcutReady=true;
  trayController=createDesktopTray({Tray,nativeImage,root,tooltipSuffix:editShortcutTooltip(),onChange:persistStatus});tray=trayController.tray;tray.on('click',()=>{void openManager('overview');});refreshTrayMenu();
  componentService=createComponentService({root:dataRoot,beforeApply:async()=>{const target=manager;if(!target||target.isDestroyed())return true;return await target.webContents.executeJavaScript('window.OverlayManager?.prepareUpdate()')===true;},reloadHud:reloadComponentHud});
  updateService=createUpdateService({root,dataRoot,request:createElectronRequest(net),onState:state=>{trayController?.setUpdateAvailable(state.verified&&state.available);refreshTrayMenu();if(manager&&!manager.isDestroyed())manager.webContents.send('updates-state',state);},beforeApply:async()=>{const target=manager;if(!target||target.isDestroyed())return true;return await target.webContents.executeJavaScript('window.OverlayManager?.prepareUpdate()')===true;},applyModules:async expectedRevision=>reloadComponentHud(expectedRevision),installSetup:async(file,attempt,onExit)=>{await new Promise((resolve,reject)=>{const child=spawn(file,['--quiet','--update','--root',root,'--restart','--attempt-id',attempt.attemptId],{detached:true,stdio:'ignore',windowsHide:true});child.once('error',reject);child.once('exit',code=>onExit(code));child.once('spawn',()=>{child.unref();resolve();});});}});
  updateStartup=setTimeout(()=>{void updateService.check().catch(reportError);},15000);updateTimer=setInterval(()=>{void updateService.check().catch(reportError);},6*60*60*1000);
  const displayChanged=()=>{syncDisplays(true);apply();};
  for(const event of ['display-added','display-removed','display-metrics-changed']){
   screen.on(event,displayChanged);unwatch.push(()=>screen.removeListener(event,displayChanged));
  }
  unwatch.push(watchFiles(path.dirname(config),[path.basename(config)],()=>readSettings(),reportError));
  unwatch.push(watchFiles(path.dirname(controlFile),[path.basename(controlFile)],readControl,reportError));
  const isSource=file=>/\.(js|css|html)$/i.test(file)&&!file.startsWith('desktop-')&&file!=='tray-wheel-icon.js';
  unwatch.push(watchFiles(root,fs.readdirSync(root).filter(isSource),requestReload,reportError,isSource));
  const assets=path.join(root,'assets'),dataAssets=path.join(dataRoot,'assets');
  const isAsset=file=>/\.(js|css|html|png|svg|json)$/i.test(file);
  unwatch.push(watchFiles(assets,fs.readdirSync(assets).filter(isAsset),requestReload,reportError,isAsset));
  unwatch.push(watchFiles(dataAssets,['layout.json'],publishLayoutChange,reportError));
  for(const folder of ['materials','wheel-packs']){
   const directory=path.join(folder==='wheel-packs'?dataAssets:assets,folder);
   const files=fs.existsSync(directory)?fs.readdirSync(directory).filter(isAsset):[];
   if(folder==='wheel-packs')for(const {id} of wheelCatalog)files.push(id+'.json');
   unwatch.push(watchFiles(directory,files,filesChanged=>{
    if(folder==='materials'){requestReload();return;}
    const ids=filesChanged.filter(file=>file.endsWith('.json')).map(file=>file.slice(0,-5));
    if(!ids.length)return;
    for(const id of ids)pendingPackIds.add(id);
    obsRevision++;publishObsState();publishWheelResources();
   },reportError,isAsset));
  }
  apply();publishLayoutChange();publishObsState();
  let autoDisplay=selectedDisplay().id;
  // Preserve “automatic: mouse display”. This timer reads only cursor/display
  // metadata; no files, subprocesses or window work unless the target changes.
  timer=setInterval(()=>{
   if(quitting||settings().monitor>0||manager&&!manager.isDestroyed())return;
   const id=selectedDisplay().id;
   if(id!==autoDisplay){autoDisplay=id;apply();}
  },300);

 });
 app.on('before-quit',event=>{
  if(manager&&!manager.isDestroyed()){event.preventDefault();closeManager(true);return;}
  if(closingHudLayer){event.preventDefault();return;}
  const stopped=hudLayer?.dispose();
  if(stopped){
   event.preventDefault();closingHudLayer=true;
   void stopped.then(()=>{closingHudLayer=false;app.quit();});
   return;
  }
  allowHudClose=true;
 });
 app.on('will-quit',()=>{finishShutdownRequest('exiting');quitting=true;if(fh6Handoff)finishFh6Handoff(fh6Handoff,'切换已取消。');fh6Capture.dispose();clearTimeout(updateStartup);clearInterval(updateTimer);updateService?.dispose();componentService?.dispose();vr.dispose();clearInterval(timer);clearTimeout(reloadTimer);clearTimeout(configRetry);clearTimeout(obsStateRetry);clearTimeout(persistTimer);for(const stop of unwatch)stop();displays?.dispose();trayController?.dispose();globalShortcut.unregisterAll();});app.on('window-all-closed',()=>{clearInterval(timer);app.quit();});
}
