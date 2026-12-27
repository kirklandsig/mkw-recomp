"""guest_native_patches.h: the code patches of recomp/patches-mkw-180.txt as a table for runtime/cpu/guest_native.c.

Why: on Android the game's own AArch64 code runs as it is, so the patches the recompiler lifts into its C have to be put
into that code at start. Made into the build folder and not versioned: it names words of the game's code.
    python android/scripts/gen_native_patches.py <generated/layout.json> <out.h>
"""

import json
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "recomp"))
import patches  # noqa: E402

HEAD = """// Written by android/scripts/gen_native_patches.py from recomp/patches-mkw-180.txt. Do not edit, do not version.
#pragma once
#define GN_VERSION 180
// n words of gn_words from first on, for the word orig
typedef struct { uint8_t module, set, n, page_mask; uint32_t off, first, orig; } GnPatchSite;
"""


def main() -> None:
    layout = json.loads(Path(sys.argv[1]).read_text(encoding="utf-8"))
    table = patches.load(ROOT / "recomp/patches-mkw-180.txt", [(m["name"], int(m["base"], 16), int(m["size"], 16)) for m in layout])
    table = table[0] if isinstance(table, tuple) else table
    if table.spans:
        sys.exit("gen_native_patches: the patch file has spans, which guest_native.c does not apply")
    names = [m["name"] for m in layout]
    words, sites, spins = [], [], []
    for i, name in enumerate(names):
        for off, (kind, new, orig) in sorted(table.sites.get(name, {}).items()):
            mask = sum(1 << k for k, w in enumerate(new) if isinstance(w, tuple))
            sites.append((i, kind, len(new), mask, off, len(words), orig))
            words += [w[1] if isinstance(w, tuple) else w for w in new]
        spins += [(i, back, head) for back, head in sorted(table.spins.get(name, {}).items())]
    out = [HEAD + "static const char *const gn_modules[] = {" + ", ".join(f'"{n}"' for n in names) + "};"]
    out += ["static const uint32_t gn_words[] = {"]
    out += ["    " + " ".join(f"{w:#x}," for w in words[k : k + 10]) for k in range(0, len(words), 10)]
    out += ["};", "static const GnPatchSite gn_sites[] = {"]
    out += [f"    {{{m}, {k}, {n}, {mask}, {off:#x}, {first}, {orig:#010x}u}}," for m, k, n, mask, off, first, orig in sites]
    out += ["};", "static const struct { uint8_t module; uint32_t back, head; } gn_spins[] = {"]
    out += [f"    {{{m}, {b:#x}, {h:#x}}}," for m, b, h in spins] + ["};", ""]
    path, text = Path(sys.argv[2]), "\n".join(out)
    if not path.is_file() or path.read_text(encoding="utf-8") != text:  # an unchanged file keeps its time: no rebuild
        path.write_text(text, encoding="utf-8")
    print(f"{path.name}: {len(sites)} sites, {len(spins)} spin waits")


if __name__ == "__main__":
    main()
