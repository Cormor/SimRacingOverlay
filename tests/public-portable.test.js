'use strict';
const {test}=require('node:test'),assert=require('node:assert/strict');
const {Model,radialFraction,peakBoundary}=require('../g-ball.js');
test('standardized SimHub G values work without ACR wheel geometry',()=>{const m=new Model();let v;for(let t=0;t<=600;t+=20)v=m.update({available:true,source:'SimHub-generic',accGFrame:'body',carModel:'fixture',packet:t/20,accG:[.4,0,-.7],sampleTime:t},t);assert.ok(v.current);assert.equal(v.current.lateral,.4);assert.equal(v.current.longitudinal,-.7);assert.ok(v.peak>.8);assert.ok(v.scale<=1.2);});
test('one-frame G spike is retained at full magnitude; unavailable data expires after 30 seconds',()=>{const m=new Model();for(let t=0;t<=600;t+=20)m.update({available:true,source:'SimHub-generic',accGFrame:'body',carModel:'fixture',packet:t/20,accG:[.2,0,0],sampleTime:t},t);m.update({available:true,source:'SimHub-generic',accGFrame:'body',carModel:'fixture',packet:31,accG:[10,0,0],sampleTime:620},620);assert.equal(m.view(620).peak,10);m.update({available:false},640);assert.equal(m.view(640).peak,10);const v=m.update({available:false},30641);assert.equal(v.peak,0);assert.equal(v.current,null);assert.ok(v.envelope.every(x=>x===0));});

function sample(at, lateral, extra = {}) {
  return {available: true, source: 'body-g', carModel: 'fixture', streamEpoch: 'run',
    packet: at, sampleTime: at, speedKmh: 80, accGFrame: 'body', accG: [lateral, 0, 0], ...extra};
}

function drive(model, start, end, lateral, extra) {
  for (let at = start; at <= end; at += 20) model.update(sample(at, lateral, extra), at);
  return model.view(end);
}

test('short impulses update the directional peak without teaching sustained load', () => {
  for (const [amplitude, duration] of [[2.5, 20], [4.5, 240], [8, 20], [8, 600]]) {
    const model = new Model();
    const before = drive(model, 0, 1000, 0.5);
    const end = 1000 + duration;
    const hit = drive(model, 1020, end, amplitude);
    assert.equal(hit.current.magnitude, amplitude);
    const recovered = drive(model, end + 20, end + 160, 0.5);
    const peakIndex = recovered.trail.findIndex(p => p.magnitude === amplitude);
    assert.ok(peakIndex > 0 && recovered.trail.slice(peakIndex + 1).some(p => p.magnitude === 0.5));
    assert.equal(recovered.peak, amplitude);
    assert.equal(recovered.current.magnitude, 0.5);
    assert.equal(recovered.envelope[36], amplitude);
    assert.equal(recovered.targetScale, before.targetScale);
  }
});

test('low and high loads use the declared radius in each scale mode', () => {
  for (const m of [0, 0.05, 0.5, 4.5, 8]) {
    const scale = 5.31;
    const expected = Math.min(1, Math.asinh(m / 0.45) / Math.asinh(scale / 0.45));
    assert.ok(Math.abs(radialFraction(m, scale, 'gball.dynamic') - expected) < 1e-6);
  }
  const model = new Model();
  for (const [mode, scale] of [['gball.fixed-12', 1.2], ['gball.fixed-25', 2.5], ['gball.fixed-50', 5]]) {
    model.setScaleMode(mode);
    const view = drive(model, 0, 600, 4.5);
    assert.equal(view.scale, scale);
    assert.equal(radialFraction(scale / 2, scale, mode), 0.5);
    assert.equal(radialFraction(scale * 2, scale, mode), 1);
  }
});

test('repeated producer times and interrupted samples cannot complete a confirmation window', () => {
  for (const interruption of ['duplicate', 'frozen-clock', 'slow', 'pause', 'missing', 'gap', 'rewind']) {
    const model = new Model();
    drive(model, 0, 200, 4.5);
    for (let now = 220; now <= 620; now += 20) {
      if (interruption === 'gap') continue;
      const extra = {
        duplicate: {packet: 200, sampleTime: 200}, 'frozen-clock': {sampleTime: 200},
        slow: {speedKmh: 5}, pause: {paused: true}, missing: {available: false},
        rewind: {sampleTime: 200 - (now - 200) / 4}
      }[interruption];
      model.update(sample(now, 4.5, extra), now);
    }
    assert.equal(model.view(620).targetScale, 1.2, interruption);
    const early = drive(model, 640, 880, 4.5);
    assert.equal(early.targetScale, 1.2, interruption + ' must require a fresh continuous window');
    assert.equal(drive(model, 900, 1320, 4.5).targetScale, 4.5*1.18, interruption + ' must recover');
  }
});

test('confirmation follows advancing source time, and parking freezes stored high-load history', () => {
  const model = new Model();
  for (let i = 0; i <= 20; i++) model.update(sample(i * 10, 4.5), i * 100);
  assert.equal(model.view(2000).targetScale, 1.2, 'two seconds of arrivals represent just 200ms of driving');
  for (let i = 21; i <= 45; i++) model.update(sample(i * 10, 4.5), i * 100);
  assert.equal(model.view(4500).targetScale, 4.5*1.18);
  const parked = drive(model, 5000, 40000, 0.5, {speedKmh: 0});
  const resumed = drive(model, 40020, 42000, 0.5);
  assert.ok(parked.targetScale >= 5.3 && resumed.targetScale >= 5.3,
    'time parked must not expire the recent 4.5g load');
});

test('same-stream reload preserves scale and the remaining active history; clearing starts a new segment', () => {
  const values = new Map();
  const store = {getItem: key => values.get(key) ?? null, setItem: (key, value) => values.set(key, value)};
  const original = new Model(store, () => 100000);
  drive(original, 0, 2000, 4.5);
  const before = drive(original, 2020, 20000, 0.5);
  assert.equal(before.peak, 4.5);
  const restored = new Model(store, () => 100000);
  const resumed = drive(restored, 20020, 21000, 0.5);
  assert.ok(Math.abs(resumed.scale - before.scale) < 0.02);
  assert.equal(resumed.targetScale, before.targetScale);
  const aged = drive(restored, 21020, 34500, 0.5);
  assert.ok(aged.targetScale < 1, 'reloading must not restart the full 30s high-load retention');
  assert.equal(aged.peak, 4.5, 'segment peak survives automatic scale contraction');
  restored.clearPeak();
  const cleared = restored.view(34500);
  assert.equal(cleared.peak, 0);
  assert.ok(cleared.envelope.every(v => v === 0));
  assert.equal(cleared.trail.length, 0);
  assert.equal(cleared.scale, 1.2);
  assert.equal(cleared.current.magnitude, 0.5, 'reset statistics without blanking the current reading');
  assert.equal(drive(restored, 34520, 34700, 4.5).peak, 4.5);
});

test('one reported brake sample wins over velocity and survives the return and reload', () => {
  const values = new Map();
  const storage = {getItem: key => values.get(key), setItem: (key, value) => values.set(key, value)};
  const model = new Model(storage, () => 100000);
  const common = {velocity: [0, 0, 15], roadBasis: {forward: [0, 0, 1], right: [1, 0, 0]}, speedKmh: 3};
  model.update(sample(0, .5, common), 0);
  const hit = model.update(sample(20, 0, {...common, accG: [0, null, -8]}), 20);
  assert.deepEqual(hit.current, {lateral: 0, longitudinal: -8, magnitude: 8});
  assert.equal(hit.envelope[18], 8);
  assert.equal(hit.envelope[36], .5);
  const back = model.update(sample(40, .5, common), 40);
  assert.equal(back.current.magnitude, .5);
  assert.equal(back.scale, 1.2);
  model.persist();
  const restored = new Model(storage, () => 100000).view(40);
  assert.equal(restored.peak, 8);
  assert.deepEqual(restored.envelope, back.envelope);
});

test('velocity-only measures a one-interval peak and starts a new baseline after missing data', () => {
  const model = new Model();
  const game = (at, speed) => ({available: true, source: 'velocity', carModel: 'fixture',
    packet: at, sampleTime: at, speedKmh: 72, velocity: [speed, 0, 20],
    roadBasis: {forward: [0, 0, 1], right: [1, 0, 0]}});
  const impulse = 2.5 * 9.80665 * .02;
  assert.equal(model.update(game(0, 0), 0).current, null);
  const hit = model.update(game(20, impulse), 20);
  assert.ok(Math.abs(hit.current.lateral - 2.5) < 1e-9);
  const back = model.update(game(40, impulse), 40);
  assert.equal(back.current.magnitude, 0);
  assert.equal(back.envelope[36], hit.current.magnitude);
  assert.equal(back.targetScale, 1.2);
  model.update({available: false}, 60);
  assert.equal(model.update(game(80, 10), 80).current, null);
  model.update({available: false}, 90);
  assert.equal(model.update(game(100, 10.2), 100).current, null);
  assert.equal(model.update(game(120, 10.2), 120).peak, hit.current.magnitude);
});

test('displayed starburst faceted peak outline hits the maximum peak, stays polar-monotonic, and shields the live dot', () => {
  const radii=Array(72).fill(0);
  assert.deepEqual(peakBoundary(radii,56),[]);
  radii[36]=5.6;
  const single=peakBoundary(radii,56);
  assert.ok(single.some(p=>Math.abs(p.y)>1.3), 'a weak isolated peak still has a visible base');

  const narrow=Array(72).fill(0);
  narrow[35]=48;
  narrow[36]=50;
  narrow[37]=46;
  const narrowEdge=peakBoundary(narrow,56);
  assert.equal(narrowEdge.length,4,'1-3 bin isolated cluster collapses to a single sharp spike');
  assert.ok(Math.abs(Math.max(...narrowEdge.map(p=>Math.hypot(p.x,p.y)))-50)<1e-8);

  const samples=Array.from({length:72},(_,i)=>i>=17&&i<=41 ? 35+(i%3)*2 : 0);
  samples[17]=50;
  samples[55]=15;
  samples[56]=2;
  samples[0]=9;
  samples[71]=6;
  const edge=peakBoundary(samples,56);
  assert.ok(edge.length>=6,'multi-direction samples form a faceted starburst polygon');

  // Global maximum peak (bin 17, r=50) must be hit 100% accurately.
  const maxAngle=17*Math.PI/36-Math.PI;
  assert.ok(edge.some(({x,y})=>Math.hypot(x-50*Math.cos(maxAngle),y-50*Math.sin(maxAngle))<1e-8),
    'global maximum peak must be preserved exactly');

  // Non-origin vertices follow a strictly monotonic polar angle around the center (zero self-intersection).
  const nonZero=edge.filter(p=>Math.hypot(p.x,p.y)>1e-9);
  let totalTurn=0;
  for(let i=0;i<nonZero.length;i++){
    const a=Math.atan2(nonZero[i].y,nonZero[i].x);
    const b=Math.atan2(nonZero[(i+1)%nonZero.length].y,nonZero[(i+1)%nonZero.length].x);
    const d=((b-a)%(2*Math.PI)+2*Math.PI)%(2*Math.PI);
    assert.ok(d>1e-6&&d<Math.PI*1.999,'polar angle must advance monotonically without self-intersection');
    totalTurn+=d;
  }
  assert.ok(Math.abs(totalTurn-2*Math.PI)<1e-5,'polygon winds exactly once around origin');

  // Live force dot must not be clipped by the valley vertex (both continuous and empty-gap intervals).
  const gapSamples=Array(72).fill(0);
  gapSamples[18]=50;
  gapSamples[24]=50;
  const midAngle=21*Math.PI/36-Math.PI;
  const unprotected=peakBoundary(gapSamples,56,{sharpness:0.4});
  const protectedEdge=peakBoundary(gapSamples,56,{sharpness:0.4,liveAngle:midAngle,liveR:46});
  const radiusNearMid=pts=>Math.max(...pts.filter(p=>{
    const a=Math.atan2(p.y,p.x);
    const diff=Math.abs(((a-midAngle+3*Math.PI)%(2*Math.PI))-Math.PI);
    return diff<Math.PI/18;
  }).map(p=>Math.hypot(p.x,p.y)));
  assert.ok(radiusNearMid(protectedEdge)>radiusNearMid(unprotected),'live dot lifts empty-gap valley');
  assert.ok(radiusNearMid(protectedEdge)>=46*0.98-1e-6,'live dot is not clipped by valley cap');
});
