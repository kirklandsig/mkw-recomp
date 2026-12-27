"""The four programs that index their work with the console's lane number, for GPUs whose subgroups have 16 lanes (Mali).

Why: the game's GPU runs 32 threads a warp and four of its compute programs (the running totals that give each part of
a tree its place in the instance list) take "warp * 32 + lane" as the index of the element to work on. On a Mali-G615 a
subgroup has 16 lanes: elements 16-31 of every 32 were never done and 0-15 twice, so trunks had no leaves and trees and
cactuses flickered. With fewer than 32 lanes the index is the local invocation's instead. The translator should do this
itself, for every program (sm86/translate/glsl and sm86/native/translate.c); until then:
    python android/scripts/lane16.py <folder of translate.py's output> <folder of the .spv to replace> <glslc>
The programs are known by the hash of the 1.8.0 game's; with another version nothing matches and it says so.
"""

import re
import subprocess
import sys
from pathlib import Path

LOCAL = "(gl_SubgroupSize < 32u ? gl_LocalInvocationID.x : {})"
SCALED = (r"\((r\d+) \* 0x20u \+ (r\d+)\)", lambda m: f"({m[1]} * 0x20u + {LOCAL.format(m[2])})")
ADDED = (r"(r2) = \(\((r12)\) \+ \((ur4)\) \+ \(0u\)\)", lambda m: f"{m[1]} = ({LOCAL.format(m[2])} + ({m[3]}) + (0u))")
PROGRAMS = {"0dfb6f86": SCALED, "d9f66422": SCALED, "f674ba3a": SCALED, "27a544d9": ADDED}


def main() -> None:
    glsl, spv, glslc = Path(sys.argv[1]), Path(sys.argv[2]), sys.argv[3]
    done = 0
    for name, (pattern, new) in PROGRAMS.items():
        for f in glsl.glob(f"{name}*.glsl"):
            text, n = re.subn(pattern, new, f.read_text(encoding="utf-8"))
            if n != 1:
                sys.exit(f"lane16: {f.name}: {n} places instead of 1: the translator's output changed, look at it again")
            out = spv / f"{f.stem}.spv"
            tmp = out.with_suffix(".tmp")  # the .spv may be a hard link to another folder's: replaced, never written into
            cmd = [glslc, "--target-env=vulkan1.3", "-O", "-fshader-stage=comp", "-x", "glsl", "-o", str(tmp), "-"]
            subprocess.run(cmd, input=text, text=True, check=True)
            tmp.replace(out)
            done += 1
    print(f"lane16: {done} of {len(PROGRAMS)} programs")
    if done != len(PROGRAMS):
        print("lane16: not the 1.8.0 game's shaders? On a GPU with 16 lanes its trees will flicker", file=sys.stderr)


if __name__ == "__main__":
    main()
