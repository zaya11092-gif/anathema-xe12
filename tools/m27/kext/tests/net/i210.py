#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""i210.py [-v] [TREE]: AnathemaEM of a tree (default: this one) against the I210 in i210.cpp. No QEMU, a few seconds."""
import os, pathlib, re, shutil, subprocess, sys, tempfile
HERE = pathlib.Path(__file__).resolve().parent
args = [a for a in sys.argv[1:] if a != "-v"]
tree = pathlib.Path(args[0]).resolve() if args else HERE.parent.parent
with tempfile.TemporaryDirectory(dir=os.getenv("TMPDIR")) as t:
    t = pathlib.Path(t); inc = t / "inc"; k = t / "AnathemaEM"
    shutil.copytree(tree / "AnathemaEM", k); shutil.copytree(tree / "shared", t / "shared")
    h = k / "em/if_em.h"; s = h.read_text(); store = "*(volatile uint32_t *)(h + o) = v;"   # a write does something on a chip; what a read finds, the model has put there
    assert s.count(store) == 1, "em_bus_write_4 has changed"
    s = s.replace(store, "chipWrite(h, o, v);").replace("static inline void\nem_bus_write_4", "#ifdef __cplusplus\nextern \"C\"\n#endif\nvoid chipWrite(uintptr_t, uint64_t, uint32_t);\nstatic inline void\nem_bus_write_4")
    h.write_text(s)
    todo = [*k.glob("*.cpp"), *k.glob("em/*"), *(t / "shared").glob("*.h")]
    for h in {h for f in todo for h in re.findall(r"#\s*include\s*<((?:IOKit|sys|mach|machine|pexpert|net|libkern|kern)/[^>]*)>", f.read_text())} - {"sys/types.h", "sys/param.h"}:
        (inc / h).parent.mkdir(parents=True, exist_ok=True); (inc / h).write_text(f'#include "{HERE}/fakekit.h"\n')
    flags = ["-w", "-g", "-O1", "-fno-strict-aliasing", "-fsanitize=address,bounds", f"-I{inc}", f"-I{HERE}", f"-I{k}", f"-I{k}/em"]
    subprocess.run(["clang", *flags, "-c", k / "em/if_em_hw.c", "-o", t / "hw.o"], check=True)
    subprocess.run(["clang++", "-std=gnu++17", "-fpermissive", *flags, HERE / "i210.cpp", k / "AnathemaEM.cpp", t / "hw.o", "-o", t / "t"], check=True)
    sys.exit(subprocess.run([t / "t"] + ["-v"] * ("-v" in sys.argv), env={**os.environ, "ASAN_OPTIONS": "detect_leaks=0"}, timeout=300).returncode)
