"""symbols.py QEMU_BINARY < hvtrace.log: replace the binary's offsets with function names and drop host pointers."""
import os, re, subprocess, sys

binary, log = sys.argv[1], sys.stdin.read()
name = re.escape(os.path.basename(binary))
offsets = sorted(set(re.findall(name + r"\+(0x[0-9a-f]+)", log)))
found = subprocess.run(["atos", "-o", binary, "-arch", "arm64", "-offset", *offsets],
                       check=True, capture_output=True, text=True).stdout.splitlines()
assert len(found) == len(offsets), "atos must answer once per offset"
names = {o: f.replace("(anonymous namespace)::", "").split("(")[0].strip() for o, f in zip(offsets, found)}
log = re.sub(name + r"\+(0x[0-9a-f]+)", lambda m: names[m[1]] or m[0], log)
sys.stdout.write(re.sub(r" hva=\S+", "", log))
