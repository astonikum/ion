"""Build and verify the self-hosted compiler and its native SDK."""
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

from ion_cli import toolchain


ROOT = Path(__file__).resolve().parents[1]
BOOT = ROOT / 'bootstrap'
SUFFIX = '.exe' if os.name == 'nt' else ''


def build(work):
    cc = toolchain()
    if cc[-1] == 'cc':
        cxx = [*cc[:-1], 'c++']
    else:
        cxx = [str(Path(cc[0]).with_name('clang++' + Path(cc[0]).suffix))]
    shutil.copytree(BOOT / 'src', work / 'src')
    shutil.copyfile(BOOT / 'ion.json', work / 'ion.json')
    env = {**os.environ, 'PYTHONPATH': str(ROOT)}
    subprocess.run([sys.executable, '-c', 'from ion_cli import main; raise SystemExit(main())', 'build'],
                   cwd=work, env=env, check=True, stdout=subprocess.DEVNULL)
    seed, = (work / 'build').rglob('ion-bootstrap' + SUFFIX)
    sdk = work / 'sdk'
    sdk.mkdir()
    shutil.copytree(BOOT / 'sdk', sdk / 'sdk')
    shutil.copyfile(BOOT / 'ion_bootstrap.hpp', sdk / 'ion_bootstrap.hpp')
    subprocess.run([*cc, '-c', str(ROOT / 'ion_std/runtime.c'), '-o', str(sdk / 'runtime.o')], check=True)
    source = work / 'src/driver.ion'
    stage1 = work / ('stage 1' + SUFFIX)
    stage2 = sdk / ('ion-bootstrap' + SUFFIX)
    for compiler, output in [(seed, stage1), (stage1, stage2)]:
        subprocess.run([compiler, 'bootstrap', source, output, sdk, *cxx], check=True)
    ir = work / 'compiler.ll'
    def emit_ir(compiler):
        subprocess.run([compiler, 'llvm', source, ir, sdk, *cxx, '-DION_COMPILER'], check=True)
        return ir.read_bytes()
    first = emit_ir(stage1)
    if b'define ' not in first or first != emit_ir(stage2):
        raise RuntimeError('stage1 and stage2 LLVM IR differ')
    return seed, stage1, stage2, cxx


if __name__ == '__main__':
    archive = Path(sys.argv[1]).resolve()
    with tempfile.TemporaryDirectory() as tmp:
        _, _, stage2, _ = build(Path(tmp))
        shutil.copyfile(BOOT / 'README.md', stage2.parent / 'README.md')
        shutil.make_archive(str(archive), 'zip', stage2.parent)
