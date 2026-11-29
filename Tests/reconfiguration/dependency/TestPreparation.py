"""Exercise pinned export, cache reuse, provenance, and rejected patches."""
from pathlib import Path
import hashlib
import json
import shutil
import subprocess
import sys
import tempfile

recipe, checkout, patches, cmake = map(Path, sys.argv[1:5])

def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()

before = subprocess.check_output(['git', '-C', str(checkout), 'status', '--porcelain'])
with tempfile.TemporaryDirectory(prefix='moonwake-juce-prepare-') as temporary:
    root = Path(temporary)
    source_patches = root / 'patches'
    shutil.copytree(patches, source_patches)
    script = root / 'prepare.cmake'
    script.write_text(f'''include("{recipe}")
moonwake_prepare_patched_juce(PRIVATE SOURCE_DIR "{checkout}" PATCH_DIR "{source_patches}" CACHE_DIR "{root / 'cache'}")
file(WRITE "{root / 'result.json'}" "{{\\"source\\":\\"${{PRIVATE}}\\",\\"binary\\":\\"${{PRIVATE_BINARY_DIR}}\\",\\"provenance\\":\\"${{PRIVATE_PROVENANCE_DIR}}\\",\\"key\\":\\"${{PRIVATE_CACHE_KEY}}\\"}}")
''')
    def prepare(success=True):
        result = subprocess.run([str(cmake), '-P', str(script)], capture_output=True, text=True)
        if (result.returncode == 0) != success:
            raise AssertionError(result.stdout + result.stderr)
        return json.loads((root / 'result.json').read_text()) if success else None
    first = prepare()
    source = Path(first['source'])
    stamp = (source / 'CMakeLists.txt').stat().st_mtime_ns
    provenance = Path(first['provenance'])
    receipt = json.loads((provenance / 'receipt.json').read_text())
    assert receipt['upstream']['commit'] == '29396c22c93392d6738e021b83196283d6e4d850'
    assert receipt['cacheKey'] == first['key']
    for entry in [receipt['preparer'], receipt['license'], *receipt['patches']]:
        assert digest(provenance / entry['path']) == entry['sha256']
    assert prepare() == first
    assert (source / 'CMakeLists.txt').stat().st_mtime_ns == stamp
    # A valid patch byte change must isolate both exported source and nested juceaide build.
    changed = source_patches / '29396c22-graph-render-status.patch'
    changed.write_bytes(changed.read_bytes() + b'\n')
    second = prepare()
    assert second['source'] != first['source'] and second['binary'] != first['binary']
    changed.write_text('invalid patch\n')
    prepare(False)
    assert (Path(first['source']).parent / 'complete').exists()
    assert (Path(second['source']).parent / 'complete').exists()
after = subprocess.check_output(['git', '-C', str(checkout), 'status', '--porcelain'])
assert before == after
print('Pinned export, cache identity, provenance digests and rejected patch checks passed.')
