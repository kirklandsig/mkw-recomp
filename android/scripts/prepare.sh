#!/bin/bash
# android/scripts/prepare.sh GAME.nup: everything made from your own copy of the game, once: its program files, the C the recompiler
# writes, the shaders as SPIR-V. Hours on a small PC, ~10 GB in $MKW_WORK. Each step is skipped when its output is there:
# delete a folder to make it again. Nothing of it may leave your machine.
. "$(dirname "$0")/env.sh"
NUP=${1:?usage: android/scripts/prepare.sh GAME.nup (an already decrypted dump of version 1.8.0)}
J=${J:-$(nproc)}
cd "$ROOT"
if [ ! -s "$W/game/exefs/main" ]; then
    say "program files"
    "$PY" tools/prepare/nup.py extract "$NUP" "$W/game" --part exefs
fi
if [ ! -s "$W/generated/layout.json" ]; then
    say "the game's code as C"
    "$PY" recomp/gen.py --exefs "$W/game/exefs" --out "$W/generated" --jobs "$J"
fi
if [ ! -s "$W/shaders/index.csv" ]; then
    say "shader programs"
    "$PY" tools/shaders/extract.py --romfs "$NUP" --exefs "$W/game/exefs" --out "$W/shaders"
fi
[ -s "$W/pipeline-pairs.bin" ] || "$PY" tools/shaders/pipeline_pairs.py --shaders "$W/shaders" --out "$W/pipeline-pairs.bin"
export LD_LIBRARY_PATH=$KIT/lib
if [ ! -e "$W/spirv/.done" ]; then
    say "shaders as SPIR-V"
    native=$(cd sm86/native && "$PY" -c "import sys, native_build; from pathlib import Path; print(native_build.library([sys.argv[1]], Path(sys.argv[2]), None))" "$TC/clang" "$W/sm86native")
    "$PY" tools/shaders/translate.py --shaders "$W/shaders" --out "$W/spirv" --glslc "$KIT/bin/glslc" --no-validate --jobs "$J" --native "$native"
    touch "$W/spirv/.done"
fi
if [ ! -s "$W/spirv-opt/shaders.pack" ]; then
    say "shaders optimised (a third of the size: the driver's compiler runs out of memory without it)"
    mkdir -p "$W/spirv-opt"
    find "$W/spirv" -maxdepth 1 -name '*.res.json' -exec cp -t "$W/spirv-opt/" {} +
    export KIT W
    one() {   # an optimiser that fails keeps the original
        for f in "$@"; do
            o=$W/spirv-opt/$(basename "$f")
            [ -s "$o" ] && continue
            timeout 200 "$KIT/bin/spirv-opt" --target-env=vulkan1.3 -O --strip-debug "$f" -o "$o.t" 2>/dev/null && mv "$o.t" "$o" || { rm -f "$o.t"; cp "$f" "$o"; }
        done
    }
    export -f one
    find "$W/spirv" -maxdepth 1 -name '*.spv' -print0 | xargs -0 -P "$J" -n 12 bash -c 'one "$@"' _
    "$PY" android/scripts/lane16.py "$W/spirv" "$W/spirv-opt" "$KIT/bin/glslc"
    "$PY" tools/shaders/pack.py --dir "$W/spirv-opt"
fi
say done
