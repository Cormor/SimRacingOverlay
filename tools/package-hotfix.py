#!/usr/bin/env python3
"""Build a bounded legacy algorithm hotfix, or official release update metadata."""
import argparse,hashlib,json,re,shutil,subprocess,tempfile
from pathlib import Path
ROOT=Path(__file__).resolve().parents[1]
ALGORITHMS=('telemetry-context.js','tyre-response.js','steering-advisor.js','reserve.js','grip.js','handling.js','legacy-chassis-response.js','chassis-response.js','suspension-contact.js','realtime-response.js','feedback-research.js','pedal-traction.js','assist.js','g-ball.js')
def version(value):
 if not re.fullmatch(r'\d{1,6}\.\d{1,6}\.\d{1,6}',value):raise argparse.ArgumentTypeError('version must be three numeric components')
 return value
p=argparse.ArgumentParser(description=__doc__)
p.add_argument('--version',type=version,default=(ROOT/'VERSION').read_text().strip())
p.add_argument('--base-version',type=version)
p.add_argument('--files',nargs='+',choices=ALGORITHMS)
p.add_argument('--output',type=Path,help='Output JSON path (required for hotfix or --setup manifest)')
p.add_argument('--setup',type=Path,help='Generate legacy update-manifest.json for Setup installer')
p.add_argument('--portable',type=Path,help='Generate signed lixing-update-manifest.json for native single-file portable executable')
p.add_argument('--checksums',type=Path,help='Optional SHA256SUMS.txt to include as kind=checksums (for --portable)')
p.add_argument('--hotfix',type=Path,help='Include a previously authored hotfix in the release metadata')
p.add_argument('--lixing-output',type=Path,help='Also build the release metadata to be signed locally')
p.add_argument('--release-assets',type=Path,help='Include the complete Windows distribution and bundled wheel packs in the signed manifest')
a=p.parse_args()
if a.setup and a.portable:p.error('--setup and --portable are mutually exclusive')
if a.checksums and not a.portable:p.error('--checksums requires --portable')
if a.portable:
 if not a.lixing_output:p.error('--portable requires --lixing-output')
 if a.release_assets:p.error('--portable cannot be combined with --release-assets')
 if not a.portable.is_file():p.error('--portable file not found: '+str(a.portable))
 if a.checksums and not a.checksums.is_file():p.error('--checksums file not found: '+str(a.checksums))
else:
 if not a.output:p.error('--output is required unless --portable is specified')
 if a.lixing_output and not a.setup:p.error('--lixing-output requires --setup or --portable')
 if a.release_assets and not a.lixing_output:p.error('--release-assets requires --lixing-output')
def asset(file):
 return {'name':file.name,'sha256':hashlib.file_digest(file.open('rb'),'sha256').hexdigest()}
def read_release_notes(target_version):
 # Keep source history in the same public manifest; deleted or local-only Releases
 # cannot be recovered by enumerating GitHub Release objects.
 history=[]
 changelog=(ROOT/'CHANGELOG.md').read_text(encoding='utf-8')
 sections=re.split(r'^## (\d{1,6}\.\d{1,6}\.\d{1,6})[^\n]*\n',changelog,flags=re.M)
 seen=set()
 for i in range(1,len(sections),2):
  v=sections[i]
  if v in seen:p.error('duplicate changelog version: '+v)
  seen.add(v)
  notes=sections[i+1].strip()
  if not notes:p.error('empty changelog section: '+v)
  if tuple(map(int,v.split('.')))<=tuple(map(int,target_version.split('.'))):history.append({'version':v,'notes':notes})
 history.sort(key=lambda item:tuple(map(int,item['version'].split('.'))))
 if not any(item['version']==target_version for item in history):p.error('target version is missing from CHANGELOG.md')
 return history
def inspect_hotfix(hotfix_path,dest_dir):
 dest_dir.mkdir(parents=True,exist_ok=True)
 hotfix_target=dest_dir/hotfix_path.name
 if hotfix_path.resolve()!=hotfix_target.resolve():shutil.copyfile(hotfix_path,hotfix_target)
 pack=json.loads(hotfix_target.read_text(encoding='utf-8'))
 if pack.get('kind')=='simracingoverlay-components':
  assert pack.get('apiVersion')==1
  return hotfix_target,{**asset(hotfix_target),'kind':'components','moduleVersion':pack['version']},None
 if pack.get('kind')=='simracingoverlay-hotfix':
  assert pack['version']==a.version
  return hotfix_target,{**asset(hotfix_target),'kind':'algorithm'},pack['baseVersion']
 assert pack.get('schemaVersion')==1 and isinstance(pack.get('image'),str)
 return hotfix_target,{**asset(hotfix_target),'kind':'wheel'},None
data=None
hotfix_file=None
hotfix_spec=None
hotfix_base=None
release_notes=None
if a.portable:
 release_notes=read_release_notes(a.version)
 if a.hotfix:
  hotfix_file,hotfix_spec,hotfix_base=inspect_hotfix(a.hotfix,a.lixing_output.parent)
elif a.setup:
 release_notes=read_release_notes(a.version)
 data={'schema':1,'version':a.version,'setup':asset(a.setup),'releaseNotes':release_notes}
 if a.hotfix:
  hotfix_file,hotfix_spec,hotfix_base=inspect_hotfix(a.hotfix,a.output.parent)
  if hotfix_base is not None:data['baseVersion']=hotfix_base
  data['hotfix']=hotfix_spec
else:
 if not a.base_version:p.error('--base-version is required for a hotfix')
 files=a.files or ALGORITHMS
 data={'schema':1,'kind':'simracingoverlay-hotfix','version':a.version,'baseVersion':a.base_version,'files':{name:(ROOT/name).read_text(encoding='utf-8') for name in files}}
 if len(json.dumps(data).encode())>12*1024*1024:p.error('hotfix exceeds 12 MiB')
if a.output is not None and data is not None:
 a.output.parent.mkdir(parents=True,exist_ok=True)
 a.output.write_text(json.dumps(data,ensure_ascii=False,indent=2)+'\n',encoding='utf-8')
 print(json.dumps({'output':str(a.output),'version':a.version,'kind':data.get('kind','release-manifest')}))

if a.lixing_output:
 a.lixing_output.parent.mkdir(parents=True,exist_ok=True)
 if a.portable:
  artifacts=[{'kind':'portable','file':str(a.portable.resolve())}]
  if a.checksums:
   artifacts.append({'kind':'checksums','file':str(a.checksums.resolve())})
 else:
  artifacts=[{'kind':'setup','file':str(a.setup.resolve())}]
  if a.release_assets:
   catalog=json.loads((ROOT/'assets/wheel-catalog.json').read_text(encoding='utf-8'))
   companions=[('portable',f'SimRacingOverlay-{a.version}-Windows-x64.zip'),('checksums','SHA256SUMS.txt')]
   companions.extend((f'wheel-pack-{index}',face['id']+'.wheel.json') for index,face in enumerate(catalog,1))
   artifacts.extend({'kind':kind,'file':str((a.release_assets/name).resolve())} for kind,name in companions)
   artifacts.append({'kind':'legacy-manifest','file':str(a.output.resolve())})
 if hotfix_spec and hotfix_file:
  entry={'kind':'hotfix','file':str(hotfix_file.resolve()),'hotfixKind':hotfix_spec['kind']}
  if hotfix_spec['kind']=='algorithm':entry['baseVersion']=hotfix_base
  if hotfix_spec['kind']=='components':entry['moduleVersion']=hotfix_spec['moduleVersion']
  artifacts.append(entry)
 config={'appId':'SimRacingOverlay','repo':'Cormor/SimRacingOverlay','version':a.version,
         'platform':'win32','arch':'x64','channel':'stable','artifacts':artifacts,
         'releaseNotes':release_notes}
 with tempfile.TemporaryDirectory() as temporary:
  config_file=Path(temporary)/'release-build-input.json'
  config_file.write_text(json.dumps(config,ensure_ascii=False),encoding='utf-8')
  subprocess.run(['node',str(ROOT/'tools/vendor/update/build-manifest.cjs'),'--config',str(config_file),
                  '--output',str(a.lixing_output)],check=True)
 if a.portable:
  print(json.dumps({'output':str(a.lixing_output),'version':a.version,'kind':'portable-signed-manifest'}))
