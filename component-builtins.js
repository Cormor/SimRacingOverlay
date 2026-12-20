'use strict';
(function(root){
 function install(R,PedalTraction){
  const contract='pedal-traction.v1',provides=['signal','duration','event'];
  for(const [id,label]of [['throttle','油门响应指示'],['brake','刹车响应指示']])R.register('component',{id,label,version:'1.0.0',contract,defaults:{algorithm:'pedal.observed-response',presentation:'pedal.outline',animation:'motion.none',theme:'palette.telemetry'}});
  const names={green:'response-increasing',red:'response-decreasing',yellow:'response-plateau'};
  for(const strict of [false,true])R.register('algorithm',{
   id:strict?'pedal.force-response':'pedal.observed-response',version:'1.0.0',contract,
   label:strict?'仅轮胎力响应':'轮胎响应观察',
   description:strict?'只在有明确轮胎受力变化时亮边框，适合只要纯物理力提示的玩家。':'综合轮胎受力、车身加速响应和持续打滑状态，绿色表示抓地还在涨，黄色持平/持续打滑，红色表示踩过头。',
   summary:strict?'只在有明确轮胎受力变化时亮边框，持续打滑不会单独亮黄灯。':'综合轮胎受力、车身加减速和持续打滑状态：绿=还有抓地，黄=接近极限或持续滑移，红=踩过头。',
   detail:strict
    ?'仅消费具备可比轮胎纵向力 Fx 与滑移率 κ 的数据（时间窗 150–240 ms，载荷变化 ≤15%，侧滑变化 ≤0.035 rad）。\n公式：μ = Σ(d·Fx) / ΣFz；当 Δκ ≥ 0.018 且 κ_late ≥ 0.06：\n• 绿（响应增加）：ΔF > max(50 N, 6%·F₀) 且 Δμ > max(0.012, 6%·μ₀)\n• 红（响应下降）：ΔF < -band 且 Δμ < -band\n• 黄（响应平台）：κ_late ≥ 0.10 且 |ΔF|, |Δμ| ≤ band\n停用“持续严重滑移独立亮黄”分支。'
    :'在有纵向力时使用与“仅轮胎力响应”相同的力-滑移增量检验（μ = Σ(d·Fx)/ΣFz）；无力传感器但具备归一化纵滑（如 FH6）时，在 150–450 ms 稳定直行窗内对比速度导数 a = d·Δv/Δt 与实测纵向加速度 a_long 的变化。\n若纵滑持续超限 ≥80 ms（驱动 κ≥0.45 / 制动 κ≥0.65 或 |s_long|>1）仍未形成斜率，则单独提示黄色持续滑移。',
   requires:strict?['telemetry.longitudinal-force','telemetry.slip-ratio']:[],provides:[...provides,'force-response',...(strict?[]:['vehicle-response-estimate','sustained-slip-symptom'])],
   create:({component})=>{
    const observer=strict?new PedalTraction.Observer({severeSlip:false}):null;let signal=null,since=null;
    return {update:({state,unloaded,now,baseline})=>{
     const cue=strict?observer.update(state,unloaded,now):baseline;
     if(!cue||cue.pedal!==(component==='throttle'?'drive':'brake')){signal=null;since=null;return {contract,status:'unavailable',signal:null,reason:'no-comparable-response'};}
     const next=cue.evidence==='sustained-slip'?'sustained-slip':names[cue.state];if(signal!==next||since===null){signal=next;since=cue.observedAt;}
     return {contract,status:'available',signal,observedAt:cue.observedAt,validUntil:cue.observedAt+240,eventId:cue.pedal+':'+since+':'+signal,evidence:cue.evidence||'force-response'};
    },reset:()=>{observer?.reset();signal=null;since=null;}};
   }
  });
  const colors={'response-increasing':'#66f0c3','response-plateau':'#ffc34e','response-decreasing':'#ff183c','sustained-slip':'#ffc34e'};
  R.register('theme',{id:'palette.telemetry',version:'1.0.0',label:'标准',family:'standard',description:'保留当前轨道与绿、黄、红提示色。',contract,tokens:{mode:'standard',colors,track:'#20252de0',inactive:'#07090d',lineWidth:6}});
  R.register('theme',{id:'palette.platinum',version:'1.0.0',label:'白金轨道',family:'standard',description:'明亮轨道边缘，保留绿、黄、红提示色。',contract,tokens:{mode:'standard',colors,track:'#29313be0',inactive:'#a8b6c8',lineWidth:6}});
  R.register('animation',{id:'motion.none',version:'1.0.0',label:'默认',description:'随输入与响应即时更新。',fixed:true,contract,requires:['signal'],create:()=>({sample:()=>({opacity:1,glow:0,nextAt:null})})});
  R.register('animation',{id:'motion.pulse',version:'1.0.0',label:'默认',description:'随输入与响应即时更新。',deprecated:true,replacement:'motion.none',fixed:true,contract,requires:['signal','duration'],create:()=>({sample:()=>({opacity:1,glow:0,nextAt:null})})});
  function outline({ctx,geometry:g,semantic,motion,tokens,scale}){
   const active=semantic.status==='available',color=active?tokens.colors[semantic.signal]:tokens.inactive;
   ctx.save();ctx.lineJoin='round';ctx.lineWidth=6;ctx.strokeStyle=color||tokens.inactive;ctx.globalAlpha=active?motion.opacity:1;
   if(active){ctx.shadowColor=color;ctx.shadowBlur=motion.glow*(scale||1);}
   ctx.beginPath();ctx.roundRect(g.x-g.w/2,g.y,g.w,g.h,12);ctx.stroke();ctx.restore();
  }
  R.register('presentation',{id:'pedal.outline',version:'1.0.0',label:'整体边框',contract,requires:['signal'],draw:outline});
  R.register('presentation',{id:'pedal.signal',version:'1.0.0',label:'侧向信号条',description:'踏板数值与填充保持即时；响应以组件内侧细条显示。',contract,requires:['signal'],draw:context=>{
   const {ctx,geometry:g,semantic,motion,tokens,scale}=context;
   outline({...context,semantic:{status:'unavailable'}});if(semantic.status!=='available')return;
   ctx.save();ctx.globalAlpha=motion.opacity;ctx.fillStyle=tokens.colors[semantic.signal];ctx.shadowColor=ctx.fillStyle;ctx.shadowBlur=motion.glow*(scale||1);
   ctx.beginPath();ctx.roundRect(g.x-g.w/2+7,g.y+8,5,g.h-16,2.5);ctx.fill();ctx.restore();
  }});
  const accessible=[
   ['protan','红色辨识困难（Protan）','#74c8ff','#ffd27a','#f6b7e3'],
   ['deutan','绿色辨识困难（Deutan）','#8ccbff','#ffe08a','#ffabe1'],
   ['tritan','蓝黄色辨识困难（Tritan）','#72d6a4','#ffb8cc','#ffffff'],
   ['contrast','高对比','#ffffff','#ffff00','#ffffff']
  ];
  for(const [type,label,normal,caution,danger]of accessible){const tokens={mode:type,surface:type==='contrast'?'#000000':'#191b1d',text:type==='contrast'?'#ffffff':'#f4f1e8',muted:'#c8c8c8',boundary:type==='contrast'?'#ffffff':'#c8c8c8',normal,caution,danger,colors:{'response-increasing':normal,'response-plateau':caution,'response-decreasing':danger,'sustained-slip':caution},track:type==='contrast'?'#000000':'#191b1d',inactive:type==='contrast'?'#ffffff':'#c8c8c8',lineWidth:type==='contrast'?7:6};
   for(const [prefix,kind]of [['palette.',contract],['hud.palette.','hud-display.v1']])R.register('theme',{id:prefix+(type==='contrast'?'contrast':'cvd-'+type),version:'1.0.0',label,family:type==='contrast'?'contrast':'colorblind',type:type==='contrast'?null:type,description:type==='contrast'?'使用高对比颜色。文字底色与标记可在“辅助”中开启。':'使用适合所选色弱类型的颜色。文字与标记可在“辅助”中开启。',contract:kind,tokens});
  }
  R.register('presentation',{id:'pedal.segmented',version:'1.0.0',label:'分段响应边框',description:'分段轮廓与响应标记，踏板填充即时跟随输入。',contract,requires:['signal'],draw:context=>{context.ctx.save();context.ctx.setLineDash([10,6]);outline(context);context.ctx.restore();responseTag(context);}});

  const hostDetails={
   wheel:['直接显示方向盘转角与实体按键灯效，硬件输入优先。','硬件 DirectInput 转角优先；无硬件转角时使用游戏转向输入映射（如 FH6 映射为 ±90°）。按键状态按当前盘面独立映射表点亮，不经滤波缓冲。'],
   slip:['直接显示对应车轮的纵向滑移率与锁死/卸载状态。','原生滑移率 κ 直接显示百分比；无原生 κ 时回退归一化纵滑或 SimHub 反馈。锁死判定要求真实制动、轮速近零且持续制动方向滑移；轮荷低于阈值或悬架满伸展时标记卸载。'],
   decel:['通过短时车速变化计算当前真实制动减速度（单位 g）。','在 40–100 ms（稀疏源支持 150 ms）生产者时间窗内对车速 v(t) 做最小二乘线性回归：\na_decel = -(Σ(t_i - t̄)(v_i - v̄)) / (Σ(t_i - t̄)² · g₀)，其中 g₀ = 9.80665 m/s²；仅在刹车 >5% 且车速 >5 km/h 时输出。'],
   handbrake:['实时显示手刹输入百分比，未拉起时自动隐藏。','优先读取 DirectInput 硬件手刹轴（0–100%），无绑定时回退游戏手刹通道，无平滑延迟。'],
   statuses:['点亮游戏真实回报的 ABS、TC、ESC 介入及车辆告警。','仅消费真实触发布尔位（absActive / tcActive / escActive / 告警位），短触发保持可视化锁存；绝不把辅助开启档位冒充为正在介入。'],
   flags:['实时解析 iRacing SDK 旗语位并给出中文含义。','按位解码 iRacing SessionFlags（黑旗/肉丸/蓝旗/黄旗/绿旗/白旗/方格旗等），按安全优先级排序输出最高级旗语。'],
   dashboard:['实时显示当前挡位、车速与转速换挡灯。','直接绑定当前权威遥测快照的 gear、speedKmh、rpm 与 maxRpm；短时缺样最多保持 1 秒最后有效显示值，换车或暂停立即清零。']
  };

  const components=[
   ['wheel','方向盘盘面','方向盘转角、按键与盘面。',null,hostDetails.wheel],
   ['slip0','左前轮滑移','左前轮滑移率与锁止状态。',null,hostDetails.slip],
   ['slip1','右前轮滑移','右前轮滑移率与锁止状态。',null,hostDetails.slip],
   ['slip2','左后轮滑移','左后轮滑移率与锁止状态。',null,hostDetails.slip],
   ['slip3','右后轮滑移','右后轮滑移率与锁止状态。',null,hostDetails.slip],
   ['frontResponse','左侧裕度 · 上前／下后','左侧前后轮响应与卸载状态。','lateral.hybrid',null],
   ['rearResponse','右侧裕度 · 上前／下后','右侧前后轮响应与卸载状态。','lateral.hybrid',null],
   ['frontLateral','前轴侧滑／估计侧偏角','前轴侧滑角；缺少原生值时显示估计。','lateral-angle.auto',null],
   ['rearLateral','后轴侧滑／估计侧偏角','后轴侧滑角；缺少原生值时显示估计。','lateral-angle.auto',null],
   ['handling','推头／甩尾／侧摆','推头、甩尾或侧摆提示。','handling.standard',null],
   ['decel','实际减速','减速度，单位g。',null,hostDetails.decel],
   ['handbrake','手刹','手刹输入百分比。',null,hostDetails.handbrake],
   ['statuses','ABS / TC / ESC','ABS、TC、ESC和车辆告警。',null,hostDetails.statuses],
   ['gBall','G 力球','当前横纵向加速度与本段历史峰值轮廓。','gball.dynamic',null],
   ['flags','iRacing 旗语与解释','旗语及对应说明。',null,hostDetails.flags],
   ['dashboard','独立仪表','档位、转速与速度。',null,hostDetails.dashboard]
  ];

  function hostSemantic(id,{state:s,assist={},displayAssist:shown,ball,now,online,sampleAt=now,latches={},waiting=false}){
   const a=shown||assist;
   const g=s.game||{},wheel=/^slip[0-3]$/.test(id)?Number(id.slice(4)):null;
   let summary='',active=false,known=online;
   if(id==='wheel'){known=online&&Number.isFinite(s.angle);summary=known?'转角 '+s.angle.toFixed(1)+'° · 按键 '+(s.buttons||[]).length:'转向未知';active=known&&Math.abs(s.angle)>.1;}
   else if(wheel!==null){const ratio=g.wheels?.[wheel]?.ratio;known=online&&Number.isFinite(ratio);summary=['左前','右前','左后','右后'][wheel]+' '+(known?(ratio*100).toFixed(0)+'%':'—')+(a.unloaded?.[wheel]?' · 卸载':'');active=known&&Math.abs(ratio)>.01;}
   else if(id==='frontLateral'||id==='rearLateral'){const front=id==='frontLateral',native=a.lateral?.[front?'front':'rear'],estimated=a.grip?.vehicleResponse?.[front?'slipAngleFront':'slipAngleRear'],value=Number.isFinite(native)?native:estimated;known=online&&a.fresh&&Number.isFinite(value);summary=(front?'前轴':'后轴')+' '+(known?value.toFixed(1)+'°'+(Number.isFinite(native)?'':' 估计'):'—');active=known&&Math.abs(value)>.1;}
   else if(id==='frontResponse'||id==='rearResponse'){const side=id==='frontResponse'?0:1,v=[a.lateralSlip?.[side],a.lateralSlip?.[side+2]],unloaded=[a.grip?.axles?.front?.unloadedSides?.[side],a.grip?.axles?.rear?.unloadedSides?.[side]];if(Number.isFinite(v[0])&&a.frontResponse)v[0]*=1-a.frontResponse.reduction;known=online&&a.fresh&&(v.some(Number.isFinite)||unloaded.some(Boolean));const label=i=>unloaded[i]?'卸载':Number.isFinite(v[i])?Math.round(v[i]*100)+'%':'—';summary='前 '+label(0)+' / 后 '+label(1)+(a.frontResponse?.evidenceExpired?' · 观测过期':'');active=known;}
   else if(id==='handling'){known=online&&a.fresh;summary=known?a.handling?.label||'无响应提示':'响应状态 —';active=known&&!!a.handling?.state;}
   else if(id==='decel'){known=online&&a.fresh&&Number.isFinite(a.decel);summary=known?a.decel.toFixed(2)+' g':'减速度 —';active=known;}
   else if(id==='handbrake'){known=online&&Number.isFinite(s.handbrake);summary=known?'手刹 '+Math.round(s.handbrake)+'%':'手刹 —';active=known&&s.handbrake>.5;}
   else if(id==='statuses'){const statuses={...g.statuses},fields=[['absActive','ABS'],['tcActive','TC'],['escActive','ESC'],['waterTempWarning','水温'],['oilPressureWarning','油压'],['fuelPressureWarning','油路'],['engineStalled','熄火'],['pitLimiterActive','限速']];for(const key of ['absActive','tcActive','escActive'])if(online&&now<(latches[key]||0))statuses[key]=true;known=online&&g.available===true&&g.paused!==true&&g.inMenu!==true&&(fields.some(([key])=>typeof statuses[key]==='boolean')||Number.isInteger(statuses.trackSurface));const labels=fields.filter(([key])=>statuses[key]===true).map(([,label])=>label);if(statuses.trackSurface===0)labels.push('离轨');summary=known?labels.slice(0,3).join(' / ')||'暂无触发':'辅助状态 —';active=known&&labels.length>0;}
   else if(id==='gBall'){known=online&&!!ball?.current;summary=known?'横 '+ball.current.lateral.toFixed(2)+' / 纵 '+ball.current.longitudinal.toFixed(2)+' g':'G —';active=known;}
   else if(id==='flags'){known=online&&!waiting&&g.available===true&&g.paused!==true&&g.inMenu!==true&&g.source==='iRacing-SDK'&&Number.isInteger(g.statuses?.sessionFlags);summary=known?(g.statuses.sessionFlags?'有旗语信号':'无旗语信号'):'旗语 —';active=known&&g.statuses.sessionFlags!==0;}
   else if(id==='dashboard'){known=online&&g.available===true;summary=known?(Number.isFinite(g.speedKmh)?Math.round(g.speedKmh):'—')+' km/h · '+(Number.isFinite(g.rpm)?Math.round(g.rpm):'—')+' RPM':'仪表 —';active=known;}
   return {contract:'hud-display.v1',status:known?'available':'unavailable',signal:active?'active':'neutral',summary,observedAt:sampleAt,validUntil:sampleAt+1000,eventId:id+':'+(active?'active':'neutral'),reason:known?null:'no-current-data'};
  }

  const componentParams={
   gBall:[
    {id:'contourSharpness',label:'轮廓外沿锐度',description:'0.00 最贴合实测边线，越大外沿星芒折角越深。',min:0,max:0.6,step:0.01,default:0.23,precision:2},
    {id:'contourDensity',label:'轮廓折角密度',description:'越高保留越多细腻次级折点，越低越偏大块主峰。',min:0.4,max:2.5,step:0.05,default:2.5,precision:2}
   ]
  };
  for(const [id,label,note,defaultAlgo,info]of components){
   const algoId=defaultAlgo||'host.'+id.toLowerCase();
   R.register('component',{id,label,version:'1.0.0',contract:'hud-display.v1',defaultLabels:{...(defaultAlgo?{}:{algorithm:'默认'}),presentation:'默认',animation:'默认'},defaults:{algorithm:algoId,presentation:'hud.standard',animation:'hud.motion.none',theme:'hud.palette.standard'},...(componentParams[id]?{params:componentParams[id]}:{})});
   if(!defaultAlgo){
    R.register('algorithm',{id:algoId,label:'默认',description:info?info[0]:note,summary:info?info[0]:note,detail:info?info[1]:note,version:'1.0.0',contract:'hud-display.v1',components:[id],execution:'host',fixed:true,requires:[],provides:['signal','duration','event','host-renderer'],create:()=>({update:input=>hostSemantic(id,input)})});
   }
  }

  // Multi-algorithm options: Lateral / Steering Margin (frontResponse & rearResponse)
  const lateralAlgos=[
   ['lateral.hybrid','混合响应（推荐）',
    '优先用游戏原生轮胎侧滑角，并叠加前轮增舵时的力响应扣减；缺少逐轮数据时自动切到车身运动学裕度（iRacing/FH6 可用）。',
    '1) 有原生侧滑角 α 时：R_slip = 1 - m(v)·(1 - exp(-(tan(α)/0.14)²))，前轮叠加增舵力响应折减 R_show = R_slip·(1 - reduction)。\n2) 无原生 α 时：优先取归一化横向滑移裕度，再回退车身运动学裕度：\n   R_front = clip(1 - max(a_y/a_ref, 0.7·steerUse) - 0.5·underRaw)，a_ref ∈ [8, 60] m/s² 自适应学习。\n3) 显示层施加非对称平滑（下降 τ=20 ms，回升 τ=55 ms）防颠簸跳变。'],
   ['lateral.slip-only','纯滑移状态',
    '只看当前轮胎侧滑程度（或车身降级裕度），不叠加前轴增舵力响应折减，条长变化最线性、最平稳。',
    '直接使用 R_slip = 1 - m(v)·(1 - exp(-(tan(α)/0.14)²))（缺原生 α 时回退车身运动学/归一化滑移裕度），停用 FrontSteeringResponse 的力响应扣减分支（reduction = 0）。适合偏好纯粹滑移角比例感的玩家。'],
   ['lateral.chassis-balance','车身平衡优先',
    '优先使用整车运动学前后轴裕度，让不同游戏（ACR / F1 / iRacing / FH6）的转向裕度手感更统一。',
    '当整车运动学模型（Chassis.Observer / SlipFeedbackObserver）可用时，优先输出其 frontRemaining / rearRemaining：\n• 前轴：R_front = clip(1 - max(|r_path|·v / a_ref, 0.7·|δ|/δ_max) - 0.5·underRaw)\n• 后轴：R_rear = clip(1 - max(oversteer, sway, 0.5·|β|/0.3))\n整车模型不可用时自动回退原生滑移角。']
  ];
  for(const [id,label,summary,detail]of lateralAlgos){
   R.register('algorithm',{id,label,description:summary,summary,detail,version:'1.0.0',contract:'hud-display.v1',components:['frontResponse','rearResponse'],execution:'host',requires:[],provides:['signal','duration','event','host-renderer'],create:({component})=>({update:input=>hostSemantic(component,input)})});
  }

  // Multi-algorithm options: Handling (understeer / oversteer / sway)
  const handlingAlgos=[
   ['handling.standard','标准防抖（推荐）',
    '平衡灵敏度与稳定性，加入进入/退出迟滞和 140 ms 最短保持，彻底消除路肩和临界点闪烁。',
    '车身路径：进入阈值 0.25 / 退出阈值 0.16（侧摆与四轮侧滑进入 0.35 / 退出 0.22）；\n原生滑移路径：进入 0.14 / 退出 0.08，轴差 > 0.08。\n触发后至少保持 140 ms，避免 60 Hz 边界抖动；反打救车期受 !pathReversed 门控保护。'],
   ['handling.sensitive','敏感预警',
    '更早提示前轮开始推头或车尾轻微外摆，适合练习循迹刹车和摸索弯道极限。',
    '降低触发与退出门槛：车身路径进入 0.16 / 退出 0.10（侧摆 0.24 / 0.14），原生路径进入 0.09 / 退出 0.05，最短保持 100 ms。更早暴露初期失衡。'],
   ['handling.conservative','仅明显失控',
    '只在出现较明显推头、甩尾或连续侧摆时才弹出提示，减少正常极限驾驶中的视觉干扰。',
    '提高触发与退出门槛：车身路径进入 0.38 / 退出 0.25（侧摆 0.48 / 0.30），原生路径进入 0.24 / 退出 0.14，最短保持 180 ms。']
  ];
  for(const [id,label,summary,detail]of handlingAlgos){
   R.register('algorithm',{id,label,description:summary,summary,detail,version:'1.0.0',contract:'hud-display.v1',components:['handling'],execution:'host',requires:[],provides:['signal','duration','event','host-renderer'],create:()=>({update:input=>hostSemantic('handling',input)})});
  }

  // Multi-algorithm options: Front / Rear Lateral Slip Angle
  const angleAlgos=[
   ['lateral-angle.auto','原生优先 · 自动估计',
    '游戏提供原生滑移角时直接显示；iRacing / FH6 等缺少原生角时自动显示估计侧偏角（带 F/R 标识）。',
    '1) 原生路径：按同轴载荷加权 α_axle = Σ(α_i·Fz_i)/ΣFz_i（缺载荷时等权）。\n2) 估计路径（自行车模型 / 归一化滑移校准）：\n   α_F = δ - atan2(v_y + a·r, v_x)，α_R = -atan2(v_y - b·r, v_x)\n显示层施加 τ=30 ms 轻度平滑减少尾数跳动。'],
   ['lateral-angle.native-only','仅原生测量',
    '只显示游戏直接回报的轮胎侧滑角，缺少原生数据时显示 “—”，不使用模型估计值。',
    '仅消费原生逐轮 w.angle 加权结果；当游戏未提供逐轮滑移角时直接输出未知（—），严格区分直接测量与模型推断。']
  ];
  for(const [id,label,summary,detail]of angleAlgos){
   R.register('algorithm',{id,label,description:summary,summary,detail,version:'1.0.0',contract:'hud-display.v1',components:['frontLateral','rearLateral'],execution:'host',requires:[],provides:['signal','duration','event','host-renderer'],create:({component})=>({update:input=>hostSemantic(component,input)})});
  }

  // Multi-algorithm options: G-Ball dynamic vs fixed scale
  const gballAlgos=[
   ['gball.dynamic','动态自适应（推荐）',
    '轻踩和松刹时圆点明显移动，持续重刹或过弯时接近盘沿。单帧有效峰值就能撑开轮廓，松刹后可对照当前点与历史峰值。',
    '外圈初始 1.2 g。最近 30 秒有效驾驶内，取至少持续 400 ms 的最高合 G 并留 18% 余量，目标范围 0.8–6.0 g。\n• 盘沿显示实际量程 S，升、降时间常数为 160 ms 和 6 s。点、峰值外轮廓和 0.5 g 刻度使用同一 asinh 径向曲线。\n• 超量程时点心沿受力方向贴边，保留实际 g 数字，单帧峰值也记入相应方向。超过 6 g 的有效冲击记入峰值，只暂停量程学习。'],
   ['gball.fixed-12','固定 1.2g（拉力/街车）',
    '量程固定在 1.2g 不缩放，适合砂石拉力、漂移与街车建立固定距离的肌肉记忆。',
    '固定量程 S = 1.2 g；加速度与 72 扇区包络线始终按 r = |a| / 1.2 映射，零缩放变化。'],
   ['gball.fixed-25','固定 2.5g（GT 房车）',
    '量程固定在 2.5g，适合 GT3 / GT4 / 杯赛等中高抓地力房车。',
    '固定量程 S = 2.5 g；加速度与 72 扇区包络线始终按 r = |a| / 2.5 映射。'],
   ['gball.fixed-50','固定 5.0g（原型/方程式）',
    '量程固定在 5.0g，适合 F1 / Super Formula / 原型车等高下压力赛车。',
    '固定量程 S = 5.0 g；加速度与 72 扇区包络线始终按 r = |a| / 5.0 映射。']
  ];
  for(const [id,label,summary,detail]of gballAlgos){
   R.register('algorithm',{id,label,description:summary,summary,detail,version:'1.0.0',contract:'hud-display.v1',components:['gBall'],execution:'host',requires:[],provides:['signal','duration','event','host-renderer'],create:()=>({update:input=>hostSemantic('gBall',input)})});
  }
  // Register deprecated host.* aliases inheriting their replacement's summary/detail so upgraded configs show dual explanations immediately.
  for(const [id,,note,defaultAlgo]of components){
   if(!defaultAlgo)continue;
   const target=R.get('algorithm',defaultAlgo);
   R.register('algorithm',{id:'host.'+id.toLowerCase(),label:'默认',description:target?.description||note,summary:target?.summary||note,detail:target?.detail||note,version:'1.0.0',contract:'hud-display.v1',components:[id],execution:'host',deprecated:true,replacement:defaultAlgo,requires:[],provides:['signal','duration','event','host-renderer'],create:()=>({update:input=>hostSemantic(id,input)})});
  }

  R.register('theme',{id:'hud.palette.standard',version:'1.0.0',label:'标准',family:'standard',contract:'hud-display.v1',tokens:{mode:'standard'}});
  for(const id of ['none','pulse','sweep'])R.register('animation',{id:'hud.motion.'+id,version:'1.0.0',label:'默认',description:'随数据即时更新。',fixed:true,...(id==='none'?{}:{deprecated:true,replacement:'hud.motion.none'}),contract:'hud-display.v1',requires:['signal','duration'],create:()=>({sample:()=>({opacity:1,glow:0,nextAt:null})})});
  for(const [id,label]of [['standard','默认'],['framed','仪表实底'],['labelled','带读数标注']])R.register('presentation',{id:'hud.'+id,version:'1.0.0',label,description:id==='standard'?'':id==='framed'?'为读数增加实色背景，保留原数值与单位。':'显示相关读数、轮位或状态名称。',contract:'hud-display.v1',requires:['host-renderer'],draw:context=>context.paintNative(id)});
  R.markBaseline();return R;
 }
 function responseTag({ctx,geometry:g,semantic,tokens,selection}){
  if(semantic.status!=='available')return;const label={'response-increasing':'响应↑','response-decreasing':'响应↓','response-plateau':'响应＝','sustained-slip':'持续滑移!'}[semantic.signal];if(!label)return;
  const y=g.y+g.h+68;ctx.save();ctx.font='600 19px "Microsoft YaHei UI",sans-serif';ctx.textAlign='center';ctx.textBaseline='middle';
  if(selection?.assistance==='contrast'){const w=ctx.measureText(label).width+8;ctx.fillStyle='#000000';ctx.fillRect(g.x-w/2,y-12,w,24);}
  ctx.lineWidth=3;ctx.strokeStyle='#101820';ctx.strokeText(label,g.x,y);ctx.fillStyle=selection?.assistance==='contrast'?'#ffffff':tokens.text||'#f4f1e8';ctx.fillText(label,g.x,y);ctx.restore();
 }
 if(typeof module!=='undefined'&&module.exports)module.exports={install,responseTag};else {root.ComponentBuiltins={install,responseTag};install(root.ComponentRuntime,root.PedalTraction);}
})(globalThis);
