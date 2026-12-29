#!/usr/bin/env python3
"""ommx2_reg_audit.py -- the post-link gate of the OMMX2 reservation on the a64 (ommx2_a64.cmake):

  * no function in the image may name a resident register (v16-v18, v22-v29, v31 by default: the q/d/s/h/b
    views too) except the ones listed in ALLOW -- the IRQ entry that saves and restores every NEON register
    (bm25_irq_entry), the PPC core (never started on this core on the DE25; its own GPR file) and the OMMX2
    emitter's leaf routines (none so far);
  * the three wrapped symbols exist (__wrap_EMIT_lineF, __wrap_M68K_GetINSNLength, __wrap_EMIT_line4) and their
    __real_ partners are real functions: a sync that made one static or put it under LTO breaks the link, and this
    check names the symbol in words.

Exit 1 fails the build.  Only the operand field of each instruction is read (the address column would match).
Copyright (C) 2026 Ruben Aparicio (@raparici), BigMig project.  MPL-2.0.
"""
import argparse
import collections
import re
import subprocess
import sys

ALLOW = [
    re.compile(r"^bm25_irq_entry$"),            # de25/src/de25_irq.c: saves q0-q31, restores them
    re.compile(r"^bm25_serror_entry$"),         # the same, for SErrors
    re.compile(r"^bm25_ppc_vectors$"),          # de25/src/de25_ppc.c: cpu3's PPC exception entry, saves q0-q31, restores them
    re.compile(r"^bm25_ppcbus_q_to_frame$"),    # de25/src/de25_ppcbus.c: cpu3, inside that entry: READS one v-register
                                                #   (str q<n>) into the entry's saved copy after SYSHandler loaded it
    re.compile(r"^_ZN5Emu683PPC"),              # the PPC core: v22-v26 are its GPR file; not run on this core
    re.compile(r"^ommx2_file_(zero|save|load)$"),   # ommx2_emit.c: the leaf routines that ARE the file's save/load/zero
    re.compile(r"^ommx2_bank_"),                # ommx2_banks.c: the per-task bank switch (through the three above)
    re.compile(r"^(get|set)_fpn_as_(double|single)$"),  # a64 vectors.c (upstream v26.0): a data abort's FP load or store
                                                #   reads or writes the one v-register the faulting instruction names
]
# upstream's MainLoop zeroes the low half of v28 ONCE at its entry (a64/src/ExecutionLoop.c:308, inline asm
# `mov v28.d[0], xzr`): before any guest code runs, when the vector file is zero anyway.  Allowed as exactly that.
ALLOW_EXACT = {"MainLoop": (28, "mov", 1)}
WRAPS = ["EMIT_lineF", "M68K_GetINSNLength", "EMIT_line4"]


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("elf")
    ap.add_argument("--objdump", default="aarch64-none-elf-objdump")
    ap.add_argument("--nm", default="aarch64-none-elf-nm")
    ap.add_argument("--residents", default="16,17,18,22,23,24,25,26,27,28,29,31")
    ap.add_argument("--verbose", action="store_true")
    a = ap.parse_args()
    regs = [int(x) for x in a.residents.split(",")]
    pat = re.compile(r"\b[vqdshb](%s)\b" % "|".join(str(r) for r in regs))

    dis = subprocess.run([a.objdump, "-d", "--no-show-raw-insn", a.elf], capture_output=True, text=True, errors="replace")
    if dis.returncode != 0:
        print("ommx2 audit: objdump failed: %s" % dis.stderr.strip()[:200]); return 2
    fn = None
    hits = collections.defaultdict(lambda: collections.Counter())
    mnem = collections.defaultdict(set)
    for line in dis.stdout.splitlines():
        m = re.match(r"^[0-9a-f]+ <([^>]+)>:", line)
        if m:
            fn = m.group(1); continue
        if fn is None or "\t" not in line:
            continue
        fields = line.split("\t")           # "addr:", mnemonic, operands -- never the address column
        ops = fields[-1]
        found = pat.findall(ops)
        for r in found:
            hits[fn][int(r)] += 1
        if found:
            mnem[fn].add(fields[-2].strip() if len(fields) >= 3 else ops.split()[0])
    bad = 0
    allowed = 0
    for f in sorted(hits):
        if any(p.match(f) for p in ALLOW):
            allowed += 1
            if a.verbose:
                print("ommx2 audit: allowed  %-40s %s" % (f, dict(hits[f])))
            continue
        if f in ALLOW_EXACT:
            reg, mn, count = ALLOW_EXACT[f]
            if dict(hits[f]) == {reg: count} and mnem[f] == {mn}:
                allowed += 1
                if a.verbose:
                    print("ommx2 audit: allowed  %-40s exactly %d x %s v%d" % (f, count, mn, reg))
                continue
        bad += 1
        print("ommx2 audit: VIOLATION %-40s names resident v%s (%s)" % (f, ", v".join(str(k) for k in sorted(hits[f])), ", ".join(sorted(mnem[f]))))

    nm = subprocess.run([a.nm, a.elf], capture_output=True, text=True, errors="replace")
    syms = {}
    for line in nm.stdout.splitlines():
        parts = line.split()
        if len(parts) == 3:
            syms[parts[2]] = parts[1]
    for w in WRAPS:
        if syms.get("__wrap_" + w) not in ("T", "t"):
            print("ommx2 audit: MISSING __wrap_%s (the hook is not in the image)" % w); bad += 1
        if syms.get(w) not in ("T", "t"):
            print("ommx2 audit: %s is not a global function any more: the --wrap no longer binds (upstream sync?)" % w); bad += 1

    print("ommx2 audit: %d function(s) name a resident register: %d allowed, %d violation(s); wraps %s"
          % (len(hits), allowed, bad - sum(1 for w in WRAPS if syms.get("__wrap_" + w) not in ("T", "t")), "ok" if bad == 0 else "see above"))
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
