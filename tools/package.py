#!/usr/bin/env python3
"""Create a clean portable distribution from an explicit source/runtime allowlist."""
from pathlib import Path
import hashlib,json,shutil,zipfile
from privacy_scan import inspect_file
from verify_electron_branding import verify_electron_runtime
ROOT=Path(__file__).resolve().parents[1]
version=(ROOT/'VERSION').read_text().strip()
DIST=ROOT/'dist';DIST.mkdir(exist_ok=True)
stage=DIST/f'SimRacingOverlay-{version}-Windows-x64'
if stage.exists(): raise SystemExit('Stage exists; choose a new version or archive the previous stage before packaging.')
stage.mkdir()
# Local AI instructions, handoffs and machine-specific execution records are
# maintenance evidence, not portable program source or public user guidance.
local_documents={'AGENTS.md','docs/ARCHITECTURE-REVIEW.md','docs/CODE-REVIEW.md','docs/UI-DELIVERY.md','docs/UI-REVIEW.md','docs/UI-WORKLOG.md'}
source=[]
for glob in ('*.js','*.cjs','*.css','*.html','*.lua','*.ps1','*.cmd','*.md','VERSION','LICENSE','.gitignore','.gitattributes'):
 source.extend(p for p in ROOT.glob(glob) if p.is_file())
for folder in ('src','assets','defaults','tools','tests','docs','licenses','design','examples','.github'):
 source.extend(p for p in (ROOT/folder).rglob('*') if p.is_file() and p.name!='layout.json' or p.is_file() and folder=='defaults')
# Machine-specific runtime state is excluded; the shared preset is public.
source=sorted(set(p for p in source if '__pycache__' not in p.parts and p.suffix!='.pyc' and 'wheel-packs' not in p.relative_to(ROOT).parts and 'modules' not in p.relative_to(ROOT).parts and 'components' not in p.relative_to(ROOT).parts and p.relative_to(ROOT).as_posix() not in local_documents))
# Rebuilt native files must be bound to the exact source in this package.
receipt=json.loads((ROOT/'runtime/native-build.json').read_text(encoding='utf-8-sig'))
required_sources={'assets/app.ico','src/ElectronRebrand.cs','src/HorizonLocalCopy.cs','src/HudWindowLayer.cs','src/SimHubPlugin.cs','src/led_tap.py','src/led_decoder.py','src/led-tap.js','src/vr/Layer.cpp','src/vr/Host.cpp','src/vr/Frame.h','src/vr/Pose.h','src/vr/SimRacingOpenXR.json'}
required_binaries={'runtime/SimRacingHorizonLocalCopy.exe','runtime/SimRacingHudLayer.exe','runtime/SimRacingOverlay.SimHub.dll','runtime/MozaLedObserver.exe','runtime/SimRacingOpenXR.dll','runtime/SimRacingVrHost.exe','runtime/openvr_api.dll','runtime/SimRacingOpenXR.json','runtime/openvr-LICENSE.txt','runtime/openxr-LICENSE.txt'}
if not required_sources.issubset(receipt['sources']) or not required_binaries.issubset(receipt['binaries']):
 raise RuntimeError('A complete release requires build.ps1 -SimHubPath <SDK> -BuildObserver before packaging.')
for group in ('sources','binaries'):
 for name,expected in receipt[group].items():
  if hashlib.file_digest((ROOT/name).open('rb'),'sha256').hexdigest()!=expected:raise RuntimeError('Native build/source mismatch: '+name)
for p in source:
 inspect_file(p);rel=p.relative_to(ROOT)
 for target in (stage/rel,stage/'source'/rel):target.parent.mkdir(parents=True,exist_ok=True);shutil.copyfile(p,target)
for name in ('SimRacingBridge.exe','SimRacingHorizonLocalCopy.exe','SimRacingLauncher.exe','OverlayLifecycle.dll','SimRacingHudLayer.exe','SimRacingOverlay.SimHub.dll','MozaLedObserver.exe','SharpDX.dll','SharpDX.DirectInput.dll','SimRacingOpenXR.dll','SimRacingOpenXR.json','SimRacingVrHost.exe','openvr_api.dll','openvr-LICENSE.txt','openxr-LICENSE.txt','native-build.json'):
 p=ROOT/'runtime'/name
 inspect_file(p);target=stage/'runtime'/name;target.parent.mkdir(exist_ok=True);shutil.copyfile(p,target)
verify_electron_runtime(ROOT/'runtime/electron',version)
shutil.copytree(ROOT/'runtime/electron',stage/'runtime/electron')
verify_electron_runtime(stage/'runtime/electron',version)
manifest=[]
for p in sorted(stage.rglob('*')):
 if p.is_file():manifest.append({'path':p.relative_to(stage).as_posix(),'sha256':hashlib.file_digest(p.open('rb'),'sha256').hexdigest()})
(stage/'PAYLOAD.json').write_text(json.dumps(manifest,indent=2),encoding='utf-8')
archive=DIST/(stage.name+'.zip')
with zipfile.ZipFile(archive,'w',compression=zipfile.ZIP_DEFLATED,compresslevel=6) as z:
 for p in sorted(stage.rglob('*')):
  if p.is_file():z.write(p,p.relative_to(stage.parent))
with zipfile.ZipFile(archive) as z:
 assert z.testzip() is None
sha=hashlib.file_digest(archive.open('rb'),'sha256').hexdigest()
checksums=sha+'  '+archive.name+'\n'
for face in json.loads((ROOT/'assets/wheel-catalog.json').read_text(encoding='utf-8')):
 pack=ROOT/'wheel-packs'/face['id']/'profile.json';inspect_file(pack)
 data=pack.read_bytes()
 digest=hashlib.sha256(data).hexdigest()
 assert digest==face['sha256'],'Wheel pack does not match catalog: '+face['id']
 name=face['id']+'.wheel.json';(DIST/name).write_bytes(data);checksums+=digest+'  '+name+'\n'
(DIST/'SHA256SUMS.txt').write_text(checksums,encoding='ascii')
print(json.dumps({'archive':archive.name,'bytes':archive.stat().st_size,'sha256':sha,'payloadFiles':len(manifest)}))
