'use strict';
const {randomBytes}=require('node:crypto');
const {spawn}=require('node:child_process');
const net=require('node:net');
const path=require('node:path');

function validPort(port){return Number.isInteger(port)&&port>=1&&port<=65535;}
function normalize(value){return {enabled:value?.enabled===true,port:validPort(value?.port)?value.port:20066};}

function create({root,save,publish}){
 let config=normalize(),phase='disabled',error,session=null,disposed=false;
 const state=()=>({...config,phase,...(error?{error}:{} )});
 function change(next,message){
  phase=next;error=message;publish(state());
 }
 function disconnect(current){
  clearTimeout(current.timeout);
  current.socket?.destroy();
  current.server.close();
 }
 function stop(){
  const current=session;session=null;
  if(current)disconnect(current);
 }
 function restore(value){
  if(session)return;
  config=normalize(value);
  change(config.enabled?'permission-required':'disabled');
 }
 function authorize(){
  const nonce=randomBytes(16).toString('hex');
  const endpoint='\\\\.\\pipe\\SimRacingOverlay-FH6-Control-'+process.pid+'-'+nonce;
  const current={server:net.createServer(),socket:null,timeout:null,serial:0};
  session=current;
  const fail=(next,message)=>{
   if(session!==current)return;
   stop();change(next,message);
  };
  current.server.on('error',()=>fail('error','无法建立 FH6 采集控制通道。'));
  current.server.on('connection',socket=>{
   if(session!==current||current.socket){socket.destroy();return;}
   current.socket=socket;clearTimeout(current.timeout);socket.setEncoding('ascii');
   let data='';
   socket.on('error',()=>fail('error','FH6 采集连接中断。'));
   socket.on('close',()=>fail('error','FH6 采集已退出。'));
   socket.on('data',chunk=>{
    if(session!==current)return;
    data+=chunk;
    let end;
    while((end=data.indexOf('\n'))>=0){
     const line=data.slice(0,end).trim();data=data.slice(end+1);
     if(/^error [A-Za-z]+$/.test(line)){fail('error','FH6 采集无法读取本机数据。');return;}
     const match=/^(waiting|capturing) (\d+) (\d{1,5})$/.exec(line);
     if(match&&Number(match[2])===current.serial&&Number(match[3])===config.port)change(match[1]);
    }
    if(data.length>256)fail('error','FH6 采集返回了无效状态。');
   });
   socket.write(++current.serial+' '+config.port+'\n');
  });
  current.server.listen(endpoint,()=>{
   if(session!==current)return;
   const helper=spawn(path.join(root,'runtime','SimRacingHorizonLocalCopy.exe'),
    ['elevate',String(process.pid),nonce],{windowsHide:true,stdio:'ignore'});
   helper.once('error',()=>fail('error','无法启动 FH6 采集。'));
   helper.once('exit',code=>{
    if(session!==current)return;
    if(code===1223){fail('denied','已取消 Windows 管理员授权。');return;}
    if(code!==0){fail('error','Windows 无法启动 FH6 管理员采集。');return;}
    if(!current.socket)current.timeout=setTimeout(()=>fail('error','FH6 采集未建立连接。'),4500);
   });
  });
  change('authorizing');
 }
 function configure(next){
  if(disposed||typeof next?.enabled!=='boolean'||!validPort(next.port)){
   return {ok:false,state:state(),error:'采集端口须为 1–65535 的整数。'};
  }
  const before=config;
  const target=normalize(next);
  try{
   if(target.enabled!==before.enabled||target.port!==before.port)save(target);
  }catch{
   return {ok:false,state:state(),error:'无法保存 FH6 采集设置。'};
  }
  config=target;
  if(!config.enabled){stop();change('disabled');}
  else if(session?.socket&&config.port!==before.port){
   change('starting');
   const current=session;
   current.socket.write(++current.serial+' '+config.port+'\n',writeError=>{
    if(writeError&&session===current){stop();change('error','无法切换 FH6 采集端口。');}
   });
  }else if(!session&&next.requestAuthorization===true)authorize();
  else if(!session&&phase==='disabled')change('permission-required');
  else publish(state());
  return {ok:true,state:state()};
 }
 return {state,restore,configure,dispose(){disposed=true;stop();}};
}
module.exports={create,normalize};
