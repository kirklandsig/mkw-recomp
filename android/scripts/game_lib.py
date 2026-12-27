"""libmkwgame.so for Android from the compiled chunks of the game's code. Run by android/scripts/build.sh: game_lib.py <MKW_WORK>.

Why apart from build.py: Android resolves a library's imports only from the libraries it names, so this one is linked
against libmain.so, and its hundreds of thousands of relocations are packed (--pack-dyn-relocs) to load in time.
"""

import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools/build"))
import build  # noqa: E402


def main() -> None:
    work = Path(sys.argv[1])
    build.set_arch("aarch64")
    tables = work / "tables"
    tables.mkdir(exist_ok=True)
    glue = tables / "modules.c"
    glue.write_text(build.module_glue(work / "generated", work / "game/exefs", True), encoding="utf-8")
    inc = [f"-I{d}" for d in sorted({p.parent for p in build.RUNTIME.rglob("*.h")})]
    flags = [*build.GEN_FLAGS, "-fPIC", f'-DRT_GAME_ID="{build.game_id()}"', *inc, f"-I{work / 'generated'}"]
    subprocess.run([build.LINUX.cc, "-std=gnu11", *flags, "-c", str(glue), "-o", str(tables / "modules.o")], check=True)
    objects = sorted(str(p) for m in build.gen_modules(work / "generated") for p in (work / "obj" / m).glob("*.o"))
    (tables / "link.rsp").write_text("\n".join(objects), encoding="utf-8")
    link = ["-shared", "-fuse-ld=lld", "-Wl,-soname,libmkwgame.so", "-Wl,-z,noexecstack", "-Wl,-z,max-page-size=16384"]
    link += ["-Wl,--pack-dyn-relocs=android+relr", "-o", str(work / "libmkwgame.so"), str(tables / "modules.o")]
    link += [f"@{tables / 'link.rsp'}", str(ROOT / "build/dist/linux-aarch64/libmain.so")]
    subprocess.run([build.LINUX.cc, *link], check=True)
    print(f"libmkwgame.so: {len(objects)} objects, game id {build.game_id()}")


if __name__ == "__main__":
    main()
