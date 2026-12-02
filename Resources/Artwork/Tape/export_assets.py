"""Rebuild the tape-machine texture package in a separate output directory."""
import argparse
import hashlib
import json
from pathlib import Path
import shutil
import subprocess
import sys

parser = argparse.ArgumentParser()
parser.add_argument('--output-dir', required=True)
parser.add_argument('--blender', default='blender')
parser.add_argument('--metal', action='store_true')
args = parser.parse_args()
source = Path(__file__).resolve().parent
output = Path(args.output_dir).resolve()
work = output / 'authoring'
work.mkdir(parents=True, exist_ok=True)
for name in ('build_scene.py', 'console_scene_setup.py', 'prepare_final_scene.py',
             'export_layers.py', 'export_console.py', 'crop_console.py',
             'render_atlases.py', 'pack_atlases.py', 'engagement_geometry.py',
             'render_engagement.py', 'export_vu_toggle.py', 'build_joint_body.py'):
    shutil.copy2(source / name, work / name)


def blender(script, *arguments):
    command = [args.blender, '--background', '--python-exit-code', '1', '--python', str(script)]
    if arguments:
        command += ['--', *map(str, arguments)]
    subprocess.run(command, check=True)


blender(work / 'prepare_final_scene.py')
scene = work / 'shared-scene-v2'
blender(work / 'export_layers.py')
# Console authoring writes alongside its script and its contract.
for name in ('export_console.py', 'crop_console.py'):
    shutil.copy2(work / name, scene / name)
blender(scene / 'export_console.py', scene / 'complete-scene.blend', scene / 'console-scene-contract.json')
subprocess.run([sys.executable, str(scene / 'crop_console.py')], check=True)
atlas = work / 'atlases'
blender(work / 'render_atlases.py', '--scene', scene / 'complete-scene.blend',
        '--output-dir', atlas, *(['--metal'] if args.metal else []))
subprocess.run([sys.executable, str(work / 'pack_atlases.py'), '--input-dir', str(atlas)], check=True)
engagement = work / 'engagement-v1' / 'atlas'
blender(work / 'render_engagement.py', '--output-dir', engagement,
        *(['--metal'] if args.metal else []))
subprocess.run([sys.executable, str(work / 'pack_atlases.py'), '--input-dir', str(engagement)], check=True)
blender(work / 'export_vu_toggle.py')
toggle = work / 'vu-toggle-v1'

contract = json.loads((scene / 'asset-contract.json').read_text())
groups = [(scene, json.loads((scene / 'layer-assets.json').read_text())),
          (scene, json.loads((scene / 'console-assets.json').read_text())['assets']),
          (atlas, json.loads((atlas / 'atlas-contract-packed.json').read_text())['assets']),
          (engagement, json.loads((engagement / 'atlas-contract-packed.json').read_text())['assets']),
          (toggle, json.loads((toggle / 'vu-toggle-contract.json').read_text())['assets'])]
manifest = {'schema': 'MoonwakeTapeAssetManifest/1', 'files': []}
for folder, entries in groups:
    contract['assets'].update(entries)
    for asset_id, entry in entries.items():
        target = output / entry['file']
        shutil.copy2(folder / entry['file'], target)
        manifest['files'].append({'asset': asset_id, 'file': target.name,
                                  'sha256': hashlib.sha256(target.read_bytes()).hexdigest()})
(output / 'asset-contract.json').write_text(json.dumps(contract, indent=2) + '\n')
subprocess.run([sys.executable, str(work / 'build_joint_body.py'),
                '--source', str(output / 'tape_console_panel.png'),
                '--contract', str(output / 'asset-contract.json'),
                '--output-dir', str(output)], check=True)
body = json.loads((output / 'joint-body-contract.json').read_text())['assets']
contract['assets'].update(body)
for asset_id, entry in body.items():
    target = output / entry['file']
    manifest['files'].append({'asset': asset_id, 'file': target.name,
                             'sha256': hashlib.sha256(target.read_bytes()).hexdigest()})
(output / 'asset-contract.json').write_text(json.dumps(contract, indent=2) + '\n')
subprocess.run([sys.executable, str(source / 'build_startup_assets.py'),
                '--source-dir', str(output), '--output-dir', str(output / 'startup')], check=True)
(output / 'asset-manifest.json').write_text(json.dumps(manifest, indent=2) + '\n')
print('Exported', len(manifest['files']), 'tape-machine textures to', output)
