'use strict';
// Bounded adaptive body kinematics with learned steering geometry and an
// observed-load display reference. Never fabricates per-wheel tyre forces.
(function(root){
 const finite=Number.isFinite,clip=(x,a=0,b=1)=>Math.max(a,Math.min(b,x));
 const smooth=x=>{x=clip(x);return x*x*(3-2*x);};
 function derivative(rows,key){
  if(rows.length<3||rows.at(-1).t-rows[0].t<40)return 0;
  const end=rows.at(-1).t,mt=rows.reduce((n,p)=>n+(p.t-end)/1000,0)/rows.length,my=rows.reduce((n,p)=>n+p[key],0)/rows.length;
  let tt=0,ty=0;for(const p of rows){const t=(p.t-end)/1000-mt;tt+=t*t;ty+=t*(p[key]-my);}return tt>1e-8?ty/tt:0;
 }
 function geometry(g){
  if(finite(g.roadWheelAngle)&&Math.abs(g.roadWheelAngle)<1.2&&finite(g.wheelbase)&&g.wheelbase>1&&g.wheelbase<6)return {angle:g.roadWheelAngle,wheelbase:g.wheelbase,source:'reported-road-wheel-geometry',confidence:1,uncertainty:.01};
  const p=g.vehicleGeometry;
  if(!finite(g.steeringWheelAngle)||!p||!finite(p.wheelbaseM)||p.wheelbaseM<1||p.wheelbaseM>6||!finite(p.steeringRatio)||p.steeringRatio<2||p.steeringRatio>60)return null;
  if(Math.abs(g.steeringWheelAngle/p.steeringRatio)>=1.2)return null;
  return {angle:g.steeringWheelAngle/p.steeringRatio,wheelbase:p.wheelbaseM,source:p.source||'reported-vehicle-geometry',confidence:finite(p.confidence)?clip(p.confidence):1,uncertainty:p.nominal?.08:.02};
 }
 class Observer {
  constructor(){this.reset();}
  reset(){this.resetTransient();this.aRef=14;this.aPeak=null;this.aySince=null;this.aRefAt=null;this.geoKey=null;this.k=null;}
  resetTransient(){this.rows=[];this.last=null;this.switches=[];this.lastResidualSign=0;this.lastSwitch=-Infinity;this.commandSign=0;this.turnStart=-Infinity;this.lastFront=null;this.frontAt=null;this.deficitSmooth=null;this.lastRear=null;this.rearAt=null;}
  missing(reason){return {available:false,frontRemaining:null,rearRemaining:null,understeer:0,oversteer:0,sway:0,confidence:0,reason,source:'neutral-vehicle-kinematics'};}
  update(g,now){
   const v=g.localVelocity,yaw=g.yawRate;
   if(!finite(now)||!g.available||g.paused===true||g.inMenu===true||!Array.isArray(v)||v.length!==3||!v.every(finite)||!finite(yaw)){
    this.resetTransient();return this.missing('missing-body-kinematics');
   }
   const speed=v[2];if(speed<5){this.resetTransient();return this.missing(speed<0?'reverse':'low-speed');}
   if(this.last&&(now<=this.last.t||now-this.last.t>250))this.resetTransient();
   const learnDt=this.last?Math.max(0,Math.min(100,now-this.last.t)):0;
   const beta=Math.atan2(v[0],speed),geo=geometry(g),steer=finite(g.steeringWheelAngle)?g.steeringWheelAngle:null;
   const p={t:now,v:speed,yaw,beta,curvature:yaw/speed,steer:steer??0};
   this.rows=this.rows.filter(p=>now-p.t<=120);this.rows.push(p);this.last=p;
   const span=now-this.rows[0].t,yawAccel=derivative(this.rows,'yaw'),curvatureRate=derivative(this.rows,'curvature'),betaRate=derivative(this.rows,'beta'),steerRate=derivative(this.rows,'steer');
   // The inertial velocity heading equals body heading + body sideslip.
   // Its rotation therefore follows r_path = r_body + beta_dot (right-positive).
   const pathYaw=yaw+betaRate,ratioK=this.k??35,neutralYaw=geo?speed/geo.wheelbase*Math.tan(geo.angle):finite(steer)?speed*steer/ratioK:null;
   const turnSign=Math.sign(neutralYaw||yaw),commanded=finite(neutralYaw)&&Math.abs(geo?geo.angle:(steer||0))>.00001;
   const commandSign=commanded?Math.sign(neutralYaw):0;if(commandSign!==this.commandSign){this.commandSign=commandSign;this.turnStart=now;}
   const aligned=commanded&&yaw*neutralYaw>=0;
   const observedTurn=Math.max(0,turnSign*yaw,turnSign*pathYaw);
   // During ordinary turn-in, currently measured positive curvature change is
   // evidence of ongoing realization, not a reason to wait for a plateau.
   // Longitudinal acceleration alone cannot supply curvature response.
   // Short bounded projection does not alter the raw yaw/slip measurements.
   const developing=Math.max(0,turnSign*curvatureRate)*speed*.1;
   const realized=commanded?clip((observedTurn+developing)/Math.abs(neutralYaw),0,2):null;
   const entering=now-this.turnStart<50&&Math.abs(yaw)<Math.abs(neutralYaw||0)*.3;
   const deficit=commanded&&span>=40&&!entering?Math.max(0,1-realized-(geo?.uncertainty||0)):0;
   // An absolute road-angle residual supplies the dimensional scale. A tiny
   // denominator must not turn a normal straight-line correction into full loss.
   const angleError=commanded&&geo?Math.max(0,Math.abs(geo.angle)-Math.atan(geo.wheelbase*(observedTurn+developing)/speed)):0;
   const errorWeight=geo?smooth(angleError/.035):1;
   // A large body-sideslip rate with the trajectory rotating against the
   // commanded direction is a rear/transient state, not evidence that the
   // front tyres have saturated. Judging front response there reports
   // "understeer" while the car is merely correcting or recovering.
   const pathReversed=commanded&&Math.abs(betaRate)>.1&&turnSign*pathYaw<-.01;
   // Normal tyre sideslip makes yaw lag the geometric neutral reference on
   // wide, low-curvature arcs, which is not front saturation. Judge front
   // response only when the trajectory curvature itself is meaningful; using
   // curvature (not yaw rate or speed) keeps this gate independent of
   // longitudinal acceleration and gear changes.
   const curvature=pathYaw/speed;
   // Runtime identification of ratio*wheelbase from steady cornering. iRacing's
   // car data is packed, so the program learns k=steer/curvature instead of
   // depending on a per-car table. A two-second time constant is independent
   // of packet rate; exp(-dt/tau) itself would almost replace k every frame.
   const kSample=Math.abs(steer||0)>.15&&Math.abs(curvature)>.003&&speed>8&&Math.abs(beta)<.12&&Math.abs(betaRate)<.4?Math.abs(steer)/Math.abs(curvature):null;
   if(!geo&&kSample!==null&&kSample>=15&&kSample<=80){if(this.k===null)this.k=kSample;else this.k+=(kSample-this.k)*(1-Math.exp(-learnDt/2000));}
   const loadGate=smooth((Math.abs(curvature)-.004)/.004);
   const underRaw=aligned&&span>=40&&!entering&&!pathReversed?smooth(Math.max(0,deficit-.06)/.42)*errorWeight*loadGate:0;
   // Steering margin from the current steering demand, not from a yaw-error
   // threshold. The geometric angle needed for the reference lateral load grows
   // with speed, so more steering at the same speed lowers the margin smoothly;
   // reaching that reference (or the measured lateral load) empties the rail.
   const ay=Math.abs(pathYaw)*speed;
   const id=g.vehicleIdentity;
   const geoKey=(id?String(id.carId)+':'+String(id.carPath):'')+'|'+(geo?String(geo.wheelbase)+':'+String(geo.source):'');
   if(this.geoKey!==geoKey){this.geoKey=geoKey;this.aRef=14;this.aPeak=null;this.aySince=null;this.aRefAt=null;this.k=null;}
   const refDt=this.aRefAt===null?16:Math.max(0,Math.min(100,now-this.aRefAt));
   const wheelNow=geo?Math.atan(geo.wheelbase*this.aRef/(speed*speed)):ratioK*this.aRef/(speed*speed);
   const steerNow=(geo?Math.abs(geo.angle):Math.abs(steer||0))/Math.max(wheelNow,1e-3);
   const vertical=Array.isArray(g.accG)&&finite(g.accG[1])?Math.abs(g.accG[1]-1):0;
   const active=ay>1.8&&speed>5&&vertical<.8&&(geo?steerNow>.75:steerNow>.6)&&Math.abs(beta)<.12&&Math.abs(betaRate)<.6;
   if(active){
    if(this.aySince===null)this.aySince=now;
    if(now-this.aySince>=120)this.aPeak=this.aPeak===null?ay:Math.max(this.aPeak*Math.exp(-refDt/15000),ay);
   }else this.aySince=null;
   const wet=Math.max(0,Math.min(1,(g.statuses?.trackWetness??0)/7));
   const wetFactor=1-.4*wet;
   // Measured aPeak already reflects current surface grip; apply wetFactor only to the prior.
   const target=this.aPeak===null?14*wetFactor:clip(this.aPeak*1.02,8.0,60);
   // Reference changes slowly and is rate-limited, so the bar moves smoothly
   // when the estimated grip changes instead of stepping.
   this.aRef+=clip(target-this.aRef,-1.2*refDt/1000,1.2*refDt/1000);
   this.aRefAt=now;
   const aRef=this.aRef;
   const wheelMax=geo?Math.atan(geo.wheelbase*aRef/(speed*speed)):ratioK*aRef/(speed*speed);
   const steerUse=(geo?Math.abs(geo.angle):Math.abs(steer||0))/Math.max(wheelMax,1e-3);
   const ayUse=ay/aRef;
   const margin=clip(1-Math.max(ayUse,steerUse*.7)-underRaw*.5);
   const priorFront=finite(this.lastFront)?this.lastFront:1;
   let frontRemaining=span>=20?margin:null;
   if(frontRemaining!==null){
    // Falling stays prompt; recovery is slower so the bar does not flicker.
    if(finite(this.lastFront)&&this.frontAt!==null){
     const dt2=now-this.frontAt;
     if(dt2>0&&dt2<100)frontRemaining=this.lastFront+Math.max(-8*dt2/1000,Math.min(5*dt2/1000,frontRemaining-this.lastFront));
    }
    this.lastFront=frontRemaining;this.frontAt=now;
   }
   const understeer=underRaw;
   const outward=Math.max(0,-Math.sign(yaw)*beta),outwardGrowth=Math.max(0,-Math.sign(yaw)*betaRate);
   const yawExcess=commanded&&aligned?Math.max(0,Math.abs(yaw)/Math.abs(neutralYaw)-1):0;
   // Rear loss is recognized from heading rotating away from the velocity
   // trajectory while outward sideslip grows; countersteer is not required.
   const divergence=Math.abs(yaw)>.06?clip(Math.max(0,Math.sign(yaw)*(yaw-pathYaw))/Math.max(.12,Math.abs(yaw))):0;
   const growingRear=span>=60?smooth(outward/.035)*Math.max(smooth(outwardGrowth/.12),smooth(divergence/.65)):0;
   const sustainedRear=span>=60?smooth(outward/.09)*Math.max(smooth(yawExcess/.4),smooth(Math.max(0,outward-.035)/.06)):0;
   const oversteer=clip(Math.max(growingRear,sustainedRear));
   const residual=neutralYaw===null?0:yaw-neutralYaw;
   if(now-this.lastSwitch>1600)this.lastResidualSign=0;
   const residualSign=Math.abs(residual)>.12&&Math.abs(beta)>.018&&Math.abs(betaRate)>.025?Math.sign(residual):0;
   if(residualSign&&residualSign!==this.lastResidualSign&&now-this.lastSwitch>=140){if(this.lastResidualSign)this.switches.push(now);this.lastResidualSign=residualSign;this.lastSwitch=now;}
   this.switches=this.switches.filter(t=>now-t<=1600);
   const sway=geo&&this.switches.length>=3?smooth(Math.abs(beta)/.06)*clip(this.switches.length/4):0;
   const rearUse=Math.max(oversteer,sway,Math.abs(beta)/.3*.5);
   let rearRemaining=span>=60?clip(1-rearUse):null;
   if(rearRemaining!==null){
    if(finite(this.lastRear)&&this.rearAt!==null){const dtR=now-this.rearAt;if(dtR>0&&dtR<100)rearRemaining=this.lastRear+Math.max(-8*dtR/1000,Math.min(5*dtR/1000,rearRemaining-this.lastRear));}
    this.lastRear=rearRemaining;this.rearAt=now;
   }
   const slipL=geo?geo.wheelbase:2.6,slipA=slipL*.5,slipB=slipL*.5;
   const slipDelta=geo?geo.angle:finite(steer)?steer*slipL/ratioK:0;
   const slipVy=v[0],slipVx=Math.max(.1,speed);
   const slipFront=speed>=5?clip((slipDelta-Math.atan2(slipVy+slipA*yaw,slipVx))*180/Math.PI,-45,45):null;
   const slipRear=speed>=5?clip((-Math.atan2(slipVy-slipB*yaw,slipVx))*180/Math.PI,-45,45):null;
   return {available:frontRemaining!==null||rearRemaining!==null,frontRemaining,rearRemaining,understeer,oversteer,sway,
    slipAngleFront:slipFront,slipAngleRear:slipRear,slipAngleSource:'bicycle-model-estimate',
    confidence:geo?.confidence||(this.k?.5:.35),reason:span<20?'kinematics-settling':geo?'current-neutral-yaw-balance':this.k?'learned-ratio-wheelbase':'learned-ratio-settling',source:'neutral-vehicle-kinematics',
    evidence:{beta,betaRate,yawRate:yaw,pathYawRate:pathYaw,yawAcceleration:yawAccel,curvatureRate,roadAngleError:angleError,angleErrorWeight:errorWeight,steer,steerRate,curvature:yaw/speed,neutralYawRate:neutralYaw,roadWheelAngle:geo?.angle??null,wheelbaseM:geo?.wheelbase??null,geometrySource:geo?.source??null,geometryUncertainty:geo?.uncertainty??null,realizedRatio:realized,steeringDeficit:deficit,rearDivergence:divergence,outwardSideslip:outward,speed,at:now,referenceLoad:aRef,peakLoad:this.aPeak,learnedRatioWheelbase:this.k}};
  }
 }
 const SLIP_FEEDBACK='normalized-tyre-slip';
 function fitCoefficients(rows,axis){
  // Fit the dimensionless lateral velocity in the car frame. In the low-slip
  // region tan(alpha) is linear in tyre feedback; yaw / forward speed has units 1/m.
  const predictors=row=>axis==='front'?[row.front,-row.curvature,row.steer]:[row.rear,row.curvature];
  const dimensions=axis==='front'?3:2;
  const matrix=Array.from({length:dimensions},()=>Array(dimensions+1).fill(0));
  for(const row of rows){
   const x=predictors(row);
   for(let i=0;i<dimensions;i++){
    for(let j=0;j<dimensions;j++)matrix[i][j]+=x[i]*x[j];
    matrix[i][dimensions]+=x[i]*row.sideslipTangent;
   }
  }
  for(let i=0;i<dimensions;i++){
   let pivot=i;
   for(let j=i+1;j<dimensions;j++)if(Math.abs(matrix[j][i])>Math.abs(matrix[pivot][i]))pivot=j;
   [matrix[i],matrix[pivot]]=[matrix[pivot],matrix[i]];
   const divisor=matrix[i][i];
   if(Math.abs(divisor)<1e-7)return null;
   matrix[i]=matrix[i].map(value=>value/divisor);
   for(let j=0;j<dimensions;j++)if(j!==i){
    const weight=matrix[j][i];
    matrix[j]=matrix[j].map((value,column)=>value-weight*matrix[i][column]);
   }
  }
  return matrix.map(row=>row[dimensions]);
 }
 function angleFit(rows,axis){
  const good=rows.filter(row=>finite(row[axis])&&Math.abs(row[axis])<=.6&&
   Math.abs(row.curvature)>.001&&Math.abs(row.sideslipTangent)<.12&&finite(row.steer));
  if(good.length<20||good.at(-1).t-good[0].t<1400)return null;
  const half=Math.floor(good.length/2),fit=fitCoefficients(good,axis);
  const bounds=values=>values&&values[0]<-.025&&values[0]>-.6&&values[1]>=.25&&values[1]<=3.5&&
   (axis!=='front'||values[2]>.04&&values[2]<1.6);
  if(!bounds(fit))return null;
  // Validate on a later turn segment as well as interleaved samples. Proxy
  // steering gain can vary with speed, so the validation applies to the
  // angular conversion, not to a purported immutable steering ratio.
  const validate=(training,held)=>{
   const candidate=fitCoefficients(training,axis);
   if(!bounds(candidate)||Math.abs(candidate[0]-fit[0])>Math.abs(fit[0])*.45)return false;
   return held.reduce((sum,row)=>{
    const predicted=candidate[0]*row[axis]+(axis==='front'?candidate[2]*row.steer-candidate[1]*row.curvature:candidate[1]*row.curvature);
    return sum+(predicted-row.sideslipTangent)**2;
   },0)/held.length<(.012)**2;
  };
  if(!validate(good.slice(0,half),good.slice(half))||
   !validate(good.filter((_,i)=>i%2===0),good.filter((_,i)=>i%2===1)))return null;
  return {slipScale:-fit[0],distance:fit[1],steerGain:fit[2]??null};
 }
 class SlipFeedbackObserver {
  constructor(){this.reset();}
  reset(){
   this.id=null;this.training=[];this.fits={front:null,rear:null};this.reference=null;this.lastFit=null;
   this.resetMotion();
  }
  resetMotion(){
   this.motion=[];this.result=null;this.last=null;this.cornerMargins=Array(4).fill(null);
   this.evidence={front:0,rear:0};this.sign=0;this.switches=[];
  }
  update(g,now,unloaded){
   const id=JSON.stringify([g.source,g.carModel,g.vehicleIdentity,g.streamEpoch]);
   if(id!==this.id){this.reset();this.id=id;}
   if(this.last&&now===this.last.t)return this.result;
   if(this.last&&(now<this.last.t||now-this.last.t>250))this.resetMotion();
   const wheels=g.wheels.map((wheel,i)=>unloaded[i]||wheel.contact===false||wheel.grounded===false||
    wheel.suspensionTravelRaw===0||!finite(wheel.normalizedSlip?.lateral)?null:wheel.normalizedSlip.lateral);
   const v=g.localVelocity,speed=v?.[2],yaw=g.yawRate,steer=g.steerInput;
   const roadSpeed=finite(g.speedKmh)?Math.abs(g.speedKmh)/3.6:null;
   const dt=this.last?now-this.last.t:0;
   this.cornerMargins=wheels.map((slip,i)=>{
    if(slip===null||roadSpeed===null)return null;
    // Data Out defines |lateral slip|=1 as the boundary of directional
    // grip. Longitudinal and combined slip never drive the lateral bar.
    const target=1-smooth(Math.abs(slip)*smooth(roadSpeed/3));
    const previous=this.cornerMargins[i];
    return previous===null?target:previous+clip(target-previous,-.012*dt,.006*dt);
   });
   const result={available:false,lateralRemaining:this.cornerMargins,understeer:0,oversteer:0,sway:0,
    slipAngleFront:null,slipAngleRear:null,confidence:0,source:SLIP_FEEDBACK};
   if(!finite(speed)||!finite(v[0])||speed<3||!finite(yaw)){
    const margins=this.cornerMargins;
    this.resetMotion();this.cornerMargins=margins;this.last={t:now};this.result=result;
    return result;
   }
   const meanAxle=start=>wheels[start]===null||wheels[start+1]===null?null:(wheels[start]+wheels[start+1])/2;
   const peakAxle=start=>wheels[start]===null||wheels[start+1]===null?null:Math.max(Math.abs(wheels[start]),Math.abs(wheels[start+1]));
   const row={t:now,beta:Math.atan2(v[0],speed),sideslipTangent:v[0]/speed,speed,yaw,curvature:yaw/speed,
    steer:finite(steer)&&Math.abs(steer)<=1?steer:null,front:meanAxle(0),rear:meanAxle(2)};
   this.last=row;this.motion=this.motion.filter(p=>now-p.t<=420);this.motion.push(row);
   const span=now-this.motion[0].t;
   const acceleration=g.accGFrame==='body'?g.accG:null;
   const motionYaw=acceleration?(speed*acceleration[0]-v[0]*acceleration[2])*9.80665/(speed**2+v[0]**2):null;
   const pathYaw=finite(motionYaw)?motionYaw:yaw+derivative(this.motion,'beta');
   const betaRate=pathYaw-yaw;
   const frontUse=peakAxle(0),rearUse=peakAxle(2),curvature=pathYaw/speed;
   const hb=finite(g.handbrake)?g.handbrake:0;
   const normal=frontUse!==null&&rearUse!==null&&frontUse<.55&&rearUse<.55&&Math.abs(betaRate)<.3&&hb<.1;
   if(normal&&row.steer!==null&&Math.abs(row.curvature)>.001){
    this.training=this.training.filter(sample=>now-sample.t<=45000).slice(-350);this.training.push(row);
   }
   if(this.lastFit===null||now-this.lastFit>=1000){
    this.lastFit=now;
    for(const axis of ['front','rear']){
     const fit=angleFit(this.training,axis);
     if(fit){
      const priorFit=this.fits[axis];
      if(priorFit){
       for(const key of ['slipScale','distance','steerGain'])
        if(finite(fit[key]))fit[key]=priorFit[key]+(fit[key]-priorFit[key])*.3;
      }
      this.fits[axis]=fit;
     }
    }
    const steady=this.training.filter(p=>p.speed>=5&&Math.abs(p.steer)>=.04&&Math.abs(p.front??1)<.3&&Math.abs(p.rear??1)<.3&&p.steer*p.curvature>0);
    if(steady.length>=12){
     const gains=steady.map(p=>p.curvature/p.steer).sort((a,b)=>a-b),mid=gains[Math.floor(gains.length/2)];
     if(gains[Math.ceil(gains.length*.75)]-gains[Math.floor(gains.length*.25)]<mid*.8)
     this.reference=this.reference===null?mid:this.reference+(mid-this.reference)*.3;
    }
   }
   for(const [axis,slip] of [['front',row.front],['rear',row.rear]]){
    const fit=this.fits[axis];
    const front=axis==='front';
    if(!fit||!finite(slip)||front&&row.steer===null)continue;
    const smallAngle=Math.atan(fit.slipScale*slip);
    // At large slip use the observed motion at the axle rather than
    // extrapolating the small-slip calibration beyond its fitted region.
    const axleHeading=front?Math.atan(fit.steerGain*row.steer):0;
    const motionAngle=axleHeading-Math.atan2(v[0]+(front?1:-1)*fit.distance*yaw,speed);
    const largeSlipWeight=smooth((Math.abs(slip)-.45)/.35);
    const estimate=smallAngle+(motionAngle-smallAngle)*largeSlipWeight;
    result[front?'slipAngleFront':'slipAngleRear']=clip(estimate*180/Math.PI,-45,45);
   }
   const commanded=row.steer!==null&&Math.abs(row.steer)>.05,turn=Math.sign(row.steer??0);
   const prior=this.motion.filter(p=>now-p.t>=80).at(-1);
   const steerRising=prior&&turn*prior.steer>0&&Math.abs(row.steer)>=Math.abs(prior.steer)-.02;
   const fitFront=this.fits.front,fitRear=this.fits.rear;
   const gain=fitFront&&fitRear?fitFront.steerGain/(fitFront.distance+fitRear.distance):this.reference;
   const expected=commanded&&gain?gain*Math.abs(row.steer):null;
   // The rear is diverging when heading rotates into the turn while the
   // velocity points increasingly outward. It is still valid with countersteer.
   const outward=Math.max(0,-Math.sign(yaw)*row.beta);
   const rear=span>=100?smooth(outward/.075)*Math.max(smooth(-Math.sign(yaw)*betaRate/.16),smooth(rearUse)):0;
   const front=span>=100&&steerRising&&expected&&turn*curvature>.0015&&frontUse!==null&&rearUse!==null&&frontUse>rearUse?
    smooth((frontUse-.6)/.4)*smooth((1-turn*curvature/expected)/.6):0;
   if(frontUse===null||rearUse===null)this.evidence.front=0;
   else this.evidence.front+=clip(front-this.evidence.front,-.008*dt,.008*dt);
   if(rearUse===null)this.evidence.rear=0;
   else this.evidence.rear+=clip(rear-this.evidence.rear,-.008*dt,.008*dt);
   if(this.evidence.front>0)result.lateralRemaining=result.lateralRemaining.map((remaining,i)=>
    i<2&&finite(remaining)?remaining*(1-this.evidence.front):remaining);
   const side=Math.abs(row.beta)>.015&&Math.abs(betaRate)>.12&&rearUse>.4?Math.sign(betaRate):0;
   this.switches=this.switches.filter(t=>now-t<=1600);
   if(side&&side!==this.sign){
    if(this.sign&&now-(this.switches.at(-1)??-Infinity)>=140)this.switches.push(now);
    this.sign=side;
   }
   const sway=this.switches.length>=3&&rearUse>.4?smooth(Math.abs(row.beta)/.06)*smooth(rearUse):0;
   const bothSliding=wheels.every(slip=>finite(slip)&&Math.abs(slip)>1);
   const bothSeverity=bothSliding?.4+.6*smooth((Math.min(...wheels.map(Math.abs))-1)/.5):0;
   Object.assign(result,{available:span>=100,understeer:this.evidence.front,oversteer:this.evidence.rear,sway,bothSliding,bothSeverity,
    slipAngleSource:'calibrated-normalized-tyre-slip',confidence:fitFront&&fitRear ? .7:gain ? .55:.4});
   this.result=result;return result;
  }
 }
 const api={Observer,geometry,SlipFeedbackObserver,SLIP_FEEDBACK};if(typeof module!=='undefined'&&module.exports)module.exports=api;else root.ChassisResponse=api;
})(typeof window!=='undefined'?window:globalThis);
