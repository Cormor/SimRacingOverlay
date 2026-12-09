using System;
using System.Collections.Generic;
using System.Linq;
using System.Text;

// Pure decoder of the already-copied ACR packet. Optional fields never invalidate the core packet.
// Layout cross-checked against two ACR readers; raw temperature/wear fields deliberately have no guessed units.
static class PhysicsTelemetry {
 internal static double? Number(byte[] b,int o,double lo,double hi) {
  if(b==null||o<0||o+4>b.Length)return null;
  double v=BitConverter.ToSingle(b,o);
  return double.IsNaN(v)||double.IsInfinity(v)||v<lo||v>hi?(double?)null:v;
 }
 internal static int? Integer(byte[] b,int o,int lo,int hi) {
  if(b==null||o<0||o+4>b.Length)return null;int v=BitConverter.ToInt32(b,o);return v<lo||v>hi?(int?)null:v;
 }
 static double[] Vector(byte[] b,int o,double bound) {
  var v=Enumerable.Range(0,3).Select(i=>Number(b,o+i*4,-bound,bound)).ToArray();
  return v.All(x=>x.HasValue)?v.Select(x=>x.Value).ToArray():null;
 }
 static string Text(byte[] b,int o,int n) {
  if(b==null||o+n*2>b.Length)return null;
  string s=Encoding.Unicode.GetString(b,o,n*2).Split('\0')[0];return string.IsNullOrWhiteSpace(s)?null:s;
 }
 static bool? Active(byte[] b,int o){int? v=Integer(b,o,0,1);return v.HasValue?(bool?)(v==1):null;}
 static bool HasPayload(byte[] b){return b.Skip(4).Any(x=>x!=0);}
 public static object Decode(byte[] b,byte[] st,long time,long? receivedAt=null,string streamEpoch=null) {
  if(b==null||b.Length<672)return new Dictionary<string,object>{{"available",false}};
  // ACR keeps incrementing packetId while clearing the complete physics payload in menus.
  // Do not interpret this as four genuinely airborne tyres.
  if(!HasPayload(b))return new Dictionary<string,object>{{"available",false},{"reason","empty-physics-payload"}};
  var speed=Number(b,28,0,650);if(!speed.HasValue)return new Dictionary<string,object>{{"available",false}};
  var keys=new[]{"FL","FR","RL","RR"};
  var wheels=Enumerable.Range(0,4).Select(i=>(object)new Dictionary<string,object>{
   {"key",keys[i]},{"ratio",Number(b,640+4*i,-10,100)},{"angle",Number(b,656+4*i,-Math.PI,Math.PI)},
   {"combined",Number(b,56+4*i,-100,100)},{"omega",Number(b,104+4*i,-5000,5000)},{"load",Number(b,72+4*i,0,100000)},
   {"mz",Number(b,592+4*i,-100000,100000)},{"fx",Number(b,608+4*i,-200000,200000)},{"fy",Number(b,624+4*i,-200000,200000)},
   {"contactPoint",Vector(b,420+12*i,1e7)},{"contactNormal",Vector(b,468+12*i,1.1)},{"contactHeading",Vector(b,516+12*i,1.1)},
   {"pressurePsi",Number(b,88+4*i,.1,150)},{"temperatureRaw",Number(b,152+4*i,1,600)},
   {"temperatureInnerRaw",Number(b,368+4*i,1,600)},{"temperatureMiddleRaw",Number(b,384+4*i,1,600)},{"temperatureOuterRaw",Number(b,400+4*i,1,600)},
   {"wearRaw",Number(b,120+4*i,0,100)},{"dirtRaw",Number(b,136+4*i,0,100)},{"camberRaw",Number(b,168+4*i,-1.6,1.6)},
   {"suspensionTravelRaw",Number(b,184+4*i,-1,2)},{"suspensionDamageRaw",Number(b,680+4*i,0,100)},
   {"brakeTemperatureRaw",Number(b,348+4*i,1,2500)},{"radius",Number(st,436+4*i,.1,1.2)}
  }).ToArray();
  return new Dictionary<string,object>{
   {"available",true},{"telemetryVersion",2},{"optionalVersion",1},{"packet",BitConverter.ToInt32(b,0)},{"source","acpmf_physics"},
   {"sampleTime",time},{"sampleTimeKind","bridge-observed-monotonic"},{"receivedAt",receivedAt},{"streamEpoch",streamEpoch},
   {"carModel",Text(st,68,33)},{"track",Text(st,134,33)},{"sharedMemoryVersion",Text(st,0,15)},{"gameVersion",Text(st,30,15)},
   {"rpm",Integer(b,20,0,30000)},{"gear",Integer(b,16,0,20)-1},{"speedKmh",speed},{"maxRpm",Integer(b,588,1,30000)??Integer(st,412,1,30000)},
   {"gas",Number(b,4,0,1)},{"brake",Number(b,8,0,1)},{"clutch",Number(b,364,0,1)},{"nativeSteer",Number(b,24,-100,100)},{"wheels",wheels},
   {"velocity",Vector(b,32,250)},{"localVelocity",Vector(b,568,250)},{"angularVelocity",Vector(b,296,100)},{"accG",Vector(b,44,30)},
   {"heading",Number(b,208,-7,7)},{"pitch",Number(b,212,-7,7)},{"roll",Number(b,216,-7,7)},{"brakeBias",Number(b,564,0,1)},
   {"airDensity",Number(b,284,.2,2)},{"airTemperatureRaw",Number(b,288,-80,600)},{"roadTemperatureRaw",Number(b,292,-80,600)},
   {"finalFFRaw",Number(b,308,-100,100)},
   {"fieldPolicy","optional finite-range values; raw units/support unconfirmed; no zero-filled force or peak-mu"},
   {"capabilities",new Dictionary<string,object>{{"forces",true},{"loads",true},{"slipRatio",true},{"slipAngle",true},{"contactGeometry",true}}},
   {"statuses",new Dictionary<string,object>{
    {"absActive",Active(b,676)==true||Number(b,252,0,100)>.01||Number(b,796,0,100)>.01},
    {"tcActive",Active(b,672)==true||Number(b,204,0,100)>.01},{"engineRunning",Active(b,780)},{"ignition",Active(b,772)},{"pitLimiter",Active(b,248)},
    {"escActive",null},{"absSetting",Number(b,252,0,100)},{"tcSetting",Number(b,204,0,100)}
   }}
  };
 }
 // The ACR mapping supplies a packet identifier, not a physics timestamp.
 // Only a new coherent packet receives a new local observation time.
 internal sealed class Session {
  internal const int LifetimeMs=400;
  readonly string instance=Guid.NewGuid().ToString("N");
  int? packet;
  long observation,epoch;
  string car,track;
  object current;
  internal long? LastSampleAt{get{return current!=null?(long?)observation:null;}}
  internal bool AwaitingAdvance{get{return packet.HasValue&&current==null;}}

  internal object Current(long now){
   if(packet.HasValue&&(now<observation||now-observation>LifetimeMs))Disconnect();
   return current;
  }
  internal void Disconnect(){
   if(packet.HasValue)epoch++;
   packet=null;car=null;track=null;current=null;
  }
  internal object Observe(byte[] data,byte[] metadata,long now,long receivedAt){
   Current(now);
   if(data==null||data.Length<672)return current;
   if(!HasPayload(data)){Disconnect();return null;}
   if(!Number(data,28,0,650).HasValue)return current;

   int next=BitConverter.ToInt32(data,0);
   var nextCar=Text(metadata,68,33);
   var nextTrack=Text(metadata,134,33);
   bool identityChanged=car!=null&&nextCar!=null&&car!=nextCar||
    track!=null&&nextTrack!=null&&track!=nextTrack;
   if(packet.HasValue&&(identityChanged||unchecked(next-packet.Value)<0))Disconnect();
   car=nextCar??car;track=nextTrack??track;
   if(!packet.HasValue){packet=next;observation=now;return null;}
   if(next==packet.Value)return current;
   packet=next;observation=now;
   current=Decode(data,metadata,now,receivedAt,instance+":"+epoch);
   return current;
  }
 }

}
