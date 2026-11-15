"""stack_sample.py PID [N] [--sym DIR] -- poor man's profiler for a running campsim (no admin needed).

Attaches cdb non-invasively N times (default 120), takes the main thread's call stack each time, and prints the functions most often on
top (self) and anywhere on the stack (inclusive). Each attach pauses the process for a fraction of a second; spread over a minute or two
that is a few percent. --sym is the folder holding the campsim.pdb that matches the running exe.
"""
import collections
import re
import subprocess
import sys

CDB = r"C:\Program Files (x86)\Windows Kits\10\Debuggers\x64\cdb.exe"
FRAME = re.compile(r"^[0-9a-f]{2} [0-9a-f`]+ [0-9a-f`]+ (\S+)")


def main():
    args = sys.argv[1:]
    sym = r"C:\Users\Andrew\Downloads\freefalcon-rail\src\Falcon4___x64_Release\Tools\campsim"

    if "--sym" in args:
        i = args.index("--sym")
        sym = args[i + 1]
        del args[i:i + 2]

    pid = int(args[0])
    n = int(args[1]) if len(args) > 1 else 120
    self_c, incl_c, done = collections.Counter(), collections.Counter(), 0

    for _ in range(n):
        out = subprocess.run([CDB, "-pv", "-p", str(pid), "-y", sym, "-c", ".symopt+0x40; ~0 kc 40; qd"],
                             capture_output=True, text=True, timeout=60).stdout
        frames = []

        for line in out.splitlines():
            line = line.strip()
            m = FRAME.match(line)
            name = m[1] if m else (line if re.match(r"^[0-9a-f]{2} ", line) else None)

            if m is None and re.match(r"^[0-9a-f]{2} \S+!", line):
                name = line.split(" ", 1)[1]

            if name:
                name = re.sub(r"\+0x[0-9a-f]+$", "", name.split(" ")[-1] if "!" not in name else name)
                frames.append(name)

        if not frames:
            continue

        done += 1
        self_c[frames[0]] += 1

        for f in set(frames):
            incl_c[f] += 1

    print("%d samples" % done)
    print("--- self (top of stack)")

    for f, c in self_c.most_common(25):
        print("%5.1f%%  %s" % (100.0 * c / done, f))

    print("--- inclusive (anywhere on the stack)")

    for f, c in incl_c.most_common(40):
        print("%5.1f%%  %s" % (100.0 * c / done, f))


if __name__ == "__main__":
    main()
