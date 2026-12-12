#!/bin/sh
# Builds Snake Leg Keys without Gradle, with Ubuntu's Android packages:
#   apt install aapt apksigner dalvik-exchange zipalign android-sdk-platform-23
# Usage: ./build.sh <keystore> [storepass]   (a new keystore is made if missing)
set -e
here=$(cd "$(dirname "$0")" && pwd)
ks=${1:-$here/build/keys.jks}; pass=${2:-snakeleg}
sdk=/usr/lib/android-sdk; jar=$sdk/platforms/android-23/android.jar
out=$here/build; rm -rf "$out/obj" "$out/gen"; mkdir -p "$out/obj" "$out/gen"
aapt package -f -m -J "$out/gen" -M "$here/AndroidManifest.xml" -S "$here/res" -A "$here/assets" -I "$jar" -F "$out/unsigned.apk"
javac -source 8 -target 8 -nowarn -Xlint:-options -bootclasspath "$jar" -classpath "$jar" -d "$out/obj" \
  $(find "$here/src" "$out/gen" -name '*.java')
dalvik-exchange --dex --min-sdk-version=23 --output="$out/classes.dex" "$out/obj"
(cd "$out" && aapt add unsigned.apk classes.dex >/dev/null)
zipalign -f -p 4 "$out/unsigned.apk" "$out/aligned.apk"
[ -f "$ks" ] || keytool -genkeypair -keystore "$ks" -storepass "$pass" -keypass "$pass" -alias keys \
  -keyalg RSA -keysize 2048 -validity 10000 -dname "CN=Snake Leg Keys"
apksigner sign --ks "$ks" --ks-pass "pass:$pass" --out "$out/SnakeLegKeys.apk" "$out/aligned.apk"
apksigner verify "$out/SnakeLegKeys.apk" && echo "-> $out/SnakeLegKeys.apk"
