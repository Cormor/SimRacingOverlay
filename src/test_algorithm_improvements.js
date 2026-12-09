'use strict';
const assert = require('assert');
const DrivingAssist = require('../assist.js');
const Chassis = require('../chassis-response.js');
const Handling = require('../handling.js');
const GBall = require('../g-ball.js');
const Runtime = require('../component-runtime.js');
const Builtins = require('../component-builtins.js');
const PedalTraction = require('../pedal-traction.js');

// 1. iRacing adaptive-steering-v1 must populate lateralSlip (A-01 fix)
{
 const model = new DrivingAssist.Model();
 let last = null;
 for (let i = 1; i <= 15; i++) {
  const t = i * 20;
  last = model.update({
   connected: true, angle: 45, throttle: 50, brake: 0, handbrake: 0,
   game: {
    available: true, source: 'iRacing-SDK', carModel: 'GT3', vehicleIdentity: { carId: 1, carPath: 'gt3' },
    streamEpoch: 'e1', packet: i, sampleTime: t, paused: false, inMenu: false,
    speedKmh: 120, gear: 3, gas: 0.5, brake: 0, clutch: 0,
    steeringWheelAngle: 0.8, yawRate: 0.35, localVelocity: [-1.2, 0, 33.3],
    capabilities: { kinematicsProfile: 'adaptive-steering-v1' },
    wheels: Array.from({ length: 4 }, () => ({ load: null, angle: null, ratio: null }))
   }
  }, t);
 }
 assert(last.fresh, 'iRacing sample should be fresh');
 assert(last.lateralSlip.every(v => Number.isFinite(v) && v >= 0 && v <= 1), 'A-01: iRacing lateralSlip must fall back to frontRemaining/rearRemaining, got ' + JSON.stringify(last.lateralSlip));
}

// 2. chassis-response: commanded works with roadWheelAngle only (A-03) & high-G aRef exceeds 18 m/s^2 (A-07)
{
 const obs = new Chassis.Observer();
 let out = null;
 for (let i = 0; i < 40; i++) {
  const t = i * 20;
  // High-downforce cornering: speed 60 m/s, yawRate 0.6 rad/s => ay = 36 m/s^2 (~3.67g)
  out = obs.update({
   available: true, paused: false, inMenu: false,
   localVelocity: [0, 0, 60], yawRate: 0.6,
   roadWheelAngle: 0.08, wheelbase: 3.0, steeringWheelAngle: null,
   accG: [3.67, 1.0, 0], vehicleIdentity: { carId: 99, carPath: 'f1' }
  }, t);
 }
 assert(out.available, 'Observer should work without steeringWheelAngle when roadWheelAngle+wheelbase exist');
 assert(out.evidence.realizedRatio !== null, 'A-03: commanded must be true with roadWheelAngle only');
 assert(out.evidence.peakLoad > 30, 'A-07: peakLoad should track 36 m/s^2 high-downforce corner');
 assert(out.evidence.referenceLoad > 14.5, 'A-07: aRef should rise smoothly toward high-G peak');
}

// 3. handling.js: hysteresis prevents 60Hz flicker on noisy boundary + sensitivity profiles work
{
 const h = new Handling.Handling();
 const make = (u) => ({
  fresh: true,
  grip: { steeringState: { front: 0, rear: 0 }, vehicleResponse: { available: true, understeer: u, oversteer: 0, sway: 0 } }
 });
 const s = { game: { speedKmh: 80 } };
 const r1 = h.update(s, 100, make(0.30), 'handling.standard');
 assert.strictEqual(r1.state, 'understeer', 'enters understeer above 0.25');
 // Drop briefly to 0.18 (between exit 0.16 and enter 0.25): must stay active without flickering off
 const r2 = h.update(s, 116, make(0.18), 'handling.standard');
 assert.strictEqual(r2.state, 'understeer', 'hysteresis must hold understeer at 0.18');
 // Even if signal drops to 0.05 for 50ms (< 140ms hold), stay held
 const r3 = h.update(s, 160, make(0.05), 'handling.standard');
 assert.strictEqual(r3.state, 'understeer', 'holdMs must suppress brief dropout');
 // After holdMs expires and below exit threshold, clear cleanly
 const r4 = h.update(s, 260, make(0.05), 'handling.standard');
 assert.strictEqual(r4.state, null, 'clears cleanly after holdMs');

 // Sensitive vs conservative profile check at 0.20 understeer
 const hs = new Handling.Handling(), hc = new Handling.Handling();
 assert.strictEqual(hs.update(s, 100, make(0.20), 'handling.sensitive').state, 'understeer', 'sensitive enters at 0.20');
 assert.strictEqual(hc.update(s, 100, make(0.20), 'handling.conservative').state, null, 'conservative stays quiet at 0.20');
}

// 4. g-ball.js: dynamic high-G / low-G scale adaptation + fixed scale modes + high-freq sample cap
{
 const ball = new GBall.Model(null);
 const frame = (t, pkt, latG) => ({
  available: true, source: 'F1-UDP', carModel: 'F1', streamEpoch: 'e1',
  packet: pkt, sampleTime: t, accGFrame: 'body', accG: [latG, 1, 0], speedKmh: 220
 });
 let view = null;
 // Allow a sustained corner to pass the 400ms confirmation window and settle.
 for (let i = 1; i <= 100; i++) view = ball.update(frame(i * 20, i, 4.5), i * 20);
 assert(Math.abs(view.targetScale - 5.31) < 0.01, 'Sustained 4.5g targets 5.31g, got ' + view.targetScale);
 assert(Math.abs(view.scale - 5.31) < 0.02, 'Display must settle near 5.31g, got ' + view.scale);

 // Fixed mode override
 ball.setScaleMode('gball.fixed-25');
 view = ball.view(2000);
 assert.strictEqual(view.scale, 2.5, 'Fixed 2.5g mode must lock scale to 2.5');

 // Immediate 500Hz velocity differences use the producer clock.
 const hf = new GBall.Model(null);
 for (let i = 1; i <= 40; i++) {
  hf.update({
   available: true, source: 'HF', carModel: 'C', streamEpoch: 'e1',
   packet: i, sampleTime: i * 2, velocity: [i * 0.02, 0, 30],
   roadBasis: { forward: [0, 0, 1], right: [1, 0, 0] }, speedKmh: 108
  }, i * 2);
 }
 assert(Math.abs(hf.view(80).current.lateral - 10 / 9.80665) < 1e-8, '500Hz consecutive velocity samples use their physical time interval');
}

// 5. component-builtins: multi-algorithm registration, legacy alias compatibility, summary+detail docs
{
 const reg = Builtins.install(Runtime.createRegistry(), PedalTraction);
 const cat = reg.catalog({});
 assert.strictEqual(cat.error, null, 'Default catalog must validate cleanly');
 for (const comp of cat.components) {
  for (const algo of comp.algorithms) {
   assert(algo.summary && algo.summary.length > 0, `Algorithm ${algo.id} missing summary`);
   assert(algo.detail && algo.detail.length > 0, `Algorithm ${algo.id} missing detail`);
  }
 }
 // Legacy host.* selection still validates for backward compatibility
 const legacyCheck = reg.validateSelection({
  frontResponse: { algorithm: 'host.frontresponse' },
  handling: { algorithm: 'host.handling' },
  gBall: { algorithm: 'host.gball' }
 });
 assert(legacyCheck.ok, 'Legacy host.* algorithm IDs must remain valid: ' + legacyCheck.error);
 // Legacy gBall selection without params must auto-fill default contourSharpness=0.23 & contourDensity=2.5
 assert(legacyCheck.selection.gBall.params?.contourSharpness === 0.23, 'gBall default contourSharpness should be 0.23');
 assert(legacyCheck.selection.gBall.params?.contourDensity === 2.5, 'gBall default contourDensity should be 2.5');
 // Custom valid params pass and preserve rounded values
 const customParams = reg.validateSelection({
  gBall: { algorithm: 'gball.dynamic', params: { contourSharpness: 0.12, contourDensity: 1.85 } }
 });
 assert(customParams.ok, 'Valid custom gBall params should pass: ' + customParams.error);
 assert(customParams.selection.gBall.params.contourSharpness === 0.12, 'Custom sharpness should persist');
 assert(customParams.selection.gBall.params.contourDensity === 1.85, 'Custom density should persist');
 // Out-of-range params must be rejected
 assert(!reg.validateSelection({ gBall: { params: { contourSharpness: 0.9 } } }).ok, 'Out-of-range sharpness must fail');
 assert(!reg.validateSelection({ gBall: { params: { contourDensity: 0.1 } } }).ok, 'Out-of-range density must fail');
 assert(!reg.validateSelection({ gBall: { params: { contourSharpness: 'bad' } } }).ok, 'Non-numeric sharpness must fail');
}

// 6. G-Ball starburst faceted peakBoundary geometry & defaults
{
 assert(GBall.DEFAULT_CONTOUR_SHARPNESS === 0.23, 'GBall.DEFAULT_CONTOUR_SHARPNESS should be 0.23');
 assert(GBall.DEFAULT_CONTOUR_DENSITY === 2.5, 'GBall.DEFAULT_CONTOUR_DENSITY should be 2.5');
 const R = 56;
 // 6a. Lone single peak -> clean triangle with center base width (4 vertices: peak + 2 base flanks + origin)
 const single = Array(72).fill(0);
 single[18] = 45;
 const singleEdge = GBall.peakBoundary(single, R);
 assert(singleEdge.length === 4, 'Lone peak should form triangle base (4 vertices), got ' + singleEdge.length);
 assert(Math.abs(Math.max(...singleEdge.map(p => Math.hypot(p.x, p.y))) - 45) < 0.05, 'Lone peak must hit exact measured radius');
 // 6b. Narrow 2-bin cluster (flat-top rectangle case) collapses to single sharp spike
 const narrow = Array(72).fill(0);
 narrow[34] = 50; narrow[35] = 49;
 const narrowEdge = GBall.peakBoundary(narrow, R);
 assert(narrowEdge.length === 4, 'Narrow 2-bin cluster should collapse to single sharp spike without flat top, got ' + narrowEdge.length);
 assert(Math.abs(Math.max(...narrowEdge.map(p => Math.hypot(p.x, p.y))) - 50) < 0.05, 'Narrow spike must preserve max radius 50');
 // 6c. Multi-direction continuous curve: sharpness & foldDensity actually change geometry, zero self-intersection, exact max hit
 const multi = Array(72).fill(0);
 for (let b = 19; b <= 45; b++) multi[b] = 35 + 16 * Math.sin((b - 19) * 0.25) + (b === 34 ? 5 : 0);
 const eDefault = GBall.peakBoundary(multi, R);
 const eFlat = GBall.peakBoundary(multi, R, { sharpness: 0, foldDensity: 2.5 });
 const eCoarse = GBall.peakBoundary(multi, R, { sharpness: 0.4, foldDensity: 0.6 });
 assert(eDefault.length > eCoarse.length, 'Higher density (2.5) should keep more contour vertices than coarse (0.6)');
 assert(JSON.stringify(eDefault) !== JSON.stringify(eFlat), 'Sharpness 0.23 and 0.00 should produce distinct valley geometry');
 for (const edge of [eDefault, eFlat, eCoarse]) {
  assert(Math.abs(Math.max(...edge.map(p => Math.hypot(p.x, p.y))) - Math.max(...multi)) < 0.05, 'Max peak must always be hit');
 }
}

console.log('PASS: A-01 iRacing lateralSlip, A-03/A-07 high-G chassis, handling hysteresis/profiles, dynamic G-ball starburst & configurable params.');
