const assert=require('node:assert/strict'),{Model}=require('../assist'),{Model:GBall}=require('../g-ball'),Context=require('../telemetry-context');
function state(){return {connected:true,handbrake:0,game:{available:true,packet:1,sampleTime:1000,speedKmh:72,rpm:6000,gas:.6,brake:0,localVelocity:[0,0,20],roadWheelAngle:.1,roadBasis:{forward:[0,0,1],right:[1,0,0]},velocity:[0,0,20],capabilities:{loads:true},wheels:Array.from({length:4},(_,i)=>({ratio:i<2?0:.03,angle:i<2?.12:.02,fx:i<2?0:1500,fy:500,load:3000,speedMs:20}))}};}
let s=state(),m=new Model(),v=m.update(s,0);assert(v.fresh&&v.steering&&v.lateral.front>6&&v.grip.axles.front.available);assert.equal(v.steering.wheelbase,null,'missing wheelbase must not be fabricated');
const expected=JSON.stringify(v.grip);s.game.GameName='anything';s.game.telemetryVersion=-42;s.game.source='arbitrary provenance';v=new Model().update(s,0);assert.equal(JSON.stringify(v.grip),expected,'game labels and version numbers do not select or tune the algorithm');
for(const only of ['ratio','angle']){s=state();s.game.wheels.forEach(w=>{delete w[only==='ratio'?'angle':'ratio'];delete w.load;delete w.fx;delete w.fy;});delete s.game.capabilities;m=new Model();v=m.update(s,0);assert(v.fresh&&!v.loadKnown&&v.grip.axles.front.available);assert(v.grip.axles.front.reserve.value>=0&&v.grip.axles.front.reserve.value<=1);if(only==='angle')assert(v.lateral.front>6);}
s=state();s.game.wheels.forEach(w=>{w.load=0;});m=new Model();m.update(s,0);s.game.packet++;v=m.update(s,80);assert(v.unloaded.every(Boolean),'declared valid zero loads mean a genuine unloaded state');
delete s.game.capabilities;m=new Model();v=m.update(s,0);assert(!v.loadKnown&&!v.unloaded.some(Boolean),'zero-filled unsupported loads must not hide independent telemetry');
s=state();m=new Model();m.update(s,0);assert(!m.update(s,401).fresh);s.game.packet++;assert(m.update(s,420).fresh);s.game.paused=true;s.game.packet++;assert(!m.update(s,440).fresh);s.game.paused=false;s.game.packet++;assert(m.update(s,460).fresh);
for(const driven of [[0,1],[2,3],[0,1,2,3]]){
 s=state();s.game.gear=3;s.game.capabilities.longitudinalForceConvention='wheel-forward-positive';
 s.game.wheels.forEach((w,i)=>{w.angle=0;w.ratio=driven.includes(i)?.95:0;w.fx=driven.includes(i)?-1500:0;});
 m=new Model();assert.equal(m.update(s,0).drive,null,'one slip sample does not signal sustained slip');
 s.game.packet++;s.game.sampleTime+=85;v=m.update(s,85);
 assert.equal(v.drive?.state,'yellow','any driven axle can signal sustained slip without drive-layout labels');
 assert.equal(v.drive.evidence,'sustained-slip','opposite force is not evidence of a force response');
}
s=state();m=new Model();s.game.wheels[0].load=null;s.game.wheels[1].fy=null;
for(let t=0;t<=100;t+=25){s.game.packet++;s.game.sampleTime=1000+t;s.game.wheels.forEach(w=>{w.angle=0;w.ratio=.04+t*.0006;w.fx=1800;});v=m.update(s,t);}
assert.deepEqual(v.loadKnownWheels,[false,true,true,true]);assert(v.grip.wheels[1].axisResponses.some(x=>x.axis==='longitudinal'),'missing lateral force cannot disable observed longitudinal response');assert(v.grip.wheels[2].axisResponses.length,'one missing load cannot disable another wheel');
s=state();delete s.game.localVelocity;delete s.game.velocity;s.game.wheels.slice(0,2).forEach(w=>{w.ratio=null;w.angle=null;});v=new Model().update(s,0);assert(v.grip.available&&v.grip.axles.rear.available&&!v.grip.axles.front.available,'rear-only measurements remain independently usable');
// Native body orientation is sufficient for the G ball: wheel contact geometry is not required.
let ball=new GBall();s=state();for(let t=0;t<=300;t+=20){s.game.packet++;s.game.sampleTime=1000+t;s.game.velocity=[.8*9.80665*t/1000,0,20];v=ball.update(s.game,t);}assert(Math.abs(v.current.lateral-.8)<.001&&v.peak>.79);assert(v.scale<=1.2);
ball=new GBall();s=state();delete s.game.velocity;delete s.game.roadBasis;s.game.accGFrame='body';s.game.accG=[-.4,0,-.7];for(let t=0;t<=300;t+=20){s.game.packet++;s.game.sampleTime=1000+t;v=ball.update(s.game,t);}assert.equal(v.current.lateral,-.4);assert.equal(v.current.longitudinal,-.7);assert(v.peak>.8,'typed body-G is an independent capability');
assert.equal(Context.sanitize({game:{...state().game,wheels:Array.from({length:4},()=>({ratio:-1,slipFeedback:-.2}))}}).game.wheels[0].slipFeedback,-.2);
ball=new GBall();for(let t=0;t<=500;t+=100){s.game.packet++;s.game.sampleTime=1000+t;v=ball.update(s.game,t);}assert(v.peak>.8,'low-rate typed-G still establishes a spike-filtered peak without fabricated samples');
console.log('PASS: capability-only selection; arbitrary/missing game/version; independent partial dimensions; real vs unsupported zero loads; pause/stall/recovery; FWD/RWD/AWD and force-sign independence; G ball without synthetic contact geometry; typed-G fallback.');
