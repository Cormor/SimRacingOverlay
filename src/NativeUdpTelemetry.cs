using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.Linq;
using System.IO;
using System.IO.Pipes;
using System.Security.AccessControl;
using System.Security.Principal;
using System.Text;
using System.Net;
using System.Net.Sockets;
using System.Runtime.InteropServices;
using System.Threading;

// Wire-layout decoder only. Packet format/version identify the documented
// layout, not a game-name-based vehicle or grip preset.
sealed class MotionPacketStream {
 const long MotionLifetimeMs=400, WorldLifetimeMs=150, CarLifetimeMs=250, SlowLifetimeMs=1500;
 readonly object gate=new object();
 readonly Queue<long> arrivals=new Queue<long>();
 readonly Queue<ulong> retiredSessions=new Queue<ulong>();
 Header? main;
 uint? segmentStart;
 long motionAt,receivedAt;
 int sequence,epoch;
 Dictionary<string,object> motion;
 Supplements active,pending;
 long received,accepted,rejected;
 long? lastUsableAt,lastInspectedAt;
 bool usable;

 struct Header {
  internal ulong Session;
  internal byte Player;
  internal uint Frame,Overall;
  internal double Time;
 }
 sealed class Supplement {
  internal readonly Header Header;
  internal readonly long At;
  internal readonly byte[] Data;
  internal readonly Dictionary<string,object> World;
  internal Supplement(int id,Header header,long at,byte[] data){
   Header=header;At=at;Data=data;
   if(id==0){
    int o=CarOffset(header);
    World=new Dictionary<string,object>{{"worldFrame",(double)header.Overall},
     {"velocity",Floats(data,o+12,3)},{"forward",Dirs(data,o+24)},{"right",Dirs(data,o+30)},
     {"accG",new object[]{F(data,o+36),F(data,o+44),F(data,o+40)}}};
   }
  }
 }
 sealed class Supplements {
  internal readonly Header Owner;
  internal Supplement World,Car,Status,Session;
  internal Supplements(Header owner){Owner=owner;}
  internal void Add(int id,Supplement value){
   switch(id){
    case 0:World=Newest(World,value);break;
    case 1:Session=Newest(Session,value);break;
    case 6:Car=Newest(Car,value);break;
    case 7:Status=Newest(Status,value);break;
   }
  }
  internal Supplements From(Header start){
   return new Supplements(start){World=After(World,start),Car=After(Car,start),
    Status=After(Status,start),Session=After(Session,start)};
  }
  static Supplement After(Supplement value,Header start){
   return value!=null&&FrameDelta(value.Header.Overall,start.Overall)>=0?value:null;
  }
  static Supplement Newest(Supplement prior,Supplement next){
   return prior==null||FrameDelta(next.Header.Overall,prior.Header.Overall)>=0?next:prior;
  }
 }
 static int FrameDelta(uint current,uint prior){return unchecked((int)(current-prior));}
 static bool SamePlayer(Header a,Header b){return a.Session==b.Session&&a.Player==b.Player;}
 static bool Fresh(long at,long now,long lifetime){return now>=at&&now-at<=lifetime;}
 static bool Near(Supplement value,Header main,long now,long lifetime){
  if(value==null||!Fresh(value.At,now,lifetime))return false;
  int overall=FrameDelta(value.Header.Overall,main.Overall);
  int frame=FrameDelta(value.Header.Frame,main.Frame);
  return overall>=-3&&overall<=3&&frame>=-3&&frame<=3;
 }
 bool InSegment(Supplement value,long now,long lifetime){
  return value!=null&&Fresh(value.At,now,lifetime)&&
   (!segmentStart.HasValue||FrameDelta(value.Header.Overall,segmentStart.Value)>=0);
 }
 static double? F(byte[] b,int o){double v=BitConverter.ToSingle(b,o);return double.IsNaN(v)||double.IsInfinity(v)?(double?)null:v;}
 static object[] Floats(byte[] b,int o,int n){return Enumerable.Range(0,n).Select(i=>(object)F(b,o+4*i)).ToArray();}
 static double[] Dirs(byte[] b,int o){return Enumerable.Range(0,3).Select(i=>(double)BitConverter.ToInt16(b,o+2*i)).ToArray();}
 static Dictionary<string,object> DecodeMotion(byte[] b,Header h){
  return new Dictionary<string,object>{{"frameBefore",(double)h.Overall},{"frame",(double)h.Overall},{"time",h.Time},
   {"speedMs",Floats(b,77,4)},{"ratio",Floats(b,93,4)},{"angle",Floats(b,109,4)},{"fy",Floats(b,125,4)},{"fx",Floats(b,141,4)},
   {"localVelocity",Floats(b,161,3)},{"angularVelocity",Floats(b,173,3)},{"roadWheelAngle",F(b,197)},{"load",Floats(b,201,4)}};
 }
 static int CarOffset(Header h){return 29+h.Player*60;}
 static double CarSpeed(Supplement value){return BitConverter.ToUInt16(value.Data,CarOffset(value.Header));}
 static bool HasCoreSpeed(Dictionary<string,object> raw,Header h,Supplements aux,long now){
  if(NativeMotionTelemetry.HasLocalSpeed(raw))return true;
  if(aux==null)return false;
  if(Near(aux.World,h,now,WorldLifetimeMs)&&NativeMotionTelemetry.IsValidSpeed(aux.World.World["velocity"]))return true;
  return Near(aux.Car,h,now,CarLifetimeMs)&&CarSpeed(aux.Car)<=650;
 }
 bool Reject(){rejected++;return false;}
 public bool Ingest(byte[] b,long now,long? observedUtc=null){lock(gate){
  received++;
  if(b==null||b.Length<29||BitConverter.ToUInt16(b,0)!=2025||b[5]!=1||b[27]>=22)return Reject();
  int id=b[6],size=id==0?1349:id==1?753:id==6?1352:id==7?1239:id==13?273:0;
  if(size==0)return false;
  if(b.Length!=size)return Reject();
  var time=F(b,15);
  if(!time.HasValue||time.Value<0)return Reject();
  var h=new Header{Session=BitConverter.ToUInt64(b,7),Player=b[27],Frame=BitConverter.ToUInt32(b,19),
   Overall=BitConverter.ToUInt32(b,23),Time=time.Value};
  if(retiredSessions.Contains(h.Session))return Reject();
  if(id!=13){
   Supplements target;
   if(main.HasValue&&SamePlayer(main.Value,h)){
    if(segmentStart.HasValue&&FrameDelta(h.Overall,segmentStart.Value)<0)return Reject();
    target=active;
   }else{
    if(pending==null||!SamePlayer(pending.Owner,h))pending=new Supplements(h);
    target=pending;
   }
   target.Add(id,new Supplement(id,h,now,b));accepted++;return true;
  }

  bool sameSession=main.HasValue&&main.Value.Session==h.Session;
  if(sameSession&&FrameDelta(h.Overall,main.Value.Overall)<=0)return Reject();
  bool changedPlayer=sameSession&&main.Value.Player!=h.Player;
  bool rewound=sameSession&&(FrameDelta(h.Frame,main.Value.Frame)<0||h.Time<main.Value.Time);
  bool newIdentity=!main.HasValue||!sameSession||changedPlayer||rewound;
  var next=DecodeMotion(b,h);
  if(newIdentity){
   var candidate=pending!=null&&SamePlayer(pending.Owner,h)?pending:null;
   if(rewound&&!changedPlayer)candidate=active.From(h);
   else if(changedPlayer&&candidate!=null)candidate=candidate.From(h);
   if(!HasCoreSpeed(next,h,candidate,now))return Reject();
   if(main.HasValue&&!sameSession){
    retiredSessions.Enqueue(main.Value.Session);
    if(retiredSessions.Count>8)retiredSessions.Dequeue();
   }
   segmentStart=changedPlayer||rewound?(uint?)h.Overall:null;
   active=candidate??new Supplements(h);
   pending=null;arrivals.Clear();epoch++;
  }
  main=h;motion=next;motionAt=now;receivedAt=observedUtc??now;sequence++;
  arrivals.Enqueue(now);
  while(arrivals.Count>0&&!Fresh(arrivals.Peek(),now,1000))arrivals.Dequeue();
  accepted++;return true;
 }}

 public object Current(long now){lock(gate){
  lastInspectedAt=now;usable=false;
  if(!main.HasValue||!Fresh(motionAt,now,MotionLifetimeMs))return null;
  var h=main.Value;
  var raw=new Dictionary<string,object>(motion);
  var world=active.World;
  if(InSegment(world,now,WorldLifetimeMs)&&Near(world,h,now,WorldLifetimeMs))
   foreach(var field in world.World)raw[field.Key]=field.Value;
  object[] wheels=Enumerable.Range(0,4).Select(i=>(object)new Dictionary<string,object>{{"key",new[]{"FL","FR","RL","RR"}[i]}}).ToArray();
  var g=new Dictionary<string,object>{{"available",true},{"packet",sequence},{"sampleTime",receivedAt},{"wheels",wheels},{"carModel",""}};
  var car=active.Car;
  bool carFresh=InSegment(car,now,CarLifetimeMs)&&Near(car,h,now,CarLifetimeMs);
  g["speedKmh"]=null;g["gas"]=null;g["brake"]=null;g["clutch"]=null;g["gear"]=null;g["rpm"]=null;
  if(carFresh){
   var b=car.Data;int o=CarOffset(car.Header);
   double speed=CarSpeed(car);
   g["speedKmh"]=speed<=650?(double?)speed:null;
   g["gas"]=F(b,o+2);g["brake"]=F(b,o+10);g["clutch"]=b[o+14]/100.0;
   g["gear"]=(int)(sbyte)b[o+15];g["rpm"]=(int)BitConverter.ToUInt16(b,o+16);
   int[] order={2,3,0,1};
   for(int i=0;i<4;i++){
    var w=(Dictionary<string,object>)wheels[i];
    w["pressurePsi"]=F(b,o+40+order[i]*4);w["temperatureC"]=(double)b[o+34+order[i]];
   }
  }
  var status=active.Status;
  int? maxRpm=null,absSetting=null,tcSetting=null;
  if(InSegment(status,now,SlowLifetimeMs)){
   int o=29+status.Header.Player*55;
   maxRpm=BitConverter.ToUInt16(status.Data,o+17);tcSetting=status.Data[o];absSetting=status.Data[o+1];
  }
  var session=active.Session;
  // The F1 25 wire definition only supplies gamePaused for network games.
  g["paused"]=InSegment(session,now,SlowLifetimeMs)&&session.Data[154]==1?(bool?)(session.Data[43]!=0):null;
  g["inMenu"]=null;g["maxRpm"]=maxRpm;
  g["statuses"]=new {absActive=(object)null,tcActive=(object)null,escActive=(object)null,absSetting,tcSetting};
  NativeMotionTelemetry.Enrich(g,raw);
  if(!(g["speedKmh"] is double)||!NativeMotionTelemetry.ValidSpeed((double)g["speedKmh"]))return null;
  g["source"]="UDP-native-motion";
  g["streamEpoch"]=h.Session.ToString()+":"+h.Player+":"+epoch;
  g["transport"]=new {kind="loopback-udp",port=20778,receivedHz=arrivals.Count(a=>Fresh(a,now,1000)),packetFormat=2025};
  usable=true;lastUsableAt=motionAt;
  return g;
 }}

 public void Clear(){lock(gate){usable=false;main=null;motion=null;active=null;pending=null;segmentStart=null;arrivals.Clear();}}
 public Dictionary<string,object> Diagnostics(string error,Tuple<string,long> latestError,out object health){lock(gate){
  long now=(long)(Stopwatch.GetTimestamp()*1000.0/Stopwatch.Frequency);
  bool listening=error==null;
  string state=!listening?(error=="Starting"?"unknown":"unavailable"):!main.HasValue?"waiting":
   !Fresh(motionAt,now,MotionLifetimeMs)?"expired":usable&&now-lastUsableAt<=MotionLifetimeMs?"available":"waiting";
  health=new {state,lastSampleAgeMs=now-lastUsableAt,observedAgeMs=now-lastInspectedAt,
   lastMotionAgeMs=sequence>0?(long?)Math.Max(0,now-motionAt):null,
   latestError=latestError==null?null:latestError.Item1,latestErrorAgeMs=latestError==null?(long?)null:Math.Max(0,now-latestError.Item2)};
  return new Dictionary<string,object>{{"listening",listening},{"port",20778},{"error",error},{"received",received},{"accepted",accepted},{"rejected",rejected}};
 }}
}

// Forza Horizon Data Out on the existing SRO loopback listener.
sealed class HorizonPacketStream {
 internal const int PacketSize=324;
 internal const string Source="UDP-Horizon-Data-Out";
 const int LifetimeMs=400;
 readonly object gate=new object();
 internal readonly int Port;
 readonly string channel,transport;
 public HorizonPacketStream(int port=20778,string transport="loopback-udp"){Port=port;this.transport=transport;channel=transport+":"+port;}
 SimHubTelemetry.FrameCache frames=new SimHubTelemetry.FrameCache(Source,LifetimeMs);
 long received,accepted,rejected;
 uint? activeTick,stopTick;
 long lastStopAt;
 string sender;
 internal struct DatagramTiming {
  public long receiveQpc,waitTicks,dispatchTicks;
  public int queuedBytes,packetSize;
  public uint? producerTick;
  public bool accepted;
 }
 readonly DatagramTiming[] timings=new DatagramTiming[512];
 readonly object timingGate=new object();
 int timingIndex,timingCount;
 uint receiverThread;
 internal void RecordTiming(byte[] bytes,long waitStart,long receiveQpc,long endQpc,int queuedBytes,bool usable,uint threadId){
  lock(timingGate){
   receiverThread=threadId;
   timings[timingIndex]=new DatagramTiming {receiveQpc=receiveQpc,waitTicks=receiveQpc-waitStart,
    dispatchTicks=endQpc-receiveQpc,queuedBytes=queuedBytes,packetSize=bytes.Length,
    producerTick=bytes.Length==PacketSize?(uint?)BitConverter.ToUInt32(bytes,4):null,accepted=usable};
   timingIndex=(timingIndex+1)%timings.Length;
   if(timingCount<timings.Length)timingCount++;
  }
 }
 internal object ReadTiming(){
  DatagramTiming[] records;uint tid;
  lock(timingGate){
   records=new DatagramTiming[timingCount];
   int start=(timingIndex-timingCount+timings.Length)%timings.Length;
   int first=Math.Min(timingCount,timings.Length-start);
   Array.Copy(timings,start,records,0,first);
   Array.Copy(timings,0,records,first,timingCount-first);
   tid=receiverThread;
  }
  return new {port=Port,threadId=tid,qpcFrequency=Stopwatch.Frequency,records};
 }
 static int TickDelta(uint next,uint last){return unchecked((int)(next-last));}
 static double? Float(byte[] bytes,int offset){
  double value=BitConverter.ToSingle(bytes,offset);
  return double.IsNaN(value)||double.IsInfinity(value)?(double?)null:value;
 }
 static object[] Floats(byte[] bytes,int offset,int count){
  var result=new object[count];
  for(int i=0;i<count;i++)result[i]=Float(bytes,offset+i*4);
  return result;
 }
 public object Current(long now){lock(gate){return frames.Current(now) as Dictionary<string,object>;}}
 void ClearSession(){
  frames=new SimHubTelemetry.FrameCache(Source,LifetimeMs);
  activeTick=null;stopTick=null;sender=null;
 }
 public void Clear(){lock(gate){ClearSession();}}
 internal Tuple<int,long> StopMarker(){lock(gate){return stopTick.HasValue?Tuple.Create(unchecked((int)stopTick.Value),lastStopAt):null;}}
 public bool Ingest(byte[] bytes,long now,long receivedAt,string endpoint="local"){lock(gate){
  received++;
  if(bytes==null||bytes.Length!=PacketSize){rejected++;return false;}
  int active=BitConverter.ToInt32(bytes,0),car=BitConverter.ToInt32(bytes,212);
  uint tick=BitConverter.ToUInt32(bytes,4);
  double? speed=Float(bytes,256),maxRpm=Float(bytes,8);
  if((active!=0&&active!=1)||active==1&&(car<0||!speed.HasValue||speed<0||speed>650/3.6)){
   rejected++;return false;
  }
  if(sender!=null&&sender!=endpoint){
   if(active==0||frames.Current(now) is Dictionary<string,object>){rejected++;return false;}
   ClearSession();
  }
  if(active==0){
   if(activeTick.HasValue&&TickDelta(tick,activeTick.Value)<0){rejected++;return false;}
   stopTick=tick;lastStopAt=now;
  }else if(stopTick.HasValue&&now-lastStopAt<LifetimeMs&&TickDelta(tick,stopTick.Value)<=0){
   rejected++;return false;
  }
  var packet=new Dictionary<string,object>{
   {"active",active},{"car",car},{"before",tick},{"frame",tick},
   {"speed",speed},{"maxRpm",maxRpm},{"rpm",Float(bytes,16)},
   {"acceleration",Floats(bytes,20,3)},{"localVelocity",Floats(bytes,32,3)},{"angularVelocity",Floats(bytes,44,3)},
   {"suspension",Floats(bytes,68,4)},{"longitudinal",Floats(bytes,84,4)},{"omega",Floats(bytes,100,4)},
   {"rumbleStrip",Enumerable.Range(0,4).Select(i=>(object)BitConverter.ToInt32(bytes,116+i*4)).ToArray()},
   {"lateral",Floats(bytes,164,4)},{"combined",Floats(bytes,180,4)},{"suspensionMeters",Floats(bytes,196,4)},
   {"temperatureRaw",Floats(bytes,268,4)},
   {"temperature",Enumerable.Range(0,4).Select(i=>(object)((Float(bytes,268+i*4)-32)*5/9)).ToArray()},{"gas",(int)bytes[315]},{"brake",(int)bytes[316]},
   {"clutch",(int)bytes[317]},{"handbrake",(int)bytes[318]},{"gear",(int)bytes[319]},
   {"displayGear",bytes[319]==0?"R":bytes[319]==11?"N":null},{"steer",(int)unchecked((sbyte)bytes[320])}
  };
  var sample=frames.Observe(new Dictionary<string,object>{
   {"GameRunning",active==1},{"NewData",new Dictionary<string,object>()},{"HorizonDataOut",packet}
  },now,receivedAt,channel) as Dictionary<string,object>;
  if(sample==null){if(active!=0)rejected++;return false;}
  activeTick=tick;stopTick=null;sender=endpoint;
  sample["transport"]=new {kind=transport,port=Port,packetFormat="horizon-data-out-324"};
  accepted++;return true;
 }}
 public object Diagnostics(long now,out bool live,string error=null){lock(gate){
  live=frames.Current(now) is Dictionary<string,object>;
  var last=frames.LastSampleAt;
  return new {port=Port,listening=error==null,error,state=error!=null?"unavailable":live?"available":frames.Stopped?"stopped":last.HasValue?"expired":"waiting",
   received,accepted,rejected,lastSampleAgeMs=last.HasValue?(long?)Math.Max(0,now-last.Value):null};
 }}
}

static class NativeUdpTelemetry {
 static readonly MotionPacketStream stream=new MotionPacketStream();
 static readonly HorizonPacketStream horizon=new HorizonPacketStream();
 static readonly HorizonUdpRelay directRelay=new HorizonUdpRelay();
 static HorizonPacketStream forwardedHorizon;
 static volatile HorizonPacketStream copiedHorizon;
 static readonly object copySelection=new object();
 static string recentCopyCar;
 static uint recentCopyTick;
 static long recentCopyAt=-1000;
 static bool copyStopped;
 static volatile Tuple<int,long> copyStop;
 [DllImport("kernel32.dll",SetLastError=true)] static extern bool GetNamedPipeClientProcessId(Microsoft.Win32.SafeHandles.SafePipeHandle pipe,out uint processId);
 [DllImport("kernel32.dll",SetLastError=true)] static extern IntPtr OpenProcess(uint access,bool inherit,uint processId);
 [DllImport("kernel32.dll",CharSet=CharSet.Unicode,SetLastError=true)] static extern bool QueryFullProcessImageName(IntPtr process,uint flags,StringBuilder file,ref int size);
 [DllImport("kernel32.dll")] static extern bool CloseHandle(IntPtr handle);

 static volatile string forwardedError="Starting";
 // Null means the listener is open; the startup state is not yet listening.
 static volatile string listenerError="Starting";
 static volatile Tuple<string,long> lastListenerError;
 [DllImport("kernel32.dll")] static extern uint GetCurrentThreadId();
 public static object HorizonTiming(){
  var relay=forwardedHorizon;
  var copy=copiedHorizon;
  return new {standard=horizon.ReadTiming(),forward=relay==null?null:relay.ReadTiming(),copy=copy==null?null:copy.ReadTiming()};
 }
 static void ObserveHorizon(HorizonPacketStream target,UdpClient udp,byte[] data,IPEndPoint sender,
   long waitStart,long arrived,uint threadId){
  int queued=-1;
  try{queued=udp.Available;}catch(SocketException){}
  bool accepted=target.Ingest(data,(long)(arrived*1000.0/Stopwatch.Frequency),
   DateTimeOffset.UtcNow.ToUnixTimeMilliseconds(),sender.ToString());
  target.RecordTiming(data,waitStart,arrived,Stopwatch.GetTimestamp(),queued,accepted,threadId);
 }
 internal static long ClockMs(){return (long)(Stopwatch.GetTimestamp()*1000.0/Stopwatch.Frequency);}
 internal static void ConfigureHorizonRelay(bool enabled,int listenPort,int forwardPort){
  var fallback=forwardedHorizon;
  directRelay.Configure(enabled,listenPort,forwardPort,fallback==null?0:fallback.Port);
 }
 internal static object HorizonRelayState(){return directRelay.State(ClockMs());}
 static Dictionary<string,object> SelectHorizon(long now){
  var copy=copiedHorizon;
  var direct=copy==null?null:copy.Current(now) as Dictionary<string,object>;
  var relay=forwardedHorizon;
  var fallback=((relay==null?null:relay.Current(now))??horizon.Current(now)) as Dictionary<string,object>;
  lock(copySelection){
   var stopped=copyStop;
   if(stopped!=null&&stopped.Item2>=recentCopyAt){recentCopyAt=stopped.Item2;recentCopyTick=unchecked((uint)stopped.Item1);copyStopped=true;}
   if(direct!=null){
    recentCopyCar=(string)direct["carModel"];recentCopyTick=Convert.ToUInt32(direct["nativePacket"]);
    recentCopyAt=now;copyStopped=false;return direct;
   }
   if(fallback!=null&&now-recentCopyAt<400&&Equals(fallback["carModel"],recentCopyCar)){
    int delta=unchecked((int)(Convert.ToUInt32(fallback["nativePacket"])-recentCopyTick));
    if(delta<0||copyStopped&&delta==0)return null;
   }
   return fallback;
  }
 }
 public static object Current(){
  long now=ClockMs();
  return stream.Current(now)??directRelay.Choose(now,SelectHorizon(now));
 }
 public static Dictionary<string,object> Diagnostics(out object health){
  object f1Health;bool horizonLive;
  var result=stream.Diagnostics(listenerError,lastListenerError,out f1Health);
  long now=ClockMs();
  var horizonHealth=horizon.Diagnostics(now,out horizonLive,listenerError);
  result["horizon"]=horizonHealth;
  result["horizonRelay"]=directRelay.State(now,true);
  bool f1Live=stream.Current(now)!=null;
  health=horizonLive&&!f1Live?horizonHealth:f1Health;
  var relay=forwardedHorizon;
  if(relay!=null){
   bool forwardedLive;
   var relayHealth=relay.Diagnostics(now,out forwardedLive,forwardedError);
   result["horizonForward"]=relayHealth;
   if(forwardedLive&&!f1Live)health=relayHealth;
  }
  var copy=copiedHorizon;
  if(copy!=null){
   bool copyLive;
   var copyHealth=copy.Diagnostics(now,out copyLive);
   result["horizonCopy"]=copyHealth;
   if(copyLive&&!f1Live)health=copyHealth;
  }
  return result;
 }
 public static void Start(int horizonForwardPort=0){
  new Thread(Listen){IsBackground=true,Name="read-only native UDP telemetry"}.Start();
  new Thread(ListenCopy){IsBackground=true,Name="read-only FH6 loopback copy"}.Start();
  if(horizonForwardPort<=0||horizonForwardPort==20778)return;
  forwardedHorizon=new HorizonPacketStream(horizonForwardPort);
  new Thread(ListenForward){IsBackground=true,Name="Horizon UDP forward receiver"}.Start();
 }
 [DllImport("kernel32.dll",CharSet=CharSet.Unicode,SetLastError=true)]
 static extern Microsoft.Win32.SafeHandles.SafeFileHandle CreateFileW(string path,uint access,uint share,IntPtr security,uint creation,uint flags,IntPtr template);
 [DllImport("kernel32.dll",CharSet=CharSet.Unicode,SetLastError=true)]
 static extern uint GetFinalPathNameByHandleW(Microsoft.Win32.SafeHandles.SafeFileHandle file,StringBuilder path,uint capacity,uint flags);
 static string CanonicalPath(string path){
  if(string.IsNullOrWhiteSpace(path))return "";
  string full=Path.GetFullPath(path).TrimEnd(Path.DirectorySeparatorChar);
  try{
   if(File.Exists(full)||Directory.Exists(full)){
    using(var h=CreateFileW(full,0,7,IntPtr.Zero,3,0x02000000,IntPtr.Zero)){
     if(!h.IsInvalid){
      var sb=new StringBuilder(512);
      uint n=GetFinalPathNameByHandleW(h,sb,(uint)sb.Capacity,0);
      if(n>=sb.Capacity){sb.Capacity=(int)n+1;n=GetFinalPathNameByHandleW(h,sb,(uint)sb.Capacity,0);}
      if(n>0&&n<sb.Capacity){
       string s=sb.ToString();
       if(s.StartsWith(@"\\?\UNC\",StringComparison.OrdinalIgnoreCase))s=@"\\"+s.Substring(8);
       else if(s.StartsWith(@"\\?\",StringComparison.Ordinal))s=s.Substring(4);
       return s.TrimEnd(Path.DirectorySeparatorChar);
      }
     }
    }
   }
  }catch{}
  return full;
 }
 static string CopyPipeName(){
  using(var sha=System.Security.Cryptography.SHA256.Create()){
   string root=CanonicalPath(Path.Combine(AppDomain.CurrentDomain.BaseDirectory,"..")).ToUpperInvariant();
   return "SimRacingOverlay-HorizonInput-"+BitConverter.ToString(sha.ComputeHash(Encoding.UTF8.GetBytes(root)),0,12).Replace("-","");
  }
 }
 static bool ExpectedCopy(NamedPipeServerStream pipe){
  uint pid;
  if(!GetNamedPipeClientProcessId(pipe.SafePipeHandle,out pid))return false;
  IntPtr process=OpenProcess(0x1000,false,pid);
  if(process==IntPtr.Zero)return false;
  try{
   var actual=new StringBuilder(2048);int capacity=actual.Capacity;
   if(!QueryFullProcessImageName(process,0,actual,ref capacity))return false;
   string expected=Path.Combine(AppDomain.CurrentDomain.BaseDirectory,"SimRacingHorizonLocalCopy.exe");
   return string.Equals(CanonicalPath(actual.ToString()),CanonicalPath(expected),StringComparison.OrdinalIgnoreCase);
  }finally{CloseHandle(process);}
 }
 static bool ReadExactly(Stream source,byte[] buffer){
  for(int offset=0;offset<buffer.Length;){
   int count=source.Read(buffer,offset,buffer.Length-offset);
   if(count==0)return false;
   offset+=count;
  }
  return true;
 }
 static void ListenCopy(){
  var access=new PipeSecurity();
  using(var owner=WindowsIdentity.GetCurrent())access.AddAccessRule(new PipeAccessRule(owner.User,PipeAccessRights.FullControl,AccessControlType.Allow));
  access.AddAccessRule(new PipeAccessRule(new SecurityIdentifier(WellKnownSidType.BuiltinAdministratorsSid,null),PipeAccessRights.ReadWrite,AccessControlType.Allow));
  string name=CopyPipeName();
  while(true){
   try{
    using(var pipe=new NamedPipeServerStream(name,PipeDirection.In,1,PipeTransmissionMode.Byte,PipeOptions.None,1024,0,access)){
     pipe.WaitForConnection();
     var header=new byte[2];
     if(!ExpectedCopy(pipe)||!ReadExactly(pipe,header))continue;
     int port=BitConverter.ToUInt16(header,0);
     if(port==0)continue;
     var target=new HorizonPacketStream(port,"loopback-copy");
     copiedHorizon=target;
     var frame=new byte[HorizonPacketStream.PacketSize];uint tid=GetCurrentThreadId();
     while(true){
      long waiting=Stopwatch.GetTimestamp();
      if(!ReadExactly(pipe,frame))break;
      long arrival=Stopwatch.GetTimestamp(),now=(long)(arrival*1000.0/Stopwatch.Frequency);
      bool accepted=target.Ingest(frame,now,DateTimeOffset.UtcNow.ToUnixTimeMilliseconds(),"local-copy");
      var stopped=target.StopMarker();
      if(stopped!=null)copyStop=stopped;
      target.RecordTiming(frame,waiting,arrival,Stopwatch.GetTimestamp(),0,accepted,tid);
     }
    }
   }catch(IOException){}catch(UnauthorizedAccessException){return;}
   finally{copiedHorizon=null;}
  }
 }
 static void ListenForward(){
  var relay=forwardedHorizon;
  int retryMs=1000;
  while(true){
   try{
    using(var udp=new UdpClient()){
     udp.Client.ExclusiveAddressUse=true;
     udp.Client.Bind(new IPEndPoint(IPAddress.Loopback,relay.Port));
     forwardedError=null;retryMs=1000;
     var remote=new IPEndPoint(IPAddress.Any,0);uint threadId=GetCurrentThreadId();
     while(true){
      long waitStart=Stopwatch.GetTimestamp();
      var data=udp.Receive(ref remote);
      long arrived=Stopwatch.GetTimestamp();
      if(IPAddress.IsLoopback(remote.Address))ObserveHorizon(relay,udp,data,remote,waitStart,arrived,threadId);
     }
    }
   }catch(SocketException e){
    forwardedError=e.SocketErrorCode==SocketError.AddressAlreadyInUse||e.SocketErrorCode==SocketError.AccessDenied?"port-in-use":"udp-socket-error";
    relay.Clear();
    Thread.Sleep(retryMs);
    retryMs=Math.Min(retryMs*2,4000);
   }
  }
 }
 static void Listen(){
  while(true){
   try{
    using(var udp=new UdpClient()){
     udp.Client.ExclusiveAddressUse=true;
     udp.Client.Bind(new IPEndPoint(IPAddress.Loopback,20778));
     listenerError=null;
     var remote=new IPEndPoint(IPAddress.Any,0);uint threadId=GetCurrentThreadId();
     while(true){
      long waitStart=Stopwatch.GetTimestamp();
      var data=udp.Receive(ref remote);
      long arrived=Stopwatch.GetTimestamp();
      if(!IPAddress.IsLoopback(remote.Address))continue;
      if(data.Length==HorizonPacketStream.PacketSize)ObserveHorizon(horizon,udp,data,remote,waitStart,arrived,threadId);
      else stream.Ingest(data,(long)(arrived*1000.0/Stopwatch.Frequency),DateTimeOffset.UtcNow.ToUnixTimeMilliseconds());
     }
    }
   }catch(SocketException e){
    string error=e.SocketErrorCode==SocketError.AddressAlreadyInUse?"port-in-use":"udp-socket-error";
    lastListenerError=Tuple.Create(error,ClockMs());listenerError=error;stream.Clear();horizon.Clear();
    Thread.Sleep(1000);
   }
  }
 }
}
