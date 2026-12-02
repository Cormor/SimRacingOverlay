param(
 [string]$RuntimeDir,
 [string]$ExeName='SimRacingOverlay.exe',
 [string]$ProductName='SimRacingOverlay',
 [string]$FileDescription='SimRacingOverlay',
 [string]$CompanyName,
 [string]$Version,
 [string]$IconPath,
 [switch]$StripSignature
)
$ErrorActionPreference='Stop'
$root=Split-Path $PSScriptRoot
if(!$RuntimeDir){$RuntimeDir=Join-Path $root 'runtime\electron'}
if(!$Version){$Version=(Get-Content -Encoding UTF8 -LiteralPath (Join-Path $root 'VERSION') -Raw).Trim()}
if(!$PSBoundParameters.ContainsKey('IconPath')){$IconPath=Join-Path $root 'assets\app.ico'}
if(!$CompanyName){$CompanyName=([char]0x783A)+([char]0x884C)}
if($IconPath -and !(Test-Path -LiteralPath $IconPath)){throw ('Icon file not found: '+$IconPath)}

$csc=Join-Path $env:WINDIR 'Microsoft.NET\Framework64\v4.0.30319\csc.exe'
if(!(Test-Path -LiteralPath $csc)){$csc=Join-Path $env:WINDIR 'Microsoft.NET\Framework\v4.0.30319\csc.exe'}
if(!(Test-Path -LiteralPath $csc)){throw 'Missing .NET Framework 4.x csc.exe.'}

$work=Join-Path ([IO.Path]::GetTempPath()) ('sro-rebrand-'+[Guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Force -Path $work|Out-Null
try{
 $tool=Join-Path $work 'ElectronRebrand.exe'
 & $csc /nologo /optimize+ /target:exe /platform:anycpu /reference:System.Web.Extensions.dll "/out:$tool" (Join-Path $root 'src\ElectronRebrand.cs')
 if($LASTEXITCODE -ne 0){throw 'ElectronRebrand compilation failed.'}
 $cfg=[ordered]@{
  'dir'=[IO.Path]::GetFullPath($RuntimeDir)
  'exe-name'=$ExeName
  'product-name'=$ProductName
  'file-description'=$FileDescription
  'company-name'=$CompanyName
  'version'=$Version
  'internal-name'=[IO.Path]::GetFileNameWithoutExtension($ExeName)
 }
 if($IconPath){$cfg['icon']=[IO.Path]::GetFullPath($IconPath)}
 if($StripSignature){$cfg['strip-signature']='true'}
 $cfgPath=Join-Path $work 'config.json'
 [IO.File]::WriteAllText($cfgPath,($cfg|ConvertTo-Json -Depth 5),[Text.UTF8Encoding]::new($false))

 $psi=[Diagnostics.ProcessStartInfo]::new()
 $psi.FileName=$tool
 $psi.Arguments='--config "'+$cfgPath+'"'
 $psi.UseShellExecute=$false
 $psi.CreateNoWindow=$true
 $psi.RedirectStandardOutput=$true
 $psi.RedirectStandardError=$true
 $psi.StandardOutputEncoding=[Text.UTF8Encoding]::new($false)
 $psi.StandardErrorEncoding=[Text.UTF8Encoding]::new($false)
 $proc=[Diagnostics.Process]::Start($psi)
 try{
  $stdoutTask=$proc.StandardOutput.ReadToEndAsync()
  $stderrTask=$proc.StandardError.ReadToEndAsync()
  $proc.WaitForExit()
  $stdout=$stdoutTask.GetAwaiter().GetResult()
  $stderr=$stderrTask.GetAwaiter().GetResult()
  if($proc.ExitCode -ne 0){
   $detail=@($stderr,$stdout)|Where-Object {![string]::IsNullOrWhiteSpace($_)}
   throw ('Electron rebrand failed (exit '+$proc.ExitCode+'): '+($detail -join "`n"))
  }
  if(![string]::IsNullOrWhiteSpace($stdout)){$stdout.TrimEnd()}
 }finally{$proc.Dispose()}
}finally{
 if(Test-Path -LiteralPath $work){Remove-Item -LiteralPath $work -Recurse -Force -ErrorAction SilentlyContinue}
}
