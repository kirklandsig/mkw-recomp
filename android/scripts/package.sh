#!/bin/bash
# android/scripts/package.sh: mkw.apk from the two libraries, SDL's activity and android/app, signed with a key made here. No Gradle.
# The APK holds the game's code: it is yours alone, never share it. Needs a JDK (11 or newer) and the Android SDK.
. "$(dirname "$0")/env.sh"
SDK=${ANDROID_SDK_ROOT:?the Android SDK, with platforms/android-35 and build-tools/35.0.0}
BT=$SDK/build-tools/35.0.0 JAR=$SDK/platforms/android-35/android.jar A=$W/apk
SDL=$W/dl/src/SDL3-3.4.18/android-project/app/src/main
need javac "a JDK"
rm -rf "$A" && mkdir -p "$A/lib/arm64-v8a" "$A/classes" "$A/res/mipmap-xxhdpi"
cp "$SDL/res/mipmap-xxhdpi/ic_launcher.png" "$A/res/mipmap-xxhdpi/"
"$BT/aapt2" compile --dir "$A/res" -o "$A/res.zip"
"$BT/aapt2" link -o "$A/base.apk" -I "$JAR" --manifest "$ROOT/android/app/AndroidManifest.xml" "$A/res.zip"
javac -nowarn -source 11 -target 11 -classpath "$JAR" -d "$A/classes" "$SDL"/java/org/libsdl/app/*.java "$ROOT/android/app/GameActivity.java" 2> "$A/javac.log" ||
    { cat "$A/javac.log" >&2; exit 1; }
find "$A/classes" -name '*.class' > "$A/classes.txt"
java -cp "$BT/lib/d8.jar" com.android.tools.r8.D8 --release --min-api 33 --lib "$JAR" --output "$A" @"$A/classes.txt"
"$TC/llvm-strip" --strip-unneeded -o "$A/lib/arm64-v8a/libSDL3.so" "$P/lib/libSDL3.so"
"$TC/llvm-strip" --strip-debug -o "$A/lib/arm64-v8a/libmain.so" "$ROOT/build/dist/linux-aarch64/libmain.so"
"$TC/llvm-strip" --strip-debug -o "$A/lib/arm64-v8a/libmkwgame.so" "$W/libmkwgame.so"
cp "$A/base.apk" "$A/unaligned.apk"
(cd "$A" && "$PY" -c "import sys, zipfile
with zipfile.ZipFile('unaligned.apk', 'a', zipfile.ZIP_STORED) as z:   # stored: the libraries are mapped from the APK
    for f in sys.argv[1:]: z.write(f)" classes.dex lib/arm64-v8a/*.so)
"$BT/zipalign" -f -P 16 4 "$A/unaligned.apk" "$A/aligned.apk"
KEY=$W/debug.jks
[ -f "$KEY" ] || keytool -genkeypair -keystore "$KEY" -storepass android -keypass android -alias a -keyalg RSA -keysize 2048 -validity 20000 -dname CN=local 2>/dev/null
java -jar "$BT/lib/apksigner.jar" sign --ks "$KEY" --ks-pass pass:android --v1-signing-enabled false --out "$W/mkw.apk" "$A/aligned.apk"
ls -la "$W/mkw.apk"
