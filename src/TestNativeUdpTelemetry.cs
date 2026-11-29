using System;
using System.IO;
using System.Collections.Generic;
using System.Web.Script.Serialization;
class TestNativeUdpTelemetry {
 static void Check(bool ok,string text){if(!ok)throw new Exception(text);}
 static void F(byte[] b,int o,float v){Array.Copy(BitConverter.GetBytes(v),0,b,o,4);}
 static byte[] Packet(int id,int size,uint frame,ulong session){var b=new byte[size];Array.Copy(BitConverter.GetBytes((ushort)2025),b,2);b[5]=1;b[6]=(byte)id;Array.Copy(BitConverter.GetBytes(session),0,b,7,8);F(b,15,frame/60f);Array.Copy(BitConverter.GetBytes(frame),0,b,19,4);Array.Copy(BitConverter.GetBytes(frame),0,b,23,4);return b;}
 static byte[] Motion(uint frame,ulong session){var b=Packet(13,273,frame,session);for(int i=0;i<4;i++){F(b,77+i*4,20+i);F(b,93+i*4,(i+1)*.1f);F(b,109+i*4,(i+1)*.01f);F(b,125+i*4,100*(i+1));F(b,141+i*4,200*(i+1));F(b,201+i*4,3000+i*100);}F(b,161,2);F(b,169,20);F(b,197,.1f);return b;}
 static Dictionary<string,object> Map(object o){return new JavaScriptSerializer().Deserialize<Dictionary<string,object>>(new JavaScriptSerializer().Serialize(o));}
 static void I(byte[] bytes,int offset,int value){Array.Copy(BitConverter.GetBytes(value),0,bytes,offset,4);}
 static byte[] Horizon(uint tick,int car=3434,int active=1){
  var bytes=new byte[324];I(bytes,0,active);I(bytes,4,unchecked((int)tick));I(bytes,212,car);
  F(bytes,8,7999.995f);F(bytes,16,6500);F(bytes,20,9.80665f);F(bytes,32,1);F(bytes,40,20);F(bytes,48,.2f);
  F(bytes,256,20);bytes[315]=200;bytes[316]=100;bytes[317]=12;bytes[318]=20;bytes[319]=11;bytes[320]=unchecked((byte)-127);
  for(int i=0;i<4;i++){
   F(bytes,68+4*i,.1f*i);F(bytes,84+4*i,-.5f*i);F(bytes,100+4*i,40+i);
   F(bytes,164+4*i,.2f*i);F(bytes,180+4*i,.7f*i);F(bytes,196+4*i,.01f*i);F(bytes,268+4*i,176+i);
  }
  return bytes;
 }
 static void CheckHorizon(){
  var host=new HorizonPacketStream();var frame=Horizon(uint.MaxValue-5);
  Check(host.Ingest(frame,1000,1001000),"Horizon accepts official 324-byte layout");
  var g=Map(host.Current(1001));var wheels=(System.Collections.IList)g["wheels"];
  Check((string)g["source"]==HorizonPacketStream.Source&&Convert.ToDouble(g["speedKmh"])==72&&
   Convert.ToInt32(g["gear"])==0&&Convert.ToDouble(g["steerInput"])==-1&&Math.Abs(Convert.ToDouble(g["clutch"])-12.0/255.0)<1e-9,
   "Horizon native uses true normalized pedals speed neutral and signed steering");
  var rr=(Dictionary<string,object>)wheels[3];var slip=(Dictionary<string,object>)rr["normalizedSlip"];
  Check(Convert.ToDouble(slip["longitudinal"])==-1.5&&Math.Abs(Convert.ToDouble(slip["lateral"])-.6)<1e-6&&
   rr["ratio"]==null&&rr["angle"]==null&&rr["load"]==null&&Convert.ToDouble(rr["omega"])==43&&
   Math.Abs(Convert.ToDouble(rr["temperatureC"])-81.66666667)<1e-6,"Horizon retains physical and feedback definitions, SI conversion and named corner order");
  Check(!host.Ingest(frame,1002,1001002),"duplicates do not refresh Horizon UDP");
  Check(!host.Ingest(Horizon(uint.MaxValue-6,3434,0),1003,1001003)&&host.Current(1003)!=null,"late pause cannot erase newer data");
  Check(host.Ingest(Horizon(4),1010,1001010),"Horizon producer clock wraps");
  var wrapped=Map(host.Current(1010));Check(Convert.ToInt64(wrapped["sampleTime"])==10&&
   object.Equals(wrapped["streamEpoch"],g["streamEpoch"]),"Horizon wrap preserves continuous producer clock");
  var optional=Horizon(7);F(optional,164,float.NaN);optional[319]=0;
  Check(host.Ingest(optional,1013,1001013)&&Convert.ToInt32(Map(host.Current(1013))["gear"])==-1,
   "an optional invalid corner does not invalidate the native packet or reverse gear");
  Check(!host.Ingest(Horizon(9,3434,0),1014,1001014)&&host.Current(1015)==null,"Horizon stopped driving withdraws active telemetry");
  Check(!host.Ingest(Horizon(8),1015,1001015)&&host.Current(1015)==null,"a pre-pause frame cannot revive the native source");
  Check(host.Ingest(Horizon(10),1016,1001016)&&!object.Equals(Map(host.Current(1016))["streamEpoch"],g["streamEpoch"]),
   "Horizon resume enters a fresh epoch");
  Check(!host.Ingest(Horizon(8),1017,1001017),"late Horizon UDP is rejected");
  Check(!host.Ingest(new byte[300],1200,1001017)&&host.Current(1417)==null,"truncated or frozen native stream expires");
  var invalid=Horizon(11);F(invalid,256,float.PositiveInfinity);
  Check(!host.Ingest(invalid,1420,1001420),"invalid core speed cannot claim the stream");
  Check(host.Ingest(Horizon(1,3435),1425,1001425),"new car may reset producer clock");
  for(uint i=0;i<540;i++)host.RecordTiming(Horizon(i),i,i+2,i+5,(int)i,i%2==0,77);
  var clocks=Map(host.ReadTiming());
  var recordRows=(System.Collections.IList)clocks["records"];
  var firstRecord=(Dictionary<string,object>)recordRows[0];
  var lastRecord=(Dictionary<string,object>)recordRows[511];
  Check(recordRows.Count==512&&Convert.ToInt32(firstRecord["producerTick"])==28&&
   Convert.ToInt32(lastRecord["queuedBytes"])==539&&Convert.ToInt32(lastRecord["waitTicks"])==2&&
   Convert.ToInt32(lastRecord["dispatchTicks"])==3&&Convert.ToInt32(clocks["threadId"])==77,
   "bounded receive diagnostics preserve queue size, timing, wire tick and newest records in order");
  var independent=new HorizonPacketStream(5300);
  Check(independent.Ingest(Horizon(600),2000,1202000,"127.0.0.1:10"),"first healthy relay");
  var originalRelay=Map(independent.Current(2000));
  Check(!independent.Ingest(Horizon(610,3435),2010,1202010,"127.0.0.1:12"),
   "second relay cannot silently mix identities into a healthy stream");
  var noRpm=Horizon(621);F(noRpm,8,float.NaN);
  Check(independent.Ingest(noRpm,2401,1202401,"127.0.0.1:12"),"another relay can take over after expiry with missing RPM");
  var nextRelay=Map(independent.Current(2401));
  var transport=(Dictionary<string,object>)nextRelay["transport"];
  Check(Convert.ToInt32(transport["port"])==5300,"Horizon publishes the actual receiver port");
  Check(nextRelay["maxRpm"]==null&&Convert.ToDouble(nextRelay["speedKmh"])==72&&
   !object.Equals(originalRelay["streamEpoch"],nextRelay["streamEpoch"]),
   "optional RPM stays unknown, receiver takeover starts a clean epoch without losing speed");
 }
 static void Main(string[] args){
  CheckHorizon();
  var s=new MotionPacketStream();
  var world=Packet(0,1349,10,1);F(world,29+12,0);F(world,29+20,20);Array.Copy(BitConverter.GetBytes((short)32767),0,world,29+28,2);Array.Copy(BitConverter.GetBytes((short)32767),0,world,29+30,2);F(world,29+36,1);F(world,29+40,-.5f);s.Ingest(world,1000);
  var car=Packet(6,1352,10,1);F(car,31,.6f);F(car,39,.2f);car[44]=5;Array.Copy(BitConverter.GetBytes((ushort)10000),0,car,45,2);for(int i=0;i<4;i++){F(car,69+i*4,24+i);car[63+i]=80;}s.Ingest(car,1000);
  Check(s.Ingest(Motion(10,1),1000),"native packet accepted");var g=Map(s.Current(1001));var wheels=(System.Collections.IList)g["wheels"];var fl=(Dictionary<string,object>)wheels[0];
  Check((string)g["source"]=="UDP-native-motion"&&Math.Abs(Convert.ToDouble(fl["ratio"])-.3)<1e-6,"wire order and schema normalization");
  Check(Math.Abs(Convert.ToDouble(fl["angle"])+.03)<1e-6&&Convert.ToDouble(fl["fy"])==-300,"native sign normalization");
  Check(Math.Abs(Convert.ToDouble(g["gas"])-.6)<1e-6&&Convert.ToInt32(g["gear"])==5,"native pedals and gear, no slower generic substitution");
  Check(g["roadBasis"]!=null&&g["velocity"]!=null,"matching motion packet exposes actual basis without contact geometry");
  Check(!s.Ingest(Motion(10,1),1010),"duplicates must not renew a native sample");Check(!s.Ingest(Motion(9,1),1011),"late datagrams rejected");
  Check(s.Ingest(Motion(11,1),1016),"next frame accepted");Check(s.Current(1417)==null,"frozen native frame expires even if duplicates arrive");
  Check(!s.Ingest(new byte[100],1418),"truncated packet rejected");var bad=Motion(12,1);bad[0]=0;Check(!s.Ingest(bad,1419),"unknown wire layout is not guessed");
  var optional=Motion(12,1);F(optional,141+8,float.NaN);s.Ingest(optional,1420);g=Map(s.Current(1421));fl=(Dictionary<string,object>)((System.Collections.IList)g["wheels"])[0];Check(fl["fx"]==null&&fl["ratio"]!=null,"optional invalid force does not erase slip");
  Check(s.Ingest(Motion(1,2),1500),"session changes may restart frame numbering");g=Map(s.Current(1501));Check(g["velocity"]==null&&g["gas"]==null,"a new session cannot inherit old world velocity or pedals");
  var pause=Packet(1,753,1,2);pause[43]=1;pause[154]=1;s.Ingest(pause,1502);Check((bool)Map(s.Current(1503))["paused"],"pause state");
  // Missing UDP channels stay absent, not populated from a slower HTTP snapshot.
  var isolated=new MotionPacketStream();isolated.Ingest(Motion(1,4),2000);
  var onlyMotion=Map(isolated.Current(2001));
  Check(onlyMotion["gas"]==null&&onlyMotion["brake"]==null&&onlyMotion["gear"]==null&&onlyMotion["rpm"]==null,"missing car packet only removes its own fields");
  Check(onlyMotion["maxRpm"]==null&&onlyMotion["paused"]==null&&onlyMotion["inMenu"]==null,"unknown settings/states remain unknown, not HTTP substitutions");
  Check(onlyMotion["speedKmh"]!=null&&onlyMotion["wheels"]!=null,"motion remains usable independently of missing car/session/status packets");
  var resume=Packet(1,753,1,4);resume[43]=0;resume[154]=1;isolated.Ingest(resume,2002);
  Check(object.Equals(Map(isolated.Current(2003))["paused"],false),"native resume is not OR-ed with a stale HTTP pause");
  var lifecycle=new MotionPacketStream();
  Check(lifecycle.Ingest(Motion(10,11),3000,1003000),"first motion establishes its session");
  var before=Map(lifecycle.Current(3001));
  Check(Convert.ToInt64(Map(lifecycle.Current(3002))["receivedAt"])==1003000,"rereading never restamps motion arrival");
  var foreignCar=Packet(6,1352,1,12);F(foreignCar,31,.75f);
  lifecycle.Ingest(foreignCar,3003);
  var stillCurrent=Map(lifecycle.Current(3004));
  Check(object.Equals(stillCurrent["streamEpoch"],before["streamEpoch"])&&stillCurrent["gas"]==null,"foreign auxiliary cannot switch an active session");
  var invalid=Motion(1,12);F(invalid,161,float.NaN);F(invalid,165,float.NaN);F(invalid,169,float.NaN);
  var wrongPlayer=Packet(6,1352,1,12);wrongPlayer[27]=1;F(wrongPlayer,91,.9f);
  lifecycle.Ingest(wrongPlayer,3004);
  Check(!lifecycle.Ingest(invalid,3005),"wrong-player speed cannot establish a foreign session");
  lifecycle.Ingest(foreignCar,3006);
  Check(lifecycle.Ingest(Motion(1,12),3007),"valid motion promotes the bounded same-player candidate");
  var switched=Map(lifecycle.Current(3008));
  Check(!object.Equals(switched["streamEpoch"],before["streamEpoch"])&&Math.Abs(Convert.ToDouble(switched["gas"])-.75)<1e-6,"a valid new motion can attach its earlier same-player car packet");
  Check(!lifecycle.Ingest(Motion(11,11),3009)&&!lifecycle.Ingest(Packet(1,753,11,11),3010),"late retired-session motion and auxiliary cannot switch back");

  var staleWorld=Packet(0,1349,1,12);F(staleWorld,29+36,1);
  lifecycle.Ingest(staleWorld,3011);
  lifecycle.Ingest(Motion(8,12),3012);
  var beforeFlashback=Map(lifecycle.Current(3013));
  Check(beforeFlashback["accG"]==null,"fresh-in-wall-time world packet with a mismatched frame cannot supply acceleration");
  var recent=Packet(6,1352,9,12);F(recent,31,.6f);
  var late=Packet(6,1352,8,12);F(late,31,.2f);
  lifecycle.Ingest(recent,3013);lifecycle.Ingest(late,3014);
  Check(Math.Abs(Convert.ToDouble(Map(lifecycle.Current(3015))["gas"])-.6)<1e-6,"older same-kind car frame cannot overwrite newer input");
  var futureWorld=Packet(0,1349,10,12);
  Array.Copy(BitConverter.GetBytes((uint)2),0,futureWorld,19,4);F(futureWorld,15,2/60f);F(futureWorld,29+36,2);
  lifecycle.Ingest(futureWorld,3015);
  var flashed=Motion(10,12);Array.Copy(BitConverter.GetBytes((uint)2),0,flashed,19,4);F(flashed,15,2/60f);
  lifecycle.Ingest(flashed,3016);
  var afterFlashback=Map(lifecycle.Current(3017));
  Check(!object.Equals(afterFlashback["streamEpoch"],beforeFlashback["streamEpoch"])&&afterFlashback["gas"]==null&&
   !lifecycle.Ingest(recent,3018),"a later overall frame with a rewound simulation starts a clean segment");
  var flashbackAcc=(System.Collections.IList)afterFlashback["accG"];
  Check(Convert.ToDouble(flashbackAcc[0])==-2,"a matching world packet that arrived ahead of the flashback motion survives");
  var offline=Packet(1,753,10,12);offline[43]=1;
  lifecycle.Ingest(offline,3019);
  Check(Map(lifecycle.Current(3020))["paused"]==null,"network-only pause does not assert offline pause or resume");
  var noSpeed=Motion(14,12);F(noSpeed,161,float.NaN);F(noSpeed,165,float.NaN);F(noSpeed,169,float.NaN);
  lifecycle.Ingest(noSpeed,3021);
  Check(lifecycle.Current(3022)==null,"an active native packet without any aligned speed does not claim availability");
  lifecycle.Clear();
  Check(lifecycle.Current(3023)==null&&lifecycle.Ingest(Motion(12,12),3024),"transport reset invalidates cached state and allows the current session to recover");
  Check(!object.Equals(Map(lifecycle.Current(3025))["streamEpoch"],afterFlashback["streamEpoch"]),"transport recovery changes the stream epoch");
  if(args.Length>0)File.WriteAllText(args[0],new JavaScriptSerializer().Serialize(g));
  Console.WriteLine("PASS: native wire schema; named wheel order; SI/sign normalization; native pedals; no fabricated geometry; duplicate/out-of-order/truncation handling; per-field failure; expiry; scoped auxiliary packets; flashback; transport reset; pause.");
 }
}
