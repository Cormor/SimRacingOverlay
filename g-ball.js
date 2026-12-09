'use strict';
(function(root){
 const Context=typeof module!=='undefined'&&module.exports?require('./telemetry-context'):root.TelemetryContext;
 const vec=v=>Array.isArray(v)&&v.length===3&&v.every(Number.isFinite);
 const dot=(a,b)=>a.reduce((sum,value,i)=>sum+value*b[i],0);
 // Public export retained for older extensions; the dynamic dial is continuous.
 const TIERS=[.6,1,1.5,2,3,4.5,6];
 const FIXED_SCALES={'gball.fixed-12':1.2,'gball.fixed-25':2.5,'gball.fixed-50':5};
 const DEFAULT_SCALE=1.2,MIN_SCALE=.8,MAX_SCALE=6,HEADROOM=1.18;
 const CONFIRM_MS=400,MEMORY_MS=30000,TRAIL_MS=1800,MAX_VALID_G=20;
 const boundedScale=value=>Math.max(MIN_SCALE,Math.min(MAX_SCALE,value));
 function radialFraction(magnitude,scale,mode){
  if(!Number.isFinite(magnitude)||!Number.isFinite(scale)||magnitude<=0||scale<=0)return 0;
  if(magnitude>=scale)return 1;
  return Object.hasOwn(FIXED_SCALES,mode)?magnitude/scale:Math.asinh(magnitude/.45)/Math.asinh(scale/.45);
 }
 const DEFAULT_CONTOUR_SHARPNESS=0.23,DEFAULT_CONTOUR_DENSITY=2.5;
 const CONTOUR_PARAMS={
  contourSharpness:{min:0,max:0.6,step:0.01,default:DEFAULT_CONTOUR_SHARPNESS,precision:2},
  contourDensity:{min:0.4,max:2.5,step:0.05,default:DEFAULT_CONTOUR_DENSITY,precision:2}
 };
 const clamp=(v,lo,hi)=>Math.max(lo,Math.min(hi,v));
 const binDist=(a,b,n)=>{const d=Math.abs(a-b);return Math.min(d,n-d);};
 function peakBoundary(radii,radius,options={}){
   const n=Array.isArray(radii)?radii.length:0;
   if(!(radius>0)||!n)return [];
   const sharpness=Number.isFinite(options?.sharpness)?clamp(options.sharpness,0,0.6):DEFAULT_CONTOUR_SHARPNESS;
   const foldDensity=Number.isFinite(options?.foldDensity)?clamp(options.foldDensity,0.4,2.5):DEFAULT_CONTOUR_DENSITY;
   const liveAngle=Number.isFinite(options?.liveAngle)?options.liveAngle:null;
   const liveR=Number.isFinite(options?.liveR)&&options.liveR>0?options.liveR:0;

   const step=2*Math.PI/n;
   const maxGap=Math.PI/2;
   const nz=[];
   const nzSet=new Set();
   for(let b=0;b<n;b++){
     if(Number.isFinite(radii[b])&&radii[b]>0){nz.push(b);nzSet.add(b);}
   }
   if(!nz.length)return [];

   const minSepBins=foldDensity>=2.15?1:(foldDensity>=1.25?2:Math.max(2,Math.round(3/Math.max(0.4,foldDensity))));
   const localMinSep=foldDensity>=2.25?1:2;

   // 1. Partition measured bins into contiguous non-zero clusters
   const clusters=[];
   if(nz.length===n){
     clusters.push(Array.from({length:n},(_,i)=>i));
   }else{
     for(const b of nz){
       if(!nzSet.has((b-1+n)%n)){
         const run=[];
         let cur=b;
         while(nzSet.has(cur)&&run.length<n){run.push(cur);cur=(cur+1)%n;}
         clusters.push(run);
       }
     }
   }

   let maxBin=nz[0];
   for(const b of nz)if(radii[b]>radii[maxBin])maxBin=b;
   const selected=new Set([maxBin]);
   const narrowSuppressed=new Set();

   // 1a. Cluster peaks & boundary protection (narrow 1-3 bin clusters become single sharp spikes)
   for(const run of clusters){
     if(run.length===1){selected.add(run[0]);continue;}
     if(run.length<=3){
       let best=run.includes(maxBin)?maxBin:run[0];
       for(const b of run)if(radii[b]>radii[best])best=b;
       selected.add(best);
       for(const b of run)if(b!==best)narrowSuppressed.add(b);
       continue;
     }
     for(const [edgeB,inB] of [[run[0],run[1]],[run[run.length-1],run[run.length-2]]]){
       const pickB=radii[edgeB]>=radii[inB]*0.72?edgeB:inB;
       let ok=true;
       for(const s of selected)if(binDist(pickB,s,n)<2){ok=false;break;}
       if(ok)selected.add(pickB);
     }
     const cands=[];
     for(let i=0;i<run.length;i++){
       const b=run[i],r=radii[b];
       const lr=i>0?radii[run[i-1]]:0,rr=i+1<run.length?radii[run[i+1]]:0;
       if(r>=lr&&r>=rr&&(r>lr||r>rr)){
         let lMin=Infinity,rMin=Infinity;
         for(let j=Math.max(0,i-3);j<i;j++)lMin=Math.min(lMin,radii[run[j]]);
         for(let j=i+1;j<Math.min(run.length,i+4);j++)rMin=Math.min(rMin,radii[run[j]]);
         if(!Number.isFinite(lMin))lMin=0;
         if(!Number.isFinite(rMin))rMin=0;
         const prom=r-Math.max(lMin,rMin);
         cands.push({score:prom*2.2+r*0.45,prom,b});
       }
     }
     cands.sort((x,y)=>y.score-x.score);
     const promThresh=radius*Math.max(0.015,0.09-(foldDensity-1)*0.045);
     for(const c of cands){
       let farEnough=true,clearMin=true;
       for(const s of selected){
         const d=binDist(c.b,s,n);
         if(d<minSepBins)farEnough=false;
         if(d<localMinSep)clearMin=false;
       }
       if(farEnough||(c.prom>=promThresh&&clearMin))selected.add(c.b);
     }
   }

   // 1b. Live-dot anchor protection
   if(liveAngle!==null&&liveR>0){
     const rawBin=((Math.round((liveAngle+Math.PI)/step)%n)+n)%n;
     let lb=-1;
     for(const d of [-1,0,1]){
       const cb=(rawBin+d+n)%n;
       if(radii[cb]>0&&(lb<0||radii[cb]>radii[lb]))lb=cb;
     }
     if(lb>=0){
       let ok=true;
       for(const s of selected)if(binDist(lb,s,n)<2){ok=false;break;}
       if(ok)selected.add(lb);
     }
   }

   // 1c. Greedy shoulder-fold refinement
   const maxExtra=Math.round(14*foldDensity);
   const minSpanForExtra=foldDensity>=1.65?3:4;
   const excessThresh=radius*Math.max(0.008,0.042-(foldDensity-0.8)*0.02);
   const shoulderThresh=radius*Math.max(0.018,0.068-(foldDensity-0.8)*0.028);
   const wideSpan=foldDensity>=1.65?4:5;
   const minDrop=radius*Math.max(0.04,0.14-(foldDensity-1)*0.06);
   for(let iter=0;iter<maxExtra;iter++){
     const ordered=[...selected].sort((a,b)=>a-b);
     let bestScore=0,bestBin=-1;
     for(let i=0;i<ordered.length;i++){
       const a=ordered[i],b=ordered[(i+1)%ordered.length];
       const span=(b-a+n)%n||n;
       if(span<minSpanForExtra)continue;
       const gapRad=span*step,ra=radii[a],rb=radii[b];
       for(let k=1;k<span;k++){
         const mid=(a+k)%n,rm=radii[mid];
         if(!(rm>0)||narrowSuppressed.has(mid)||Math.min(k,span-k)<minSepBins)continue;
         const t=k/span;
         let chordR=0;
         if(gapRad<maxGap){
           const da=t*gapRad,db=(1-t)*gapRad,denom=ra*Math.sin(da)+rb*Math.sin(db);
           chordR=denom>1e-9?(ra*rb*Math.sin(gapRad)/denom):Math.min(ra,rb);
         }
         const excess=rm-chordR,slopeDrop=Math.abs(ra-rb);
         let shoulderNeed=0;
         if(span>=wideSpan&&slopeDrop>=minDrop&&rm>=radius*0.22){
           const centerW=Math.max(0,1-Math.abs(t-0.5)*1.6);
           shoulderNeed=centerW*(slopeDrop*0.35+(span-wideSpan+1)*radius*0.025)*foldDensity;
         }
         const score=Math.max(0,excess)*1.8+shoulderNeed;
         if(score>bestScore&&(excess>excessThresh||shoulderNeed>shoulderThresh)){bestScore=score;bestBin=mid;}
       }
     }
     if(bestBin<0)break;
     selected.add(bestBin);
   }

   // 2. Connect spikes in strict polar-angle order (guaranteed zero self-intersection)
   const spikes=[...selected].sort((a,b)=>a-b).map(b=>({bin:b,angle:b*step-Math.PI,r:radii[b]}));
   const polar=(angle,r)=>({x:r*Math.cos(angle),y:r*Math.sin(angle)});
   const halfBase=r=>Math.min(radius*0.065,r*0.26);
   const edge=[];
   const m=spikes.length;
   for(let i=0;i<m;i++){
     const a=spikes[i],b=spikes[(i+1)%m];
     edge.push(polar(a.angle,a.r));
     const span=(b.bin-a.bin+n)%n||n;
     const gap=span*step;
     let hasEmpty=false,minObs=Infinity,minIdx=0,emptySum=0,emptyCnt=0;
     for(let k=1;k<span;k++){
       const v=radii[(a.bin+k)%n];
       if(!(v>0)){hasEmpty=true;emptySum+=k;emptyCnt++;}
       if(v<minObs){minObs=v;minIdx=k-1;}
     }
     if(!Number.isFinite(minObs))minObs=Math.min(a.r,b.r);

     if(gap>=maxGap){
       const spread=m===1?Math.PI/2:Math.min(maxGap*0.45,gap/3);
       edge.push(polar(a.angle+spread,halfBase(a.r)),{x:0,y:0},polar(b.angle-spread,halfBase(b.r)));
       continue;
     }

     const ra=a.r,rb=b.r,rMinEnd=Math.min(ra,rb),rMaxEnd=Math.max(ra,rb);
     const u=Math.min(1,rMinEnd/radius),angleRatio=gap/maxGap;
     let valAngle,rv;
     if(hasEmpty){
       const join=Math.pow(1-angleRatio,1.15)*(1-0.16*sharpness*u);
       rv=rMinEnd*Math.cos(gap/2)*Math.max(0,join);
       valAngle=a.angle+(emptySum/emptyCnt)*step;
     }else{
       if(span===1&&sharpness<=0.02)continue;
       const obsT=span>1?(minIdx+1)/span:0.5;
       const heightT=ra/(ra+rb);
       const valT=clamp(0.5*obsT+0.5*heightT,0.24,0.76);
       valAngle=a.angle+valT*gap;
       const da=valT*gap,db=(1-valT)*gap,denom=ra*Math.sin(da)+rb*Math.sin(db);
       const chordAtV=denom>1e-9?(ra*rb*Math.sin(gap)/denom):rMinEnd;
       const realDip=Math.max(0,(chordAtV-minObs)/Math.max(1,chordAtV));
       const spanFactor=clamp((gap-step*1.5)/(Math.PI/4.5),0.22,1);
       const asym=Math.abs(ra-rb)/Math.max(1,rMaxEnd);
       const notch=Math.min(0.55,sharpness*(0.28+0.72*u)*(0.35+0.65*spanFactor)*(0.78+0.55*asym+1.1*realDip));
       const baseR=Math.min(chordAtV,minObs*0.65+chordAtV*0.35);
       rv=baseR*(1-notch);
     }
     const capRatio=hasEmpty?0.94:(1-Math.min(0.06,sharpness*0.35));
     rv=Math.max(0,Math.min(rv,rMinEnd*capRatio));
     if(liveAngle!==null&&liveR>0){
       const relLive=((liveAngle-a.angle)%(2*Math.PI)+2*Math.PI)%(2*Math.PI);
       if(relLive>0&&relLive<gap){
         const da=valAngle-a.angle,db=gap-da,denom=ra*Math.sin(da)+rb*Math.sin(db);
         const chordLimit=denom>1e-9?(ra*rb*Math.sin(gap)/denom):rMinEnd;
         rv=Math.max(rv,Math.min(chordLimit,radius,liveR*0.98));
       }
     }
     edge.push(polar(valAngle,rv));
   }
   return edge;
 }

 // Sliding minimum and maximum use a front index so expiring one sample does
 // not shift an entire high-rate stream. Only persistence copies the load queue.
 class Queue{
  constructor(){this.items=[];this.head=0;}
  get first(){return this.items[this.head];}
  get last(){return this.items.at(-1);}
  push(value){this.items.push(value);}
  pop(){this.items.pop();if(this.items.length===this.head){this.items=[];this.head=0;}}
  shift(){
   if(++this.head===this.items.length){this.items=[];this.head=0;}
   else if(this.head>=256&&this.head*2>=this.items.length){this.items=this.items.slice(this.head);this.head=0;}
  }
  values(){return this.items.slice(this.head);}
 }
 class Model{
  constructor(storage=null,wallNow=()=>Date.now()){
   this.storage=storage;this.wallNow=wallNow;this.scaleMode='gball.dynamic';this.reset();
   try{this.restoreStored(storage?.getItem('moza-g-last'));}catch{}
  }
  setScaleMode(mode){this.scaleMode=Object.hasOwn(FIXED_SCALES,mode)?mode:'gball.dynamic';}
  interruptLearning(){this.learningTime=null;this.confirmStart=null;this.sampleCount=0;this.minima=new Queue();}
  resetLoadHistory(){
   this.interruptLearning();this.driveMs=0;this.loads=new Queue();
   this.loads.push({t:0,m:DEFAULT_SCALE/HEADROOM});
   this.displayScale=DEFAULT_SCALE;this.targetScale=DEFAULT_SCALE;
  }
  clearMotion(){this.previousVelocity=null;this.interruptLearning();}
  reset(){
   this.previousVelocity=null;this.trail=[];this.peak=0;this.envelope=Array(72).fill(0);
   this.current=null;this.key=null;this.streamEpoch=null;this.packet=null;
   this.lastAdvance=null;this.lastSampleAt=null;this.viewNow=0;this.savedAt=-Infinity;
   this.noDataSince=null;this.pendingRestore=null;this.expiresAt=0;this.measurementSource=null;this.resetLoadHistory();
  }
  clearTelemetry(now){
   if(this.lastAdvance!==null||this.peak>0||this.current||this.trail.length||this.previousVelocity||this.driveMs>0||this.expiresAt>0){
    const key=this.key,epoch=this.streamEpoch,packet=this.packet,sampleTime=this.lastSampleAt;
    this.reset();this.key=key;this.streamEpoch=epoch;this.viewNow=now;
    // An unchanged packet must not become a new reading just because it expired.
    this.packet=packet;this.lastSampleAt=sampleTime;this.persist(true);
   }
   return this.view(now);
  }
  clearPeak(){
   this.peak=0;this.envelope.fill(0);this.trail=[];this.resetLoadHistory();
   this.pendingRestore=null;this.persist();
  }
  restoreStored(key){
   if(!key||!this.storage)return;
   const s=JSON.parse(this.storage.getItem('moza-g-peak:'+key)||'null');
   if(!s||!Number.isFinite(s.expiresAt)||s.expiresAt<=this.wallNow())return;
   this.key=key;this.streamEpoch=s.streamEpoch??null;this.expiresAt=s.expiresAt;
   this.lastSampleAt=Number.isFinite(s.sampleTime)?s.sampleTime:null;this.packet=s.packet??null;
   // The preceding schema contains valid lower bounds for historical peaks.
   if((s.schema===2||s.schema===3)&&Number.isFinite(s.peak)&&s.peak>=0&&s.peak<=MAX_VALID_G&&
      Array.isArray(s.envelope)&&s.envelope.length===72&&s.envelope.every(m=>Number.isFinite(m)&&m>=0&&m<=MAX_VALID_G)){
    this.peak=s.peak;this.envelope=s.envelope;
    const c=s.current;
    if(c&&[c.lateral,c.longitudinal,c.magnitude].every(Number.isFinite)&&c.magnitude>=0&&c.magnitude<=MAX_SCALE&&
       Math.abs(c.magnitude-Math.hypot(c.lateral,c.longitudinal))<1e-6)this.current=c;
    const d=s.dynamic;
    if(d&&Number.isFinite(d.scale)&&boundedScale(d.scale)===d.scale&&Array.isArray(d.history)){
     const loads=new Queue();let valid=true;
     for(const row of d.history){
      if(!Array.isArray(row)||row.length!==2){valid=false;break;}
      const [age,m]=row;
      if(!Number.isFinite(age)||age<0||age>MEMORY_MS||!Number.isFinite(m)||m<0||m>MAX_SCALE||
         (loads.last&&(-age<loads.last.t||m>=loads.last.m))){valid=false;break;}
      loads.push({t:-age,m});
     }
     if(valid){this.loads=loads;this.displayScale=d.scale;this.targetScale=loads.first?boundedScale(loads.first.m*HEADROOM):MIN_SCALE;}
    }
   }
   const trail=(s.schema===2||s.schema===3)&&Array.isArray(s.trail)?s.trail.filter(p=>p&&['lateral','longitudinal','magnitude','age'].every(k=>Number.isFinite(p[k]))&&p.magnitude>=0&&p.magnitude<=20&&p.age>=0&&p.age<=TRAIL_MS).slice(-240):[];
   this.pendingRestore={expiresAt:s.expiresAt,trail};
  }
  persist(expired=false){
   if(!this.key||!this.storage||this.pendingRestore)return;
   const reference=this.noDataSince??this.viewNow;

   try{
    const history=this.loads.values().map(p=>[this.driveMs-p.t,p.m]);
    const trail=this.trail.map(p=>({lateral:p.lateral,longitudinal:p.longitudinal,magnitude:p.magnitude,age:Math.max(0,reference-p.t)}));
    const current=this.current&&this.current.magnitude<=Math.min(MAX_SCALE,this.displayScale)?this.current:null;
    const record={schema:3,streamEpoch:this.streamEpoch,packet:this.packet,sampleTime:this.lastSampleAt,current,peak:this.peak,envelope:this.envelope,
     dynamic:{scale:this.displayScale,history},expiresAt:expired?0:this.expiresAt,trail};
    this.storage.setItem('moza-g-peak:'+this.key,JSON.stringify(record));this.storage.setItem('moza-g-last',this.key);
   }catch{}
  }
  noData(now){
   this.previousVelocity=null;
   if(this.noDataSince===null){this.noDataSince=this.lastAdvance??now;this.clearMotion();this.persist();}
   if(now-this.noDataSince>=MEMORY_MS||(this.expiresAt>0&&this.wallNow()>=this.expiresAt))return this.clearTelemetry(now);
   return this.view(now);
  }
  age(now){this.viewNow=now;this.restoreTimeline(now);return this.noData(now);}
  learn(sourceTime,speed,magnitude){
   if(sourceTime===null||(Number.isFinite(speed)&&speed<10)){this.interruptLearning();return;}
   let dt=this.learningTime===null?0:sourceTime-this.learningTime;
   if(dt<0||dt>150){this.interruptLearning();dt=0;}
   this.learningTime=sourceTime;this.driveMs+=dt;
   if(magnitude>MAX_SCALE){
    this.minima=new Queue();this.confirmStart=null;this.sampleCount=0;
   }else{
    // Keep the observation that straddles the left boundary. Each minimum
    // candidate expires when its successor reaches the edge of the window.
    if(this.confirmStart===null)this.confirmStart=sourceTime;
    this.sampleCount++;
    const m=magnitude;
    if(this.minima.last)this.minima.last.until=sourceTime;
    while(this.minima.last&&this.minima.last.m>m)this.minima.pop();
    this.minima.push({m,until:Infinity});
    while(this.minima.first.until<=sourceTime-CONFIRM_MS)this.minima.shift();
    if(this.sampleCount>=3&&sourceTime-this.confirmStart>=CONFIRM_MS){
     const stable=this.minima.first;
     while(this.loads.last&&this.loads.last.m<=stable.m)this.loads.pop();
     this.loads.push({t:this.driveMs,m:stable.m});
    }
   }
   while(this.loads.first&&this.driveMs-this.loads.first.t>MEMORY_MS)this.loads.shift();
   this.targetScale=this.loads.first?boundedScale(this.loads.first.m*HEADROOM):MIN_SCALE;
   const tau=this.targetScale>this.displayScale?160:6000;
   this.displayScale+=(this.targetScale-this.displayScale)*(-Math.expm1(-dt/tau));
  }
  restoreTimeline(now){
   const cached=this.pendingRestore;
   if(!cached)return;
   this.pendingRestore=null;
   const remaining=Math.min(MEMORY_MS,cached.expiresAt-this.wallNow());
   if(remaining<=0){this.clearTelemetry(now);this.reset();this.viewNow=now;return;}
   this.noDataSince=now-(MEMORY_MS-remaining);
   this.trail=cached.trail.map(p=>({...p,t:this.noDataSince-p.age}));
  }
  update(g,now,scaleMode){
   if(scaleMode)this.setScaleMode(scaleMode);
   this.viewNow=now;this.restoreTimeline(now);
   if(g?.available){
    const identity=g.vehicleIdentity??g.carModel;
    const key=String(g.source)+':'+(typeof identity==='object'&&identity!==null?JSON.stringify(identity):String(identity));
    const epoch=g.streamEpoch??null;
    if(key!==this.key||(epoch!==null&&this.streamEpoch!==null&&epoch!==this.streamEpoch)){
     this.reset();this.key=key;this.viewNow=now;this.persist(true);
    }
    if(epoch!==null)this.streamEpoch=epoch;
    if(g.paused===true||g.inMenu===true){
     this.clearMotion();this.current=null;this.packet=null;this.lastAdvance=null;this.lastSampleAt=null;this.noDataSince=null;
     if(now-this.savedAt>=1000){this.persist();this.savedAt=now;}return this.view(now);
    }
   }
   const zeroPayload=g?.available===true&&g.speedKmh===0&&g.rpm===0&&vec(g.velocity)&&g.velocity.every(v=>v===0)&&g.wheels?.length===4&&g.wheels.every(w=>w.load===0&&w.fx===0&&w.fy===0&&vec(w.contactPoint)&&w.contactPoint.every(v=>v===0));
   const hasBody=g?.accGFrame==='body'&&Array.isArray(g.accG)&&Number.isFinite(g.accG[0])&&Number.isFinite(g.accG[2]);
   if(!g?.available||(!vec(g.velocity)&&!hasBody)||zeroPayload)return this.noData(now);
   if(now<(this.lastAdvance??0))this.clearTelemetry(now);
   if((this.noDataSince!==null&&now-this.noDataSince>=MEMORY_MS)||(this.lastAdvance!==null&&now-this.lastAdvance>=MEMORY_MS)||
      (this.expiresAt>0&&this.wallNow()>=this.expiresAt))this.clearTelemetry(now);
   const sourceTime=Number.isFinite(g.sampleTime)?g.sampleTime:null;
   const sourceGap=sourceTime!==null&&this.lastSampleAt!==null?sourceTime-this.lastSampleAt:null;
   if((Number.isInteger(g.packet)&&Number.isInteger(this.packet)&&g.packet<this.packet)||(sourceGap!==null&&sourceGap<0)){
    this.clearMotion();this.packet=null;
   }
   if((g.packet!=null&&g.packet===this.packet)||sourceGap===0){
    if(this.noDataSince!==null||(this.lastAdvance!==null&&now-this.lastAdvance>250))return this.noData(now);
    return this.view(now);
   }
   const gap=this.lastAdvance===null?Infinity:now-this.lastAdvance;
   if((sourceGap??gap)>150)this.clearMotion();
   this.lastAdvance=now;this.packet=g.packet;this.lastSampleAt=sourceTime;
   const previous=this.previousVelocity;
   this.previousVelocity=sourceTime!==null&&vec(g.velocity)?{t:sourceTime,v:g.velocity.slice()}:null;
   let lateral,longitudinal;
   if(hasBody){
    lateral=g.accG[0];longitudinal=g.accG[2];this.measurementSource='reported body planar g';
   }else{
    const basis=Context.roadBasis(g),dt=previous&&this.previousVelocity?sourceTime-previous.t:0;
    if(!basis||dt<=0||dt>150){this.current=null;this.interruptLearning();return this.view(now);}
    const accel=g.velocity.map((v,i)=>(v-previous.v[i])*1000/(9.80665*dt));
    lateral=dot(accel,basis.right);longitudinal=dot(accel,basis.forward);
    this.measurementSource='adjacent source-time world velocities, measured body basis';
   }
   const magnitude=Math.hypot(lateral,longitudinal);
   if(!Number.isFinite(magnitude)||magnitude>MAX_VALID_G){this.clearMotion();return this.noData(now);}
   this.noDataSince=null;
   this.current={lateral,longitudinal,magnitude};
   this.peak=Math.max(this.peak,magnitude);
   const bin=Math.round((Math.atan2(longitudinal,lateral)+Math.PI)/(2*Math.PI)*72)%72;
   this.envelope[bin]=Math.max(this.envelope[bin],magnitude);
   this.expiresAt=this.wallNow()+MEMORY_MS;
   this.learn(sourceTime,g.speedKmh,magnitude);
   const trailPoint={...this.current,t:now};
   // Keep the live endpoint on every update. At high rates retain intermediate
   // points at 120 Hz and directionally continuous exits from an overflow.
   const prior=this.trail.at(-1),before=this.trail.at(-2);
   const scale=FIXED_SCALES[this.scaleMode]??this.displayScale;
   if(prior&&before&&now-before.t<1000/120&&
      (prior.magnitude>scale)===(trailPoint.magnitude>scale))this.trail[this.trail.length-1]=trailPoint;
   else this.trail.push(trailPoint);
   while(this.trail.length&&now-this.trail[0].t>TRAIL_MS)this.trail.shift();
   if(now-this.savedAt>=1000){this.persist();this.savedAt=now;}
   return this.view(now);
  }
  view(now){
   // Keep angular order AND untouched sectors at radius zero. No convex hull bridges unvisited directions.
   const peakOutline=this.envelope.map((value,i)=>{const a=i/72*Math.PI*2-Math.PI;return {x:Math.cos(a)*value,y:Math.sin(a)*value};});
   const scale=FIXED_SCALES[this.scaleMode]??this.displayScale;
   return {peakOutline,peakHull:peakOutline,current:this.current,peak:this.peak,dynamicScale:this.displayScale,dynamicTargetScale:this.targetScale,scale,targetScale:FIXED_SCALES[this.scaleMode]??this.targetScale,scaleMode:this.scaleMode,envelope:this.envelope.slice(),trail:this.trail.filter(p=>(this.noDataSince??now)-p.t<=1800),source:this.measurementSource||'planar acceleration'};}
 }
 const api={Model,radialFraction,peakBoundary,TIERS,FIXED_SCALES,DEFAULT_CONTOUR_SHARPNESS,DEFAULT_CONTOUR_DENSITY,CONTOUR_PARAMS};if(typeof module!=='undefined'&&module.exports)module.exports=api;else root.GBall=api;
})(typeof window!=='undefined'?window:globalThis);
