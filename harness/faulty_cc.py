#!/usr/bin/env python3
"""A deliberately broken "compiler", for proving the find-and-reduce pipeline
when the real compilers do not fail (AGENTS.md, section 9).

  faulty_cc.py --fault wrong REAL_COMPILER [args...]
  faulty_cc.py --fault ice   REAL_COMPILER [args...]

wrong  miscompiles the modulo operator: every `a % b` is compiled as `a / b`.
ice    reports an internal compiler error for any line that contains both a
       left shift and a modulo.

Everything else is passed to the real compiler unchanged.
"""
import os
import subprocess
import sys


def main():
    if len(sys.argv) < 4 or sys.argv[1] != "--fault" or sys.argv[2] not in ("wrong", "ice"):
        sys.exit(__doc__)
    fault, args = sys.argv[2], sys.argv[3:]
    sources = [a for a in args if a.endswith((".c", ".cpp")) and os.path.exists(a)]
    temps = []
    try:
        for src in sources:
            with open(src) as f:
                text = f.read()
            if fault == "ice":
                for line in text.splitlines():
                    if " << " in line and " % " in line:
                        print("%s: internal compiler error: in fold_shift_of_modulo, at "
                              "seeded-fault.c:42" % src, file=sys.stderr)
                        sys.exit(4)
            else:
                tmp = os.path.join(os.path.dirname(src) or ".",
                                   ".faulty-%d-%s" % (os.getpid(), os.path.basename(src)))
                with open(tmp, "w") as f:
                    f.write(text.replace(" % ", " / "))
                temps.append(tmp)
                args[args.index(src)] = tmp
        sys.exit(subprocess.run(args).returncode)
    finally:
        for tmp in temps:
            try:
                os.remove(tmp)
            except OSError:
                pass


if __name__ == "__main__":
    main()
