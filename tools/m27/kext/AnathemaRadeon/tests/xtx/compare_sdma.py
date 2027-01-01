# SPDX-License-Identifier: MIT
"""Compare offline copies with the two AMD writers after tests/fetch_sources.sh."""
import os
from pathlib import Path
import subprocess
import sys
import tempfile

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
sys.path.insert(0, str(ROOT))
import build


def compare(out):
    # Resolve source aliases before the Makefile parser splits expanded path lists.
    for key in ('DRMKMOD', 'FBSD_SYS'):
        os.environ[key] = os.path.realpath(build.env(key))
    drm, sysdir, _, base = build.setup(out)
    jobs = build.drmkmod_jobs(drm, sysdir, out + '/hostobj')
    common = ['-ffunction-sections', '-fdata-sections', '-O1',
              '-fsanitize=undefined', '-fno-sanitize-recover=all']
    objects = []
    for rev in ('52', '60'):
        name = f'sdma_v{rev[0]}_{rev[1]}.c'
        # Use the same include paths and per-file flags as the simulated chip.
        (_, src, _, extra), = [j for j in jobs if Path(j[1]).name == name]
        obj = out + '/' + name + '.o'
        subprocess.run(build.host_flags(base) + extra + common +
                       ['-I' + str(Path(src).parent), '-DSDMA_REV=' + rev,
                        HERE / 'sdma_writer.c', '-o', obj], check=True)
        objects.append(obj)
    build.check_licences(objects)

    # Drop the rest of the driver. No command submission or device transport.
    exe = out + '/compare'
    subprocess.run(['clang++', '-std=c++17', '-Wall', '-Wextra', '-Werror',
                    '-no-pie', '-Wl,--gc-sections', HERE / 'sdma_reference.cpp',
                    ROOT / 'user/xtx/packet.cpp', '-o', exe] + common + objects, check=True)
    subprocess.run([exe], check=True)


if __name__ == '__main__':
    with tempfile.TemporaryDirectory() as tmp:
        compare(tmp)
