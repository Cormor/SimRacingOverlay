obs=obslua
local root=''
local name='SimRacingOverlay'
local legacy_name='MOZA CS Pro 实时方向盘'
local function browser_source()
 return obs.obs_get_source_by_name(name) or obs.obs_get_source_by_name(legacy_name)
end
local function read_json(file, directory)
 local f=io.open((directory or root)..file,'r');if not f then return nil end
 local data=obs.obs_data_create_from_json(f:read('*a'));f:close();return data
end
local function url(port)
 return 'http://127.0.0.1:'..port..'/'
end
local function shared_profile_dir()
 local profile=os.getenv('USERPROFILE')
 if not profile or profile=='' then return nil end
 return profile..'/.lixing/SimRacingOverlay/'
end
local function file_exists(path)
 if not path or path=='' then return false end
 local f=io.open(path,'rb');if not f then return false end
 f:close();return true
end
local function resolve_native_exe()
 local direct=root..'SimRacingOverlay.exe'
 if file_exists(direct) then return direct end
 local shared=shared_profile_dir()
 if shared then
  local f=io.open(shared..'runtime/native-host.path','r')
  if f then
   local recorded=(f:read('*a') or ''):gsub('^%s+',''):gsub('%s+$','')
   f:close()
   if file_exists(recorded) then return recorded end
  end
 end
 return nil
end
local function initial_url()
 local shared=shared_profile_dir()
 local cfg=(shared and read_json('settings.json',shared)) or read_json('settings.json')
 local port=18764
 if cfg then local configured=obs.obs_data_get_int(cfg,'httpPort');if configured>0 and configured<=65535 then port=configured end;obs.obs_data_release(cfg) end
 return url(port)
end
function sync()
 local shared=shared_profile_dir()
 local state=(shared and read_json('runtime/obs-state.json',shared)) or read_json('runtime/obs-state.json');if not state then return end
 local port=obs.obs_data_get_int(state,'port')
 local revision=obs.obs_data_get_string(state,'revision')
 local width,height=obs.obs_data_get_int(state,'width'),obs.obs_data_get_int(state,'height')
 obs.obs_data_release(state)
 if port<1 or port>65535 or not revision:match('^[0-9a-f]+%-%d+$') then return end
 local source=browser_source();if not source then return end
 local settings=obs.obs_source_get_settings(source)
 if width<1 or height<1 then
  local info=obs.obs_video_info()
  if obs.obs_get_video_info(info) then width=info.base_width;height=info.base_height
  else width=obs.obs_data_get_int(settings,'width');height=obs.obs_data_get_int(settings,'height') end
 end
 local current=obs.obs_data_get_string(settings,'url')
 local page=current:match('[?&]page=([12])')
 local target=url(port)..'?sro='..revision..(page and '&page='..page or '')
 if obs.obs_data_get_int(settings,'width')~=width or obs.obs_data_get_int(settings,'height')~=height or current~=target then obs.obs_data_set_int(settings,'width',width);obs.obs_data_set_int(settings,'height',height);obs.obs_data_set_string(settings,'url',target);obs.obs_source_update(source,settings) end
 obs.obs_data_release(settings);obs.obs_source_release(source)
end
local function win_path(path)
 if not path then return nil end
 return (path:gsub('/','\\'))
end
local function launch_hidden(app, cmdline, workdir)
 local ok_ffi, ffi = pcall(require, 'ffi')
 if not ok_ffi or not ffi then return false end
 if not pcall(ffi.typeof, 'SRO_STARTUPINFOW') then
  ffi.cdef[[
   typedef struct {
    uint32_t cb;
    void* lpReserved;
    void* lpDesktop;
    void* lpTitle;
    uint32_t dwX;
    uint32_t dwY;
    uint32_t dwXSize;
    uint32_t dwYSize;
    uint32_t dwXCountChars;
    uint32_t dwYCountChars;
    uint32_t dwFillAttribute;
    uint32_t dwFlags;
    uint16_t wShowWindow;
    uint16_t cbReserved2;
    void* lpReserved2;
    void* hStdInput;
    void* hStdOutput;
    void* hStdError;
   } SRO_STARTUPINFOW;
   typedef struct {
    void* hProcess;
    void* hThread;
    uint32_t dwProcessId;
    uint32_t dwThreadId;
   } SRO_PROCESS_INFORMATION;
   int MultiByteToWideChar(uint32_t CodePage, uint32_t dwFlags, const char* lpMultiByteStr, int cbMultiByte, uint16_t* lpWideCharStr, int cchWideChar);
   int CreateProcessW(const uint16_t* lpApplicationName, uint16_t* lpCommandLine, void* lpProcessAttributes, void* lpThreadAttributes, int bInheritHandles, uint32_t dwCreationFlags, void* lpEnvironment, const uint16_t* lpCurrentDirectory, SRO_STARTUPINFOW* lpStartupInfo, SRO_PROCESS_INFORMATION* lpProcessInformation);
   int CloseHandle(void* hObject);
  ]]
 end
 local k32 = ffi.C
 local function to_wide(s)
  if not s or s == '' then return nil end
  local n = k32.MultiByteToWideChar(65001, 0, s, -1, nil, 0)
  if n <= 0 then return nil end
  local buf = ffi.new('uint16_t[?]', n)
  if k32.MultiByteToWideChar(65001, 0, s, -1, buf, n) <= 0 then return nil end
  return buf
 end
 local wapp = to_wide(win_path(app))
 local wcmd = to_wide(cmdline)
 local wdir = to_wide(win_path(workdir))
 if not wapp or not wcmd then return false end
 local si = ffi.new('SRO_STARTUPINFOW')
 si.cb = ffi.sizeof(si)
 si.dwFlags = 0x00000001
 si.wShowWindow = 0
 local pi = ffi.new('SRO_PROCESS_INFORMATION')
 local flags = 0x08000000 + 0x00000200
 local ok = k32.CreateProcessW(wapp, wcmd, nil, nil, 0, flags, nil, wdir, si, pi)
 if ok ~= 0 then
  k32.CloseHandle(pi.hThread)
  k32.CloseHandle(pi.hProcess)
  return true
 end
 return false
end
local function start_overlay(open_layout)
 local exe=resolve_native_exe()
 if exe then
  local wexe=win_path(exe)
  local flag=open_layout and ' --open-layout' or ' --tray'
  local dir=wexe:match('^(.*)\\[^\\]+$')
  launch_hidden(wexe, '"'..wexe..'"'..flag, dir)
  return
 end
 if file_exists(root..'Start-Overlay.ps1') then
  local sysroot=os.getenv('SystemRoot') or 'C:\\Windows'
  local ps=sysroot..'\\System32\\WindowsPowerShell\\v1.0\\powershell.exe'
  local script=win_path(root..'Start-Overlay.ps1')
  local args=open_layout and ' -OpenLayout' or ''
  launch_hidden(ps, '"'..ps..'" -NoProfile -ExecutionPolicy Bypass -WindowStyle Hidden -File "'..script..'" -FromHost'..args, root)
 end
end
function start() start_overlay(false) end
function add()
 local scene=obs.obs_frontend_get_current_scene();if not scene then return end
 local handle=obs.obs_scene_from_source(scene)
 if not obs.obs_scene_find_source(handle,name) and not obs.obs_scene_find_source(handle,legacy_name) then
  local source=browser_source()
  if not source then local settings=obs.obs_data_create();obs.obs_data_set_string(settings,'url',initial_url());obs.obs_data_set_int(settings,'width',1920);obs.obs_data_set_int(settings,'height',1080);obs.obs_data_set_bool(settings,'shutdown',false);obs.obs_data_set_bool(settings,'fps_custom',true);obs.obs_data_set_int(settings,'fps',60);source=obs.obs_source_create('browser_source',name,settings,nil);obs.obs_data_release(settings) end
  if source then obs.obs_scene_add(handle,source);obs.obs_source_release(source) end
 end
 obs.obs_source_release(scene);sync()
end
function edit() start_overlay(true) end
function script_description() return 'SimRacingOverlay: starts with OBS. Edit individual controls on the desktop; the same layout is shown in this browser source.' end
function script_properties() local p=obs.obs_properties_create();obs.obs_properties_add_button(p,'start','启动叠加',start);obs.obs_properties_add_button(p,'add','添加到当前场景',add);obs.obs_properties_add_button(p,'edit','打开桌面布局编辑',edit);return p end
function script_load(settings)
 root=script_path();start()
 local source=browser_source()
 if source then obs.obs_source_release(source);sync() else add() end
 obs.timer_add(sync,2500)
end
function script_unload() obs.timer_remove(sync) end
