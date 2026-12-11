#!/usr/bin/env bash
# OpenJDK 21 in Zandex (plans/java.md step 1), on hippo with KVM: the JDK from
# tools/build-jdk.sh on a root disk (tools/jdk-port/run-suite.sh), then
#   java -version, the source launcher (Hello.java), the VM's checks
#   (Core.java: JIT, signals, threads, virtual threads, GC, files, crypto, a
#   child process) under G1, Serial and Parallel (not ZGC: it calls
#   memfd_create through syscall() and reserves terabytes), the network (Net.java:
#   loopback, NIO, DNS and HTTPS to real sites; NET=local skips the internet),
#   and javac + jar + java -jar on a small project.
# Passes only with "[threads] SCORE ... fail=0".
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
J=/usr/lib/jvm/java-21/bin
CORE="$J/java /java/Core.java"
exec bash "$ROOT/tools/jdk-port/run-suite.sh" \
  "$J/java -version" \
  "$J/java /java/Hello.java" \
  "$CORE" \
  "$J/java -XX:+UseSerialGC /java/Core.java" \
  "$J/java -XX:+UseParallelGC /java/Core.java" \
  "$J/java /java/Net.java ${NET:-}" \
  "$J/javac -d /tmp/cls /java/app/Main.java /java/app/Greeter.java" \
  "$J/jar --create --file /tmp/app.jar --main-class app.Main -C /tmp/cls ." \
  "$J/java -jar /tmp/app.jar"
