'use strict';
(function(root){
 const PROFILES={
  'handling.standard':{enterBody:.25,exitBody:.16,enterSway:.35,exitSway:.22,enterBoth:.35,exitBoth:.22,enterNative:.14,exitNative:.08,nativeDiff:.08,nativeBoth:.55,holdMs:140},
  'handling.sensitive':{enterBody:.16,exitBody:.10,enterSway:.24,exitSway:.14,enterBoth:.25,exitBoth:.15,enterNative:.09,exitNative:.05,nativeDiff:.05,nativeBoth:.42,holdMs:100},
  'handling.conservative':{enterBody:.38,exitBody:.25,enterSway:.48,exitSway:.30,enterBoth:.48,exitBoth:.30,enterNative:.24,exitNative:.14,nativeDiff:.12,nativeBoth:.68,holdMs:180}
 };
 const LABELS={sway:'侧摆',both:'四轮侧滑',oversteer:'甩尾倾向',understeer:'推头倾向'};
 class Handling {
  constructor(){this.reset();}
  reset(){this.state=null;this.candidate=null;this.since=0;this.severity=0;this.last=null;this.lastActive=-Infinity;this.profile='handling.standard';}
  update(s,now,a,algorithmId){
   const profileId=PROFILES[algorithmId]?algorithmId:'handling.standard';
   if(profileId!==this.profile){this.reset();this.profile=profileId;}
   const cfg=PROFILES[profileId];
   const grip=a.grip,valid=a.fresh&&Math.abs(s.game.speedKmh||0)>10;
   const tendency=grip?.steeringState;
   if(!tendency||!valid){this.reset();this.profile=profileId;return {state:null,label:'',severity:0,action:''};}
   const t=Number.isFinite(now)?now:(this.last??0);
   if(this.last!==null&&(t<this.last||t-this.last>400)){this.state=null;this.lastActive=-Infinity;}
   this.last=t;
   const body=grip?.vehicleResponse;
   let raw=null,severity=0,source='measured-slip-tendency',stillActive=false,fScore=0,rScore=0;
   if(body?.available){
    source='observed-vehicle-response';
    const f=body.understeer||0,r=body.oversteer||0,sway=body.sway||0;
    fScore=f;rScore=r;
    const both=body.bothSliding===undefined?f>cfg.enterBoth&&r>cfg.enterBoth:body.bothSliding;
    raw=sway>cfg.enterSway?'sway':both?'both':r>cfg.enterBody&&r>=f?'oversteer':f>cfg.enterBody?'understeer':null;
    severity=Math.max(f,r,sway,body.bothSeverity??0);
    if(this.state==='sway')stillActive=sway>cfg.exitSway;
    else if(this.state==='both')stillActive=body.bothSliding===undefined?(f>cfg.exitBoth&&r>cfg.exitBoth):body.bothSliding;
    else if(this.state==='oversteer')stillActive=r>cfg.exitBody&&r>=f-.05;
    else if(this.state==='understeer')stillActive=f>cfg.exitBody&&f>=r-.05;
   }else{
    const measured=Number.isFinite(tendency.front)&&Number.isFinite(tendency.rear);
    const f=measured?tendency.front:0,r=measured?tendency.rear:0,both=Math.min(f,r)>cfg.nativeBoth;
    fScore=f;rScore=r;
    raw=both?'both':r>f+cfg.nativeDiff&&r>cfg.enterNative?'oversteer':f>r+cfg.nativeDiff&&f>cfg.enterNative?'understeer':null;
    severity=Math.max(f,r);
    if(this.state==='both')stillActive=Math.min(f,r)>cfg.nativeBoth*.82;
    else if(this.state==='oversteer')stillActive=r>cfg.exitNative&&r>=f;
    else if(this.state==='understeer')stillActive=f>cfg.exitNative&&f>=r;
   }
   let next=raw;
   if(raw){
    const withinHold=t-this.lastActive<cfg.holdMs;
    const flipOpposite=withinHold&&((this.state==='understeer'&&raw==='oversteer')||(this.state==='oversteer'&&raw==='understeer'));
    const dominantSwitch=!flipOpposite||(raw==='oversteer'?rScore>=fScore+.05:fScore>=rScore+.05);
    if(dominantSwitch){
     this.state=raw;this.lastActive=t;this.severity=severity;
    }else{
     next=this.state;
     severity=Math.max(severity,this.severity*.65);
    }
   }else if(this.state&&(stillActive||t-this.lastActive<cfg.holdMs)){
    next=this.state;
    severity=Math.max(severity,this.severity*.65);
   }else{
    this.state=null;this.severity=0;
   }
   return {state:next,label:next?LABELS[next]:'',severity:next?severity:0,action:'',source};
  }
 }
 const api={Handling,PROFILES};if(typeof module!=='undefined'&&module.exports)module.exports=api;else root.HandlingState=api;
})(typeof window!=='undefined'?window:globalThis);
