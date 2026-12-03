$ErrorActionPreference='Stop'
$root=Split-Path $PSScriptRoot
$version=(Get-Content -Encoding UTF8 -LiteralPath (Join-Path $root 'VERSION') -Raw).Trim()
$company=([char]0x783A)+([char]0x884C)
$electronDir=Join-Path $root 'runtime\electron'
$exe=Join-Path $electronDir 'SimRacingOverlay.exe'
$legacy=Join-Path $electronDir 'electron.exe'
$legacyWer=Join-Path $electronDir 'electron_wer.dll'

if(Test-Path -LiteralPath $legacy){throw "Unbranded electron.exe still exists: $legacy"}
if(Test-Path -LiteralPath $legacyWer){throw "Unbranded electron_wer.dll still exists: $legacyWer"}
if(!(Test-Path -LiteralPath $exe)){throw "Branded executable missing: $exe"}

$vi=(Get-Item -LiteralPath $exe).VersionInfo
if($vi.FileDescription -ne 'SimRacingOverlay'){throw "Unexpected FileDescription: $($vi.FileDescription)"}
if($vi.ProductName -ne 'SimRacingOverlay'){throw "Unexpected ProductName: $($vi.ProductName)"}
if($vi.CompanyName -ne $company){throw "Unexpected CompanyName: $($vi.CompanyName)"}
if($vi.OriginalFilename -ine 'SimRacingOverlay.exe'){throw "Unexpected OriginalFilename: $($vi.OriginalFilename)"}
if($vi.InternalName -ne 'SimRacingOverlay'){throw "Unexpected InternalName: $($vi.InternalName)"}
if($vi.FileVersion -ne $version){throw "Unexpected FileVersion: $($vi.FileVersion) (expected $version)"}
if($vi.ProductVersion -ne $version){throw "Unexpected ProductVersion: $($vi.ProductVersion) (expected $version)"}

# Verify Python packaging guard accepts the branded runtime (including under ASCII/CP1252 stdio).
$prevEnc=$env:PYTHONIOENCODING
$env:PYTHONIOENCODING='cp1252'
try{
 $pyOut=& python (Join-Path $root 'tools\verify_electron_branding.py') $electronDir
 if($LASTEXITCODE -ne 0){throw "verify_electron_branding.py failed under cp1252: $pyOut"}
}finally{
 if($null -eq $prevEnc){Remove-Item Env:PYTHONIOENCODING -ErrorAction SilentlyContinue}else{$env:PYTHONIOENCODING=$prevEnc}
}

# Verify rebrand-electron.ps1 mutates real PE fields (not a false positive), renames WER, and is idempotent.
$sandbox=Join-Path ([IO.Path]::GetTempPath()) ('sro-brand-test-'+[Guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Force -Path $sandbox|Out-Null
try{
 Copy-Item -LiteralPath $exe -Destination (Join-Path $sandbox 'electron.exe')
 [IO.File]::WriteAllText((Join-Path $sandbox 'electron_wer.dll'),'wer-placeholder')
 & (Join-Path $root 'tools\rebrand-electron.ps1') -RuntimeDir $sandbox -ProductName 'SandboxProbe' -FileDescription 'SandboxProbeDesc' -CompanyName 'SandboxCo' -Version '9.8.7' | Out-Null
 if(Test-Path -LiteralPath (Join-Path $sandbox 'electron.exe')){throw 'Sandbox failed to remove legacy electron.exe'}
 if(Test-Path -LiteralPath (Join-Path $sandbox 'electron_wer.dll')){throw 'Sandbox failed to remove legacy electron_wer.dll'}
 $sandboxExe=Join-Path $sandbox 'SimRacingOverlay.exe'
 if(!(Test-Path -LiteralPath $sandboxExe)){throw 'Sandbox did not produce SimRacingOverlay.exe'}
 if(!(Test-Path -LiteralPath (Join-Path $sandbox 'SimRacingOverlay_wer.dll'))){throw 'Sandbox did not produce SimRacingOverlay_wer.dll'}
 $svi1=(Get-Item -LiteralPath $sandboxExe).VersionInfo
 if($svi1.ProductName -ne 'SandboxProbe' -or $svi1.FileDescription -ne 'SandboxProbeDesc' -or $svi1.CompanyName -ne 'SandboxCo' -or $svi1.FileVersion -ne '9.8.7'){
  throw "Sandbox mutation verification failed: Product=$($svi1.ProductName) Desc=$($svi1.FileDescription) Co=$($svi1.CompanyName) Ver=$($svi1.FileVersion)"
 }

 # Idempotent re-run restoring official metadata on already-branded directory.
 & (Join-Path $root 'tools\rebrand-electron.ps1') -RuntimeDir $sandbox -Version $version | Out-Null
 $svi2=(Get-Item -LiteralPath $sandboxExe).VersionInfo
 if($svi2.ProductName -ne 'SimRacingOverlay' -or $svi2.FileDescription -ne 'SimRacingOverlay' -or $svi2.CompanyName -ne $company -or $svi2.FileVersion -ne $version){
  throw "Sandbox idempotent re-run verification failed: Product=$($svi2.ProductName) Desc=$($svi2.FileDescription) Ver=$($svi2.FileVersion)"
 }

 # Verify ELECTRON_RUN_AS_NODE=1 execution with branded executable.
 $nodeProbe=Join-Path $sandbox 'probe-node.cjs'
 [IO.File]::WriteAllText($nodeProbe,'console.log(JSON.stringify({execPath:process.execPath,node:process.versions.node}));',[Text.UTF8Encoding]::new($false))
 $npsi=[Diagnostics.ProcessStartInfo]::new()
 $npsi.FileName=$exe
 $npsi.Arguments='"'+$nodeProbe+'"'
 $npsi.UseShellExecute=$false;$npsi.CreateNoWindow=$true
 $npsi.RedirectStandardOutput=$true;$npsi.RedirectStandardError=$true
 $npsi.EnvironmentVariables['ELECTRON_RUN_AS_NODE']='1'
 $nproc=[Diagnostics.Process]::Start($npsi)
 try{
  $nout=$nproc.StandardOutput.ReadToEndAsync();$nerr=$nproc.StandardError.ReadToEndAsync()
  if(!$nproc.WaitForExit(15000)){try{$nproc.Kill()}catch{};throw 'ELECTRON_RUN_AS_NODE probe timed out'}
  if($nproc.ExitCode -ne 0){throw ('ELECTRON_RUN_AS_NODE probe failed: '+$nerr.GetAwaiter().GetResult())}
  $parsed=$nout.GetAwaiter().GetResult()|ConvertFrom-Json
  if([IO.Path]::GetFileName($parsed.execPath) -ine 'SimRacingOverlay.exe'){throw "Unexpected node execPath: $($parsed.execPath)"}
 }finally{$nproc.Dispose()}

 # Verify live Electron process name & FileDescription via deterministic ready/stop file handshake (no race).
 $readyFile=Join-Path $sandbox 'ready.json'
 $stopFile=Join-Path $sandbox 'stop.flag'
 $probeJs=Join-Path $sandbox 'probe-app.cjs'
 $probeProfile=Join-Path $sandbox 'profile'
 $js=@"
const fs = require('node:fs');
const { app } = require('electron');
app.setPath('userData', $(ConvertTo-Json $probeProfile));
const readyFile = $(ConvertTo-Json $readyFile);
const stopFile = $(ConvertTo-Json $stopFile);
app.whenReady().then(() => {
  fs.writeFileSync(readyFile, JSON.stringify({ pid: process.pid, execPath: process.execPath }));
  const finish = () => {
    clearTimeout(timeout);
    try { watcher.close(); } catch {}
    app.quit();
  };
  const timeout = setTimeout(finish, 15000);
  const watcher = fs.watch($(ConvertTo-Json $sandbox), () => {
    if (fs.existsSync(stopFile)) finish();
  });
  if (fs.existsSync(stopFile)) finish();
});
"@
 [IO.File]::WriteAllText($probeJs,$js,[Text.UTF8Encoding]::new($false))
 $proc=Start-Process -FilePath $exe -ArgumentList ('"'+$probeJs+'"') -PassThru
 try{
  $clock=[Diagnostics.Stopwatch]::StartNew()
  while(!(Test-Path -LiteralPath $readyFile) -and !$proc.HasExited -and $clock.Elapsed.TotalSeconds -lt 15){
   Start-Sleep -Milliseconds 50
  }
  if(!(Test-Path -LiteralPath $readyFile)){throw ('Live Electron probe did not signal ready (hasExited='+$proc.HasExited+')')}
  $live=Get-Process -Id $proc.Id -ErrorAction Stop
  if($live.ProcessName -ne 'SimRacingOverlay'){throw "Live ProcessName mismatch: $($live.ProcessName)"}
  if($live.MainModule.FileVersionInfo.FileDescription -ne 'SimRacingOverlay'){throw "Live FileDescription mismatch: $($live.MainModule.FileVersionInfo.FileDescription)"}
  if($live.MainModule.FileVersionInfo.ProductName -ne 'SimRacingOverlay'){throw "Live ProductName mismatch: $($live.MainModule.FileVersionInfo.ProductName)"}
  [IO.File]::WriteAllText($stopFile,'stop')
  if(!$proc.WaitForExit(15000)){throw 'Live Electron probe did not exit cleanly after stop signal'}
  if($proc.ExitCode -ne 0){throw "Live Electron probe exited with non-zero code: $($proc.ExitCode)"}
 }finally{
  if(!$proc.HasExited){try{$proc.Kill()}catch{}}
  $proc.Dispose()
 }
}finally{
 if(Test-Path -LiteralPath $sandbox){Remove-Item -LiteralPath $sandbox -Recurse -Force -ErrorAction SilentlyContinue}
}

Write-Output 'PASS: Electron executable name, PE metadata mutation/idempotency, cp1252 guard, WER rename, ELECTRON_RUN_AS_NODE, and live process handshake verified.'
