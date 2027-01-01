#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Our network drivers on QEMU's chip models, on the host: no macOS, no guest. See harness.cpp.
usage: run.py [-t TREE] [-q QEMU] [--trace DIR] [--mutate] [MODEL...]        TREE: a folder with AnathemaEM, shared, ... (default: this one)
QEMU without our models (hw/net) knows only e1000, e1000e and igb; the others are skipped then."""
import argparse, concurrent.futures as cf, os, re, shutil, subprocess, sys, tempfile, time
from pathlib import Path

HERE = Path(__file__).resolve().parent; sys.path.insert(0, str(HERE))
# model: (driver, further -device properties, row in harness.cpp's table)
MODELS = {
    "e1000e": ("EM", "", "e1000"), "i219": ("EM", "", "i219"), "i219-flush": ("EM", "device-id=0x156f,x-flush-required=on", "i219"), "i219-lpt": ("EM", "device-id=0x153a", "e1000"),
    "igb": ("EM", "", "igb"), "i210": ("EM", "", "igb"),
    "e1000": ("GbE", "", "e1000"), "e1000-em": ("EM", "", "e1000"), "e1000e-gbe": ("GbE", "", "e1000"), "i219-gbe": ("GbE", "", "i219"),
    "igc": ("IGC", "", "igc"), "x520": ("IX", "", "ix"), "x550": ("IX", "", "ix"),
    "aqc107": ("AQ", "", "aq"), "aqc113": ("AQ", "", "aq"), "aqc107-108": ("AQ", "device-id=0x08b1,speed=10000", "aq"),   # a 5 Gbit/s part whose link says 10
    "bcm57766": ("BGE", "", "bge"), "yukon": ("MSK", "", "msk"),
    "rtl8168": ("RE", "", "re"), "rtl8125": ("RGE", "", "rge"), "rtl8126": ("RGE", "", "rge"), "ar8171": ("ALC", "", "alc"),
    "vmxnet3": ("VMX", "", "vmx"), "vmxnet3-tap": ("VMX", "", "vmx"),   # -tap: on a tap device in a network namespace of our own, so that QEMU offers large receive and checked sums
    # ids no model shows by itself; FAKE_CFG changes what the driver reads from the configuration space, FASTEST and REFUSE are what must come of it
    "bcm57766-57791": ("BGE", "device-id=0x16b4", "bge", {"FAKE_CFG": "2=0x16b2", "FASTEST": "100"}), "bcm57766-57795": ("BGE", "device-id=0x16b4", "bge", {"FAKE_CFG": "2=0x16b6", "FASTEST": "100"}), "bcm57766-57765": ("BGE", "device-id=0x16b4", "bge", {"FASTEST": "1000"}),
    # the older PCI Express Broadcoms: their number on the BCM57766's model, so only the driver's own ways through its code, not the chips
    "bcm57766-5750a1": ("BGE", "", "bge", {"FAKE_CFG": "2=0x1677 0x6a=0x4001", "FASTEST": "1000"}),
    "bcm57766-5751f": ("BGE", "", "bge", {"FAKE_CFG": "2=0x167e 0x6a=0x4201", "FASTEST": "100"}),
    "bcm57766-5752": ("BGE", "", "bge", {"FAKE_CFG": "2=0x1600 0x6a=0x6002", "FASTEST": "1000"}),
    "bcm57766-5755m": ("BGE", "", "bge", {"FAKE_CFG": "2=0x1673 0x6a=0xa002", "FASTEST": "1000"}),
    "bcm57766-5722": ("BGE", "", "bge", {"FAKE_CFG": "2=0x165a 0x6a=0xa200", "FASTEST": "1000"}),
    "bcm57766-5787": ("BGE", "", "bge", {"FAKE_CFG": "2=0x169b 0x6a=0xb002", "FASTEST": "1000"}),
    "bcm57766-5906": ("BGE", "", "bge", {"FAKE_CFG": "2=0x1712 0x6a=0xc002", "REFUSE": "late"}),
    "bcm57766-5784": ("BGE", "", "bge", {"FAKE_CFG": "2=0x1698 0x6a=0xf000 0xbc=0x4100 0xbe=0x578", "FASTEST": "1000"}),
    "bcm57766-5785": ("BGE", "", "bge", {"FAKE_CFG": "2=0x1699 0x6a=0xf000 0xbc=0x5100 0xbe=0x578", "FASTEST": "1000"}),
    "bcm57766-57780": ("BGE", "", "bge", {"FAKE_CFG": "2=0x1692 0x6a=0xf000 0xbc=0x1 0xbe=0x5778", "FASTEST": "1000"}),
    "bcm57766-57790": ("BGE", "", "bge", {"FAKE_CFG": "2=0x1694 0x6a=0xf000 0xbc=0x1 0xbe=0x5778", "FASTEST": "100"}),
    "bcm57766-5720": ("BGE", "", "bge", {"FAKE_CFG": "2=0x1684 0x6a=0xf000 0xbc=0x0000 0xbe=0x0572", "REFUSE": "late"}),
    # the older Atheros: their number on the AR8171's model, as above
    "ar8171-8172": ("ALC", "", "alc", {"PHY100": "1", "FAKE_CFG": "2=0x10a0", "FASTEST": "100"}),
    "ar8171-8131": ("ALC", "", "alc", {"FAKE_CFG": "2=0x1063", "FASTEST": "1000"}),
    "ar8171-8132": ("ALC", "", "alc", {"PHY100": "1", "FAKE_CFG": "2=0x1062", "FASTEST": "100"}),
    "ar8171-8151": ("ALC", "", "alc", {"FAKE_CFG": "2=0x1073", "FASTEST": "1000"}),
    "ar8171-8151v2": ("ALC", "", "alc", {"FAKE_CFG": "2=0x1083", "FASTEST": "1000"}),
    "ar8171-8152b": ("ALC", "", "alc", {"PHY100": "1", "FAKE_CFG": "2=0x2060", "FASTEST": "100"}),
    "ar8171-8152b2": ("ALC", "", "alc", {"PHY100": "1", "FAKE_CFG": "2=0x2062", "FASTEST": "100"}),
    "rtl8168-tg3468": ("RE", "", "re", {"FAKE_CFG": "0=0x10ff"}), "rtl8168-eg1032": ("RE", "", "re", {"FAKE_CFG": "0=0x1737 2=0x1032 0x2e=0x24"}),
    "rtl8168-eg1032r2": ("RE", "", "re", {"FAKE_CFG": "0=0x1737 2=0x1032 0x2e=0x15", "REFUSE": "1"}), "yukon-dge560sx": ("MSK", "", "msk", {"FAKE_CFG": "0=0x1186 2=0x4002"}),
}
FORWARD = """IOKit/IOLib.h IOKit/IOWorkLoop.h IOKit/IOTimerEventSource.h IOKit/IOFilterInterruptEventSource.h IOKit/IOInterruptEventSource.h
IOKit/IOBufferMemoryDescriptor.h IOKit/IODMACommand.h IOKit/IOMessage.h IOKit/IOMapper.h IOKit/IODeviceMemory.h IOKit/IOService.h IOKit/IOPlatformExpert.h IOKit/IOTypes.h IOKit/pci/IOPCIDevice.h IOKit/network/IOEthernetController.h
IOKit/network/IOEthernetInterface.h IOKit/network/IOEthernetStats.h IOKit/network/IOGatedOutputQueue.h IOKit/network/IOBasicOutputQueue.h
IOKit/network/IONetworkMedium.h IOKit/network/IONetworkStats.h IOKit/network/IONetworkData.h IOKit/network/IOPacketQueue.h sys/systm.h net/kpi_interface.h net/ethernet.h sys/kpi_mbuf.h libkern/libkern.h
libkern/OSByteOrder.h libkern/OSAtomic.h machine/endian.h sys/errno.h kern/clock.h mach/mach_time.h libkern/c++/OSString.h libkern/c++/OSNumber.h pexpert/pexpert.h""".split()
SHARED = {"EM": ["em/if_em_hw.c"], "IGC": None, "IX": None, "BGE": ["bge.cpp", "brgphy.cpp"], "MSK": ["msk.cpp", "eephy.cpp"], "RE": ["re.cpp", "rgephy.cpp", "re_pci.cpp"], "RGE": ["rge.cpp", "rge_r26.cpp"]}
SUB = {"EM": "em", "IGC": "igc", "IX": "ix"}


def build(tree, drv, tmp, edits=()):
    d = tmp / "src"; shutil.copytree(tree / f"Anathema{drv}", d / f"Anathema{drv}"); shutil.copytree(tree / "shared", d / "shared")
    for f, old, new in edits:
        p = d / f; s = p.read_text(); assert old in s, f"{f}: nothing to change: {old}"; p.write_text(s.replace(old, new))
    inc = tmp / "inc"
    for h in FORWARD:
        (inc / h).parent.mkdir(parents=True, exist_ok=True); (inc / h).write_text(f'#include "{HERE}/fakekit.h"\n')
    k = d / f"Anathema{drv}"; src = [k / f"Anathema{drv}.cpp"]
    if drv in SUB: src += sorted((k / SUB[drv]).glob("*.c")) + sorted((k).glob("ix_glue.c"))
    else: src += [k / s for s in SHARED.get(drv) or []]
    objs = []; san = ["-fsanitize=address,bounds,shift-exponent,integer-divide-by-zero", "-fno-sanitize-recover=all"] if os.getenv("SAN") else []
    flags = [*san, "-g", "-O1", "-w", "-fno-strict-aliasing", "-fwrapv", f'-DDRIVER="{drv.lower()}"', f"-I{inc}", f"-I{HERE}", f"-I{k}"] + ([f"-I{k / SUB[drv]}"] if drv in SUB else [])
    for s in src + [HERE / "harness.cpp"]:
        o = tmp / (s.name + ".o"); c = s.suffix == ".c"
        r = subprocess.run([os.getenv("CC", "clang") if c else os.getenv("CXX", "clang++"), *([] if c else ["-std=gnu++17", "-fpermissive"]), *flags, "-c", s, "-o", o], capture_output=True, text=True)
        if r.returncode: raise SystemExit(f"{drv}: {s.name} does not compile\n" + "\n".join(re.sub(r"^/.*/src/", "", l) for l in r.stderr.splitlines() if "error:" in l) + "\n"[:3000])
        objs.append(o)
    subprocess.run([os.getenv("CXX", "clang++"), *objs, *san, "-rdynamic", "-o", tmp / "t"], check=True)
    return tmp / "t"


os.environ.setdefault("ASAN_OPTIONS", "detect_leaks=0")   # the fake media dictionary keeps none


def run(exe, qemu, model, tmp, args=(), limit=int(os.getenv("LIMIT", "600"))):
    drv, props, row, *env = MODELS[model]; n = tmp / "n"; n.mkdir(exist_ok=True); ram = n / "ram"
    with open(ram, "wb") as f: f.truncate(256 << 20)
    dev = f"{model.split('-')[0]},netdev=n0,addr=04.0,id=dut,mac=52:54:00:12:34:56,romfile=" + ("," + props if props else "")
    tap = model.endswith("-tap");
    netdev = "tap,id=n0,ifname=t0,script=no,downscript=no,vnet_hdr=on" if tap else f"dgram,id=n0,local.type=unix,local.path={n}/qemu,remote.type=unix,remote.path={n}/us"
    q = subprocess.Popen(["unshare", "-rn", "sh", "-c", 'ip tuntap add t0 mode tap vnet_hdr && echo 1 > /proc/sys/net/ipv6/conf/t0/disable_ipv6 && ip link set t0 mtu 9000 up && exec "$@"', "sh"] * tap + [qemu, "-L", "/usr/share/qemu", "-machine", "q35,accel=qtest,memory-backend=m", "-nodefaults", "-display", "none", "-m", "256",
        "-object", f"memory-backend-file,id=m,size=256M,mem-path={ram},share=on", "-qtest", f"unix:{n}/qt,server=on,wait=off", "-qtest-log", "none", "-qmp", f"unix:{n}/qmp,server=on,wait=off",
        "-netdev", netdev, "-device", dev], stderr=open(n / "err", "w"))
    try:
        if tap:   # QEMU keeps the process number: unshare and sh only exec
            for _ in range(100):
                if (n / "qt").exists(): break
                time.sleep(0.1)
        r = subprocess.run((["nsenter", "-t", str(q.pid), "-U", "-n", "--preserve-credentials", "env", "TAP=1"] if tap else []) + [exe, row, n / "qt", n / "qmp", n, ram, *args], stdout=subprocess.PIPE, text=True, errors="replace", timeout=limit, env={**os.environ, **(env[0] if env else {})})
        if r.returncode < 0: r.stdout += f"FAIL  ended by signal {-r.returncode}\n"
        return r.returncode, r.stdout + ("" if r.stdout and "QEMU went away" not in r.stdout else (n / "err").read_text()[-400:])
    except subprocess.TimeoutExpired as e: return 99, (e.stdout or b"").decode(errors="replace") + "FAIL  no end\n"
    finally: q.kill(); q.wait(); ram.unlink(); shutil.rmtree(n)


def main():
    a = argparse.ArgumentParser(description=__doc__); a.add_argument("-t", type=Path, default=HERE.parent.parent); a.add_argument("-q", default=os.getenv("QEMU", "qemu-system-x86_64"))
    a.add_argument("--trace", type=Path); a.add_argument("--build", action="store_true", help="compile only"); a.add_argument("--mutate", action="store_true"); a.add_argument("-s", default="", help="scenarios, comma separated"); a.add_argument("-j", type=int, default=3); a.add_argument("models", nargs="*"); o = a.parse_args()
    known = subprocess.run([o.q, "-L", "/usr/share/qemu", "-device", "help"], capture_output=True, text=True).stdout
    models = [m for m in o.models or MODELS if f'"{m.split("-")[0]}"' in known or print(f"{m}: this QEMU has no such model, skipped")]
    jobs = [(m, None, ()) for m in models]
    if o.mutate:
        import mutants
        jobs = [(m, name, e) for m in models for name, e in mutants.of(MODELS[m][0], o.t)
                if (m, name) != ("e1000", "left on after the interrupt")]   # no message interrupts there: macOS switches nothing on
    def one(j):
        m, name, edits = j
        with tempfile.TemporaryDirectory(dir=os.getenv("TMPDIR")) as t:
            t = Path(t)
            try: exe = build(o.t, MODELS[m][0], t, edits)
            except SystemExit as e: return m, name, 98, str(e)
            if o.build: return m, name, 0, ""
            args = ["--trace", o.trace.resolve() / f"{m}.txt"] if o.trace else []
            return m, name, *run(exe, o.q, m, t, args + [s for s in o.s.split(",") if s])
    if o.trace: o.trace.mkdir(parents=True, exist_ok=True)
    wrong = 0
    with cf.ThreadPoolExecutor(o.j) as ex:
        for m, name, rc, out in ex.map(one, jobs):
            if name is None: print(f"== {m} (Anathema{MODELS[m][0]})\n{out}", end=""); wrong += rc != 0
            else:
                hit = rc == 1 and "FAIL" in out; wrong += not hit
                print(f"{'caught' if hit else 'MISSED'}  {m}: {name}   {next((l[6:130] for l in out.splitlines() if 'FAIL' in l), out[-200:] if not hit else '')}")
            sys.stdout.flush()
    print(f"{len(jobs)} runs, {wrong} wrong"); return wrong != 0


if __name__ == "__main__": sys.exit(main())
