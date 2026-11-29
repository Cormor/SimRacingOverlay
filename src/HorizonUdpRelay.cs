using System;
using System.Collections.Generic;
using System.Net;
using System.Net.Sockets;
using System.Threading;

internal sealed class HorizonUdpRelay {
 const int DefaultListen=20067,DefaultForward=20066,FreshMs=400;
 readonly object gate=new object();
 bool enabled;
 int listenPort=DefaultListen,forwardPort=DefaultForward;
 string error;
 Session session;
 long recentAt=-FreshMs;
 string recentCar;
 uint recentTick;
 bool stopped;

 sealed class Session {
  internal readonly UdpClient Socket,Sender;
  internal readonly HorizonPacketStream Input;
  internal IPEndPoint Destination;
  internal long LastSend=-FreshMs;
  internal long Sent;
  internal string SendError;

  internal Session(int port,int output){
   Socket=new UdpClient();
   try{
    Socket.Client.ExclusiveAddressUse=true;
    Socket.Client.Bind(new IPEndPoint(IPAddress.Loopback,port));
    Sender=new UdpClient();
    Sender.Client.Blocking=false;
   }catch{Socket.Dispose();throw;}
   Input=new HorizonPacketStream(port,"loopback-relay");
   Destination=new IPEndPoint(IPAddress.Loopback,output);
  }
  internal void Close(){Socket.Dispose();Sender.Dispose();}
 }

 internal static string PortError(int listen,int output,int reserved){
  if(listen<1||listen>65535||output<1||output>65535)return "端口须为 1–65535 的整数。";
  if(listen==output)return "接收端口与转发端口不能相同。";
  if(HorizonGameEndpoint.IsGamePort(listen))return "接收端口不能使用游戏的发送端口范围 5200–5300。";
  if(listen==20778||output==20778||listen==reserved||output==reserved)return "请选择一个未被 SRO 其它遥测入口使用的端口。";
  return null;
 }
 internal void Configure(bool use,int listen,int output,int reserved){
  lock(gate){
   var issue=PortError(listen,output,reserved);
   if(use&&issue==null&&session!=null&&listen==listenPort){
    if(output!=forwardPort){
     session.Destination=new IPEndPoint(IPAddress.Loopback,output);
     session.LastSend=-FreshMs;
     session.SendError=null;
    }
    forwardPort=output;
    return;
   }
   var old=session;session=null;
   if(old!=null)old.Close();
   enabled=use;listenPort=listen;forwardPort=output;error=null;
   if(!use)return;
   if(issue!=null){error=issue;return;}
   Session active;
   try{active=new Session(listen,output);}
   catch(SocketException ex){
    error=ex.SocketErrorCode==SocketError.AddressAlreadyInUse||ex.SocketErrorCode==SocketError.AccessDenied
     ?"接收端口已被占用或无法绑定。":"无法启动 UDP 接收。";
    return;
   }
   session=active;
   new Thread(()=>Receive(active)){IsBackground=true,Name="FH6 local UDP relay"}.Start();
  }
 }

 void Receive(Session active){
  using(var owned=new HorizonGameEndpoint()){
   var source=new IPEndPoint(IPAddress.Any,0);
   while(true){
    byte[] packet;
    try{packet=active.Socket.Receive(ref source);}
    catch(ObjectDisposedException){return;}
    catch(SocketException){
     lock(gate)if(ReferenceEquals(active,session)){
      session=null;active.Close();error="UDP 接收中断，请重新启用。";
     }
     return;
    }
    if(!source.Address.Equals(IPAddress.Loopback)||!HorizonGameEndpoint.IsGamePort(source.Port)||
       packet.Length!=HorizonPacketStream.PacketSize||!owned.Matches(source.Port))continue;
    int running=BitConverter.ToInt32(packet,0);
    if(running!=0&&running!=1)continue;
    lock(gate){
     if(!ReferenceEquals(active,session))return;
     long now=NativeUdpTelemetry.ClockMs();
     // The datagram itself is relayed, including valid pause and same-tick packets.
     // Only the HUD stream applies the normal decoder timing rules.
     try{
      active.Sender.Send(packet,packet.Length,active.Destination);
      active.Sent++;active.LastSend=now;active.SendError=null;
     }catch(SocketException){active.SendError="本机 UDP 转发失败，HUD 仍可使用收到的数据。";}
     bool accepted=active.Input.Ingest(packet,now,DateTimeOffset.UtcNow.ToUnixTimeMilliseconds(),source.ToString());
     if(accepted){
      var sample=(Dictionary<string,object>)active.Input.Current(now);
      recentCar=(string)sample["carModel"];recentTick=Convert.ToUInt32(sample["nativePacket"]);recentAt=now;stopped=false;
     }else if(running==0){
      var stop=active.Input.StopMarker();
      if(stop!=null&&stop.Item2==now){recentTick=unchecked((uint)stop.Item1);recentAt=now;stopped=true;}
     }
    }
   }
  }
 }

 internal Dictionary<string,object> Choose(long now,Dictionary<string,object> alternate){
  lock(gate){
   var direct=session==null?null:session.Input.Current(now) as Dictionary<string,object>;
   if(direct!=null)return direct;
   if(alternate!=null&&now-recentAt<FreshMs&&Equals(alternate["carModel"],recentCar)){
    int delta=unchecked((int)(Convert.ToUInt32(alternate["nativePacket"])-recentTick));
    if(delta<0||stopped&&delta==0)return null;
   }
   return alternate;
  }
 }

 internal object State(long now,bool metrics=false){
  lock(gate){
   var issue=error??(session==null?null:session.SendError);
   string phase=!enabled?"disabled":issue!=null?"error":session!=null&&now-session.LastSend<FreshMs?"relaying":"listening";
   var result=new Dictionary<string,object>{{"enabled",enabled},{"listenPort",listenPort},{"forwardPort",forwardPort},{"phase",phase}};
   if(issue!=null)result["error"]=issue;
   if(metrics)result["sent"]=session==null?0:session.Sent;
   return result;
  }
 }
}
