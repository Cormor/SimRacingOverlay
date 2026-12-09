using System;
using System.Diagnostics;
using System.IO;
using System.IO.Pipes;
using System.Net;
using System.Net.Sockets;
using System.Runtime.InteropServices;
using System.Security.Principal;
using System.ComponentModel;
using System.Text;
using System.Text.RegularExpressions;
using System.Threading;

static class HorizonLocalCopy {
 const string PipeName="SimRacingOverlay-HorizonInput";
 const int PacketSize=324;
 static readonly string Runtime=AppDomain.CurrentDomain.BaseDirectory;

 [DllImport("kernel32.dll",SetLastError=true)]
 static extern bool GetNamedPipeServerProcessId(Microsoft.Win32.SafeHandles.SafePipeHandle pipe,out uint pid);
 [DllImport("kernel32.dll",SetLastError=true)]
 static extern IntPtr OpenProcess(uint access,bool inherit,uint pid);
 [DllImport("kernel32.dll",SetLastError=true)]
 static extern bool CloseHandle(IntPtr handle);
 [DllImport("kernel32.dll",CharSet=CharSet.Unicode,SetLastError=true)]
 static extern bool QueryFullProcessImageName(IntPtr process,int flags,StringBuilder name,ref int size);
 [DllImport("kernel32.dll",CharSet=CharSet.Unicode,SetLastError=true)]
 static extern Microsoft.Win32.SafeHandles.SafeFileHandle CreateFileW(string path,uint access,uint share,IntPtr security,uint creation,uint flags,IntPtr template);
 [DllImport("kernel32.dll",CharSet=CharSet.Unicode,SetLastError=true)]
 static extern uint GetFinalPathNameByHandleW(Microsoft.Win32.SafeHandles.SafeFileHandle file,StringBuilder path,uint capacity,uint flags);
 [StructLayout(LayoutKind.Sequential)]
 struct ProcessBasicInformation {
  public IntPtr Reserved1,PebBaseAddress,Reserved2_0,Reserved2_1,UniqueProcessId,InheritedFromUniqueProcessId;
 }
 [DllImport("ntdll.dll")]
 static extern int NtQueryInformationProcess(IntPtr process,int infoClass,ref ProcessBasicInformation info,int length,out int returnLength);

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
 static string ProcessImagePath(int pid){
  IntPtr h=OpenProcess(0x1000,false,(uint)pid);
  if(h==IntPtr.Zero)return null;
  try{
   var sb=new StringBuilder(2048);int cap=sb.Capacity;
   return QueryFullProcessImageName(h,0,sb,ref cap)?sb.ToString():null;
  }finally{CloseHandle(h);}
 }
 static int ParentProcessId(int pid){
  IntPtr h=OpenProcess(0x1000,false,(uint)pid);
  if(h==IntPtr.Zero)return -1;
  try{
   var pbi=new ProcessBasicInformation();int ret=0;
   return NtQueryInformationProcess(h,0,ref pbi,Marshal.SizeOf(typeof(ProcessBasicInformation)),out ret)==0
    ?pbi.InheritedFromUniqueProcessId.ToInt32():-1;
  }finally{CloseHandle(h);}
 }

 static int Big16(byte[] bytes,int offset){return (bytes[offset]<<8)|bytes[offset+1];}

 // Only copy the live local FH6 upstream packet, before Pit House forwards it.
 static int FindPayload(byte[] bytes,int count,int targetPort,out int sourcePort){
  sourcePort=0;
  if(count<28 || (bytes[0]>>4)!=4 || bytes[9]!=17 ||
     BitConverter.ToUInt32(bytes,12)!=0x0100007f || BitConverter.ToUInt32(bytes,16)!=0x0100007f) return -1;
  int header=(bytes[0]&15)*4;
  int payload=header+8;
  if(header<20 || count<payload+PacketSize || Big16(bytes,2)!=payload+PacketSize ||
     (Big16(bytes,6)&0x3fff)!=0 || Big16(bytes,header+2)!=targetPort || Big16(bytes,header+4)!=PacketSize+8) return -1;
  sourcePort=Big16(bytes,header);
  int active=BitConverter.ToInt32(bytes,payload);
  return HorizonGameEndpoint.IsGamePort(sourcePort)&&(active==0||active==1)?payload:-1;
 }

 static bool BridgeMatches(Process process, string path){
  try{
   string actual=ProcessImagePath(process.Id)??process.MainModule.FileName;
   return string.Equals(CanonicalPath(actual),CanonicalPath(path),StringComparison.OrdinalIgnoreCase);
  }catch(InvalidOperationException){return false;}catch(System.ComponentModel.Win32Exception){return false;}
 }
 static bool HostAuthorized(Process host, Process bridge){
  // Primary check: caller is the direct parent that spawned our same-directory SimRacingBridge.exe (works for any portable/installed path).
  if(ParentProcessId(bridge.Id)==host.Id){
   try{
    if(host.StartTime<=bridge.StartTime.AddSeconds(1))return true;
   }catch(InvalidOperationException){}catch(System.ComponentModel.Win32Exception){return true;}
  }
  // Backward compatibility: legacy Electron layout runtime\electron\SimRacingOverlay.exe.
  string electron=Path.Combine(Runtime,"electron","SimRacingOverlay.exe");
  return File.Exists(electron)&&BridgeMatches(host,electron);
 }
 static Process FindBridge(){
  string path=Path.Combine(Runtime,"SimRacingBridge.exe");
  Process result=null;
  foreach(var process in Process.GetProcessesByName("SimRacingBridge")){
   if(result==null&&BridgeMatches(process,path))result=process;
   else process.Dispose();
  }
  if(result==null)throw new InvalidOperationException("Start SimRacingOverlay first.");
  return result;
 }

 sealed class Control {
  internal sealed class Request {
   internal readonly int Port,Serial;
   internal readonly CancellationTokenSource Stop=new CancellationTokenSource();
   internal Request(int port,int serial){Port=port;Serial=serial;}
  }
  readonly object gate=new object();
  Socket raw;
  NamedPipeClientStream data;
  Request current;

  internal void Change(int next,int serial=0){
   lock(gate){
    if(current!=null&&current.Port<0)return;
    if(current!=null)current.Stop.Cancel();
    current=new Request(next,serial);
    if(raw!=null){raw.Dispose();raw=null;}
    if(data!=null){data.Dispose();data=null;}
    Monitor.PulseAll(gate);
   }
  }
  internal bool Active(Request request){lock(gate)return ReferenceEquals(current,request);}
  internal bool Attach(Socket observer,NamedPipeClientStream pipe,Request expected){
   lock(gate){
    if(!ReferenceEquals(current,expected))return false;
    raw=observer;data=pipe;
    return true;
   }
  }
  internal void Detach(Socket observer){lock(gate){if(raw==observer){raw=null;data=null;}}}
  internal void Read(StreamReader reader){
   try{
    for(string line=reader.ReadLine();line!=null;line=reader.ReadLine()){
     int requested,serial;
     string[] halves=line.Split(' ');
     if(halves.Length!=2||!Int32.TryParse(halves[0],out serial)||serial<1||
        !Int32.TryParse(halves[1],out requested)||requested<1||requested>65535)break;
     Change(requested,serial);
    }
   }catch(IOException){}catch(ObjectDisposedException){}
   finally{Change(-1);}
  }
  internal Request Await(){
   lock(gate){while(current==null)Monitor.Wait(gate);return current;}
  }
 }

 static string DataPipeName(){
  using(var sha=System.Security.Cryptography.SHA256.Create()){
   string root=CanonicalPath(Path.Combine(Runtime,"..")).ToUpperInvariant();
   return PipeName+"-"+BitConverter.ToString(sha.ComputeHash(Encoding.UTF8.GetBytes(root)),0,12).Replace("-","");
  }
 }
 static void CopyPort(Control commands,Control.Request request,StreamWriter status,HorizonGameEndpoint game,int bridgePid){
  int port=request.Port;
  using(var observer=new Socket(AddressFamily.InterNetwork,SocketType.Raw,ProtocolType.IP))
  using(var pipe=new NamedPipeClientStream(".",DataPipeName(),PipeDirection.Out,PipeOptions.Asynchronous,TokenImpersonationLevel.Identification)){
   if(!commands.Attach(observer,pipe,request))return;
   try{
    pipe.Connect(8000);
    uint serverPid;
    if(!GetNamedPipeServerProcessId(pipe.SafePipeHandle,out serverPid)||serverPid!=bridgePid)throw new IOException("Data pipe belongs to an unexpected process.");
    byte[] header=BitConverter.GetBytes((ushort)port);
    pipe.WriteAsync(header,0,header.Length,request.Stop.Token).GetAwaiter().GetResult();
    observer.Bind(new IPEndPoint(IPAddress.Loopback,0));
    observer.ReceiveTimeout=200;
    observer.IOControl(IOControlCode.ReceiveAll,BitConverter.GetBytes(3),null);
    status.WriteLine("waiting "+request.Serial+" "+port);
    var bytes=new byte[65536];
    EndPoint remote=new IPEndPoint(IPAddress.Any,0);
    var timer=Stopwatch.StartNew();
    long last=0;
    bool flowing=false;
    while(commands.Active(request)){
     try{
      int size=observer.ReceiveFrom(bytes,ref remote),source;
      int payload=FindPayload(bytes,size,port,out source);
      if(payload>=0&&game.Matches(source)&&commands.Active(request)){
       pipe.WriteAsync(bytes,payload,PacketSize,request.Stop.Token).GetAwaiter().GetResult();
       last=timer.ElapsedMilliseconds;
       bool active=BitConverter.ToInt32(bytes,payload)==1;
       if(flowing!=active){
        flowing=active;
        status.WriteLine((active?"capturing ":"waiting ")+request.Serial+" "+port);
       }
      }
     }catch(SocketException error){if(error.SocketErrorCode!=SocketError.TimedOut)throw;}
     if(flowing&&timer.ElapsedMilliseconds-last>=400){flowing=false;status.WriteLine("waiting "+request.Serial+" "+port);}
    }
   }catch(ObjectDisposedException){if(commands.Active(request))throw;}
   catch(SocketException){if(commands.Active(request))throw;}
   catch(IOException){if(commands.Active(request))throw;}
   catch(OperationCanceledException){if(commands.Active(request))throw;}
   finally{commands.Detach(observer);}
  }
 }
 static string ControlPipeName(int pid,string nonce){return "SimRacingOverlay-FH6-Control-"+pid+"-"+nonce;}
 static int Capture(int pid,string nonce){
  using(var bridge=FindBridge())
  using(var host=Process.GetProcessById(pid))
  using(var pipe=new NamedPipeClientStream(".",ControlPipeName(pid,nonce),PipeDirection.InOut,PipeOptions.None,TokenImpersonationLevel.Identification))
  using(var game=new HorizonGameEndpoint()){
   if(!HostAuthorized(host,bridge))return 2;
   pipe.Connect(8000);
   uint controlPid;
   if(!GetNamedPipeServerProcessId(pipe.SafePipeHandle,out controlPid)||controlPid!=pid)return 2;
   using(var reader=new StreamReader(pipe,Encoding.ASCII))
   using(var status=new StreamWriter(pipe,Encoding.ASCII,1024,true)){status.AutoFlush=true;
    var commands=new Control();
    bridge.Exited+=delegate{commands.Change(-1);};
    bridge.EnableRaisingEvents=true;
    var controlThread=new Thread(()=>commands.Read(reader)){IsBackground=true,Name="SRO FH6 capture control"};
    controlThread.Start();
    try{
     var request=commands.Await();
     while(request.Port>0){CopyPort(commands,request,status,game,bridge.Id);request=commands.Await();}
     return 0;
    }catch(Exception error){
     try{status.WriteLine("error "+error.GetType().Name);}catch(IOException){}
     return 1;
    }
   }
  }
 }
 static int Main(string[] args){
  int pid;
  if(args.Length!=3||!Int32.TryParse(args[1],out pid)||pid<1||!Regex.IsMatch(args[2],"^[a-f0-9]{32}$"))return 2;
  if(args[0]=="elevate"){
   try{
    using(Process.Start(new ProcessStartInfo(typeof(HorizonLocalCopy).Assembly.Location,"capture "+pid+" "+args[2])
     {UseShellExecute=true,Verb="runas",WorkingDirectory=Runtime})){}
    return 0;
   }catch(Win32Exception error){return error.NativeErrorCode;}
  }
  if(args[0]!="capture")return 2;
  try{return Capture(pid,args[2]);}
  catch(Exception){return 1;}
 }
}
