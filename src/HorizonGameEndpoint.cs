using System;
using System.Diagnostics;
using System.Runtime.InteropServices;

internal sealed class HorizonGameEndpoint : IDisposable {
 [DllImport("iphlpapi.dll")]
 static extern uint GetExtendedUdpTable(IntPtr buffer,ref int size,bool order,int family,int tableClass,uint reserved);
  Process owner;
  volatile bool exited;
  int lastPort;
  long lastCheck=-1000,lastVerified=-1000;
  readonly Stopwatch timer=Stopwatch.StartNew();

  internal static bool IsGamePort(int port){return port>=5200&&port<=5300;}

 public bool Matches(int port){
   long now=timer.ElapsedMilliseconds;
   if(!exited&&now-lastVerified<1000)return lastPort==port;
   if(now-lastCheck<250)return false;
   lastCheck=now;
   var candidate=FindOwner(port);
   if(candidate==null)return false;
   if(owner!=null)owner.Dispose();
   owner=candidate;lastPort=port;exited=false;
   owner.Exited+=delegate(object sender,EventArgs args){if(ReferenceEquals(owner,sender))exited=true;};
   try{owner.EnableRaisingEvents=true;}
   catch(InvalidOperationException){exited=true;}
   catch(System.ComponentModel.Win32Exception){exited=true;}
   if(!exited)lastVerified=now;
   return !exited;
  }

  static Process FindOwner(int port){
   // MIB_UDPROW_OWNER_PID is three DWORDs. The low 16 bits of the
   // documented port DWORD use network byte order on Windows.
   int size=0;
   const int IPv4=2, OwnerPid=1;
   if(GetExtendedUdpTable(IntPtr.Zero,ref size,false,IPv4,OwnerPid,0)!=122 || size<4)return null;
   IntPtr table=Marshal.AllocHGlobal(size);
   try{
    if(GetExtendedUdpTable(table,ref size,false,IPv4,OwnerPid,0)!=0)return null;
    int rows=Math.Min(Marshal.ReadInt32(table),(size-4)/12);
    for(int i=0;i<rows;i++){
     int row=4+i*12, address=Marshal.ReadInt32(table,row);
     if((address!=0&&address!=0x0100007f)||(Marshal.ReadByte(table,row+4)*256+Marshal.ReadByte(table,row+5))!=port)continue;
     Process candidate=null;
     try{
      candidate=Process.GetProcessById(Marshal.ReadInt32(table,row+8));
      if(string.Equals(candidate.ProcessName,"forzahorizon6",StringComparison.OrdinalIgnoreCase)&&!candidate.HasExited)return candidate;
     }catch(ArgumentException){}catch(InvalidOperationException){}catch(System.ComponentModel.Win32Exception){}
     if(candidate!=null)candidate.Dispose();
    }
    return null;
   }finally{Marshal.FreeHGlobal(table);}
  }
  public void Dispose(){if(owner!=null)owner.Dispose();}
 }
