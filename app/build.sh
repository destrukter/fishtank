#!/usr/bin/env bash
# Builds Fishtank.apk without Gradle, using the Android SDK tools directly.
# Needs: ~/Android/jdk (JDK 17) and ~/Android/Sdk with platforms;android-34 and build-tools;34.0.0
set -euo pipefail
cd "$(dirname "$0")"
export JAVA_HOME="${JAVA_HOME:-$HOME/Android/jdk}"
export PATH="$JAVA_HOME/bin:$PATH"
SDK="${ANDROID_HOME:-$HOME/Android/Sdk}"
BT="$SDK/build-tools/34.0.0"
JAR="$SDK/platforms/android-34/android.jar"
OUT=build
rm -rf "$OUT" && mkdir -p "$OUT/res" "$OUT/gen" "$OUT/classes" "$OUT/dex"

"$BT/aapt2" compile --dir res -o "$OUT/res/res.zip"
"$BT/aapt2" link -I "$JAR" --manifest AndroidManifest.xml --java "$OUT/gen" \
    -o "$OUT/unsigned.apk" "$OUT/res/res.zip"
javac -Xlint:-options --release 11 -encoding UTF-8 -classpath "$JAR" -d "$OUT/classes" \
    $(find src "$OUT/gen" -name '*.java')
"$BT/d8" --release --min-api 26 --lib "$JAR" --output "$OUT/dex" $(find "$OUT/classes" -name '*.class')
(cd "$OUT/dex" && zip -q -j ../unsigned.apk classes.dex)
"$BT/zipalign" -f -p 4 "$OUT/unsigned.apk" "$OUT/aligned.apk"

# Debug-style signing key, kept outside the repository
KS="$HOME/.android/fishtank-debug.keystore"
if [ ! -f "$KS" ]; then
  mkdir -p "$HOME/.android"
  keytool -genkeypair -keystore "$KS" -storepass android -keypass android -alias fishtank \
      -keyalg RSA -keysize 2048 -validity 10000 -dname "CN=Fishtank Debug" >/dev/null 2>&1
fi
"$BT/apksigner" sign --ks "$KS" --ks-pass pass:android --ks-key-alias fishtank \
    --out Fishtank.apk "$OUT/aligned.apk"
echo "Built $(pwd)/Fishtank.apk ($(stat -c %s Fishtank.apk) bytes)"
