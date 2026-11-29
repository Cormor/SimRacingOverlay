'use strict';
// Observed longitudinal response under comparable inputs, not a tyre peak estimate.
(function(root){
 const finite=Number.isFinite;
 const HISTORY_MS=240,EDGE_MS=55;
 // Four producer samples are needed at the slower supported cadence.
 const VEHICLE_HISTORY_MS=450,VEHICLE_GAP_MS=150,VEHICLE_EDGE_MS=50;
 const VEHICLE_STABILITY=[['steer',.10],['lateral',.10],['vertical',.20],['yawRate',.10],['pitchRate',.13]];
 const spread=values=>Math.max(...values)-Math.min(...values);
 const mean=(rows,key)=>rows.reduce((total,row)=>total+row[key],0)/rows.length;

 function sample(g,unloaded,direction,time,input){
  let mask=0,slip=0,force=0,load=0,sideSlip=0,complete=true;
  for(let i=0;i<4;i++){
   const w=g.wheels[i];
   if(unloaded[i]||w.contact===false||w.grounded===false)continue;
   mask|=1<<i;
   if(finite(w.ratio)&&finite(w.load)&&w.load>=400)slip=Math.max(slip,direction*w.ratio);
   if(!finite(w.fx)||!finite(w.load)||w.load<=0||!finite(w.angle)){complete=false;continue;}
   force+=direction*w.fx;
   load+=w.load;
   sideSlip+=Math.abs(w.angle)*w.load;
  }
  return {time,input,mask,slip,force,load,sideSlip:load>0?sideSlip/load:0,
   comparable:complete&&load>0,mu:load>0?force/load:0};
 }

 function forceResponse(rows){
  const first=rows[0],last=rows.at(-1);
  if(last.time-first.time<150)return null;
  const early=rows.filter(row=>row.time-first.time<=EDGE_MS);
  const late=rows.filter(row=>last.time-row.time<=EDGE_MS);
  if(early.length<2||late.length<2||!rows.every(row=>row.comparable))return null;
  const fromSlip=mean(early,'slip'),toSlip=mean(late,'slip');
  if(toSlip<.06||toSlip-fromSlip<.018||mean(late,'input')<mean(early,'input')-.04)return null;
  const loadFrom=mean(early,'load');
  if(Math.abs(mean(late,'load')-loadFrom)>.15*loadFrom||Math.abs(mean(late,'sideSlip')-mean(early,'sideSlip'))>.035)return null;
  const forceFrom=mean(early,'force'),forceTo=mean(late,'force');
  if(forceFrom<100)return null;
  const muFrom=mean(early,'mu'),deltaMu=mean(late,'mu')-muFrom,deltaForce=forceTo-forceFrom;
  const forceBand=Math.max(50,.06*forceFrom),muBand=Math.max(.012,.06*muFrom);
  if(deltaForce>forceBand&&deltaMu>muBand)return 'green';
  if(deltaForce< -forceBand&&deltaMu< -muBand)return 'red';
  if(toSlip>=.10&&Math.abs(deltaForce)<=forceBand&&Math.abs(deltaMu)<=muBand)return 'yellow';
  return null;
 }

 function vehicleSample(g,unloaded,direction,time,input){
  const [side,,forward]=g.localVelocity||[];
  const [lateral,vertical,longitudinal]=g.accG||[];
  const pitchRate=g.angularVelocity?.[0],yawRate=g.yawRate;
  const steer=g.steerInput, speed=g.speedKmh/3.6;
  if(g.available!==true||g.paused===true||g.inMenu===true||g.sampleTimeKind!=='producer-session'||
    ![side,forward,lateral,vertical,longitudinal,pitchRate,yawRate,steer,speed].every(finite)||
    forward<=0||Math.abs(Math.atan2(side,forward))>.08||Math.abs(steer)>.25||
    Math.abs(lateral)>.25||Math.abs(yawRate)>.25||Math.abs(pitchRate)>.2||
    !finite(g.handbrake)||g.handbrake>.02||!finite(g.clutch)||g.clutch>.1||
    g.statuses?.absActive===true||g.statuses?.tcActive===true||g.statuses?.escActive===true||
    direction>0&&finite(g.maxRpm)&&g.rpm>=g.maxRpm*.96)return null;
  const slips=g.wheels.map((wheel,index)=>{
   const slip=wheel.normalizedSlip?.longitudinal;
   if(unloaded[index]||wheel.contact===false||wheel.grounded===false||
     wheel.onRumbleStrip===true||wheel.onLooseSurface===true||
     !finite(wheel.suspensionTravelRaw)||wheel.suspensionTravelRaw<=0||!finite(slip))return null;
   return Math.max(0,slip*direction);
  });
  // Losing a wheel changes the force balance of the chassis; discard that window.
  if(slips.some(slip=>slip===null))return null;
  return {time,input,speed,direction,longitudinal:direction*longitudinal*9.80665,
   lateral,vertical,steer,yawRate,pitchRate,slips};
 }

 function stablePitch(rows){
  let pitch=0,low=0,high=0;
  for(let i=1;i<rows.length;i++){
   const a=rows[i-1],b=rows[i];
   pitch+=(a.pitchRate+b.pitchRate)/2*(b.time-a.time)/1000;
   low=Math.min(low,pitch);high=Math.max(high,pitch);
  }
  // Keep changing gravity projection (< g * 0.025 rad) below the speed-response band.
  return high-low<=.025;
 }

 function vehicleResponse(rows){
  if(rows.length<4)return null;
  const first=rows[0],last=rows.at(-1);
  if(last.time-first.time<150||!stablePitch(rows)||VEHICLE_STABILITY.some(([field,limit])=>spread(rows.map(row=>row[field]))>limit))return null;
  const endOfEarly=rows.find(row=>row.time-first.time>=VEHICLE_EDGE_MS);
  const startOfLate=rows.findLast(row=>last.time-row.time>=VEHICLE_EDGE_MS);
  if(!endOfEarly||!startOfLate||endOfEarly.time>=startOfLate.time)return null;
  const early=[first,endOfEarly],late=[startOfLate,last];
  if(rows.some(row=>row.input<first.input-.04)||mean(late,'input')<mean(early,'input')-.04)return null;
  // Compare slip growth at the same wheel, never across the two axles.
  let growingSlip=0;
  for(let index=0;index<first.slips.length;index++){
   const from=(early[0].slips[index]+early[1].slips[index])/2,to=(late[0].slips[index]+late[1].slips[index])/2;
   if(to-from>=.12)growingSlip=Math.max(growingSlip,to);
  }
  if(growingSlip<.30)return null;
  const acceleration=pair=>{
   const [a,b]=pair,dt=(b.time-a.time)/1000;
   return (b.speed-a.speed)/dt*b.direction;
  };
  const before=acceleration(early),after=acceleration(late);
  const sensedBefore=mean(early,'longitudinal'),sensedAfter=mean(late,'longitudinal');
  // Compare the change with measured body acceleration as independent
  // corroboration. It need not equal the speed derivative (e.g. on a grade).
  if(!finite(before)||!finite(after)||before<.35||after<-.2||sensedBefore<.20)return null;
  const change=after-before,sensedChange=sensedAfter-sensedBefore;
  const band=Math.max(.45,before*.10);
  if(change>band&&sensedChange>.20)return 'green';
  if(change< -band&&sensedChange< -.20)return 'red';
  if(growingSlip>=1&&Math.abs(change)<=band&&Math.abs(sensedChange)<=.20)return 'yellow';
  return null;
 }

 class Observer {
  constructor({severeSlip=true}={}){this.severeSlip=severeSlip;this.reset();}
  reset(){this.rows=[];this.vehicleRows=[];this.key=null;this.highSince=null;this.result=null;}
  update(s,unloaded,now){
   const g=s.game,time=g.sampleTime;
   const drive=g.gas>=.10&&finite(g.brake)&&g.brake<.05;
   const brake=g.brake>=.10&&finite(g.gas)&&g.gas<.05;
   const normalizedForce=g.capabilities?.longitudinalForceConvention==='wheel-forward-positive';
   // The force/slip sign pairing for this shared-memory adapter was checked on two ACR recordings.
   const observedACR=g.source==='acpmf_physics'&&g.capabilities?.forces===true&&g.capabilities?.slipRatio===true;
   const comparableForce=normalizedForce||observedACR;
   const reportedSlip=this.severeSlip&&g.capabilities?.normalizedSlip===true&&g.localVelocity?.[2]>0&&finite(g.speedKmh);
   if((!drive&&!brake)||(!comparableForce&&!reportedSlip)||!finite(time)||!finite(now)||
     !Number.isInteger(g.gear)||g.gear<=0||g.speedKmh<12||g.localVelocity?.[2]<0||s.handbrake>1){
    this.reset();return null;
   }
   const direction=drive?1:-1,input=drive?g.gas:g.brake;
   const row=sample(g,unloaded,direction,time,input);
   const key=JSON.stringify([g.source,g.carModel,g.vehicleIdentity,g.streamEpoch,g.gear,drive,row.mask]);
   const prior=this.rows.at(-1);
   if(key!==this.key||prior&&(time<prior.time||time-prior.time>(reportedSlip&&!comparableForce?VEHICLE_GAP_MS:HISTORY_MS))){this.reset();this.key=key;}
   else if(prior&&time===prior.time)return this.result;
   this.rows=this.rows.filter(old=>time-old.time<=HISTORY_MS).slice(-63);
   this.rows.push(row);
   if(reportedSlip&&!comparableForce){
    const vehicle=vehicleSample(g,unloaded,direction,time,input);
    if(vehicle){
     this.vehicleRows=this.vehicleRows.filter(old=>time-old.time<=VEHICLE_HISTORY_MS).slice(-63);
     this.vehicleRows.push(vehicle);
    }else this.vehicleRows=[];
   }else this.vehicleRows=[];
   const highSlip=comparableForce?row.slip>=(drive?.45:.65):g.wheels?.some((w,index)=>{
    const value=w.normalizedSlip?.longitudinal;
    return !unloaded[index]&&w.contact!==false&&w.grounded!==false&&finite(w.suspensionTravelRaw)&&w.suspensionTravelRaw>0&&finite(value)&&(drive?value>1:value< -1);
   });
   this.highSince=highSlip?this.highSince??time:null;
   // A severe-slip symptom can raise yellow on its own, never red.
   const response=comparableForce?forceResponse(this.rows):vehicleResponse(this.vehicleRows);
   const state=response??(this.severeSlip&&this.highSince!==null&&time-this.highSince>=80?'yellow':null);
   this.result=state?{pedal:drive?'drive':'brake',state,observedAt:now,evidence:response?(comparableForce?'force-response':'vehicle-response-estimate'):'sustained-slip'}:null;
   return this.result;
  }
 }
 const api={Observer};
 if(typeof module!=='undefined'&&module.exports)module.exports=api;
 else root.PedalTraction=api;
})(typeof globalThis!=='undefined'?globalThis:this);
