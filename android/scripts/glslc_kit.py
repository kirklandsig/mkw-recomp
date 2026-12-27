"""glslc, spirv-opt and spirv-val for the build machine, from the packages tools/build/dist.py pins (sha256 checked).

Why: the NDK's own glslc is too old for the translator's output (it refuses some programs). Run by android/scripts/deps.sh:
    python android/scripts/glslc_kit.py <download folder> <output folder>
"""

import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools/build"))
import dist  # noqa: E402

WANTED = "shaderc|glslang|spirv-tools|spirv-cross|libstdcxx|libgcc"


def main() -> None:
    down, out = Path(sys.argv[1]), Path(sys.argv[2])
    down.mkdir(parents=True, exist_ok=True)
    out.mkdir(parents=True, exist_ok=True)
    src = (ROOT / "tools/build/dist.py").read_text(encoding="utf-8")
    found = re.findall(rf'"({WANTED})": \(CONDA \+ "(linux-64/[^"]+)",\s*"([0-9a-f]{{64}})"', src)
    if not found:
        sys.exit("glslc_kit: tools/build/dist.py no longer names the shader compiler's packages this way")
    for _, path, sha in found:
        dist.unpack_conda(dist.fetch(dist.CONDA + path, sha, dl=down), out)


if __name__ == "__main__":
    main()
