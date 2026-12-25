#!/usr/bin/env bash
# The Java bridge against the real Tenjin SDK: TenjinBridge.java compiles with android.jar and the AARs that
# build.gradle names, and every JNI name and signature in bridge_android.cpp matches the compiled class.
#
#   test/java.sh
#
# Then test/java/TenjinBridgeTest.java runs the bridge on a JVM over stand-ins of the SDK and Android
# (test/java/stubs): the advertising id and the consent.
#
# Needs java, javac, javap, curl, unzip and an Android SDK platform (ANDROID_JAR, default: the newest in
# ~/Android/Sdk/platforms). The AARs are downloaded once into WORK (/var/tmp/tenjin-test by default).

set -euo pipefail

cd "$(dirname "$0")/.."

WORK=${WORK:-/var/tmp/tenjin-test}/java
ANDROID_JAR=${ANDROID_JAR:-$(ls -d "$HOME"/Android/Sdk/platforms/android-*/android.jar | sort -V | tail -1)}
GRADLE=tenjin/manifests/android/build.gradle
CPP=tenjin/src/bridge_android.cpp
mkdir -p "$WORK/aar"

aar() { # aar <group> <artifact> <version> <repository>: classes.jar of the AAR, downloaded once
  local file="$WORK/aar/$2-$3"

  if [ ! -f "$file.jar" ]; then
    curl -sSfL "$4/${1//.//}/$2/$3/$2-$3.aar" -o "$file.aar"
    unzip -p "$file.aar" classes.jar > "$file.jar"
  fi

  echo "$file.jar"
}

version() { # the version build.gradle asks for
  grep -oP "'$1:\K[^']+" "$GRADLE"
}

MAVEN=https://repo1.maven.org/maven2
GOOGLE=https://dl.google.com/dl/android/maven2
CP="$ANDROID_JAR"
CP="$CP:$(aar com.tenjin android-sdk "$(version com.tenjin:android-sdk)" $MAVEN)"
CP="$CP:$(aar com.google.android.gms play-services-ads-identifier \
  "$(version com.google.android.gms:play-services-ads-identifier)" $GOOGLE)"
CP="$CP:$(aar com.google.android.gms play-services-basement 18.9.0 $GOOGLE)"

OUT="$WORK/classes"
rm -rf "$OUT"
mkdir -p "$OUT"
# Java 8, as the build server compiles extension sources
javac -nowarn -encoding UTF-8 --release 8 -Xlint:-options -cp "$CP" -d "$OUT" tenjin/src/java/com/maningame/tenjin/TenjinBridge.java
echo "ok  TenjinBridge.java compiles against $(basename "$(dirname "$ANDROID_JAR")") and the SDK"

# Every GetStaticMethodID(bridge, "<name>", "<signature>") must exist as a public static method
JNI_OK=1
SIGNATURES=$(javap -s -p -cp "$OUT" com.maningame.tenjin.TenjinBridge)
COUNT=0

while read -r name signature; do
  COUNT=$((COUNT + 1))

  if ! grep -A1 -E "public static .*[ .]$name\(" <<< "$SIGNATURES" | grep -qF "descriptor: $signature"; then
    echo "JNI mismatch: TenjinBridge.$name $signature"
    JNI_OK=0
  fi
done < <(grep -oP 'GetStaticMethodID\(bridge, "\K[^"]+", "[^"]+' "$CPP" | sed 's/", "/ /')

grep -q 'LoadClass(env, "com.maningame.tenjin.TenjinBridge")' "$CPP" || { echo "JNI mismatch: class name"; JNI_OK=0; }
grep -q 'class com.maningame.tenjin.TenjinBridge' tenjin/manifests/android/tenjin.pro || {
  echo "the ProGuard rule does not keep TenjinBridge"
  JNI_OK=0
}

[ "$JNI_OK" = 1 ] || exit 1
echo "ok  $COUNT JNI methods match the class"

STUBS="$WORK/stubs"
rm -rf "$STUBS"
mkdir -p "$STUBS"
javac -nowarn -encoding UTF-8 --release 8 -Xlint:-options -d "$STUBS" $(find test/java -name '*.java') \
  tenjin/src/java/com/maningame/tenjin/TenjinBridge.java
java -cp "$STUBS" TenjinBridgeTest
