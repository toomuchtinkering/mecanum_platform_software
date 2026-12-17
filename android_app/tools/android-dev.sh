#!/usr/bin/env bash
#
# Build and deploy the Android controller app to a wirelessly-connected device.
#
# Pairing uses the address and code shown on the tablet, so it also works when
# the development machine cannot see the tablet's mDNS announcements.
#
# Usage:  android_app/tools/android-dev.sh <command>
# Run without arguments for the command list.

set -euo pipefail

APP_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
PACKAGE="com.example.robotcontroller"
ACTIVITY=".MainActivity"
APK="$APP_DIR/RobotController/build/outputs/apk/debug/RobotController-debug.apk"

# Remembers the last connect target so `connect` can be re-run bare after the
# tablet drops off. Deliberately outside the repo -- it is per-machine state.
STATE_DIR="${XDG_CACHE_HOME:-$HOME/.cache}/motionctrl"
STATE_FILE="$STATE_DIR/adb-target"

die() { printf '\033[31merror:\033[0m %s\n' "$*" >&2; exit 1; }
info() { printf '\033[36m==>\033[0m %s\n' "$*"; }

# --- toolchain -------------------------------------------------------------

# Prefers the newest JDK in ~/.jdks over Android Studio's bundled JBR, which
# lags behind (Studio only updates it when Studio itself updates). Gradle 9.7.1
# runs on either, so the JBR remains a working fallback for a machine that has
# Studio but no standalone JDK.
find_java_home() {
    if [[ -n "${JAVA_HOME:-}" && -x "$JAVA_HOME/bin/java" ]]; then
        echo "$JAVA_HOME"; return
    fi
    local jdk
    jdk=$(ls -d "$HOME"/.jdks/jdk-* 2>/dev/null | sort -V | tail -1) || true
    if [[ -n "$jdk" ]]; then echo "$jdk"; return; fi
    if [[ -x "$HOME/android-studio/jbr/bin/java" ]]; then
        echo "$HOME/android-studio/jbr"; return
    fi
    die "no JDK found: install Android Studio or set JAVA_HOME"
}

find_sdk() {
    for d in "${ANDROID_HOME:-}" "${ANDROID_SDK_ROOT:-}" "$HOME/Android/Sdk"; do
        [[ -n "$d" && -d "$d/platform-tools" ]] && { echo "$d"; return; }
    done
    die "Android SDK not found (set ANDROID_HOME)"
}

SDK="$(find_sdk)"
ADB="$SDK/platform-tools/adb"

export JAVA_HOME; JAVA_HOME="$(find_java_home)"
export ANDROID_HOME="$SDK"

# --- device ----------------------------------------------------------------

# Prints the serial of the single connected device, or fails with a hint.
require_device() {
    local n
    n=$("$ADB" devices | grep -cw device || true)
    (( n > 0 )) || die "no device connected -- run: $0 connect"
}

cmd_pair() {
    local target="${1:-}" code="${2:-}"
    if [[ -z "$target" ]]; then
        echo "On the tablet: Developer options -> Wireless debugging"
        echo "               -> Pair device with pairing code"
        read -rp "Pairing IP:PORT : " target
        read -rp "6-digit code    : " code
    fi
    "$ADB" pair "$target" "$code"
    echo
    info "Now run '$0 connect' with the port from the MAIN Wireless debugging"
    info "screen -- it differs from the pairing port used above."
}

cmd_connect() {
    local target="${1:-}"
    if [[ -z "$target" && -f "$STATE_FILE" ]]; then
        target="$(cat "$STATE_FILE")"
        info "reusing last target $target"
    fi
    if [[ -z "$target" ]]; then
        read -rp "Wireless debugging IP:PORT : " target
    fi
    # adb reports failures on stdout with exit status 0, so inspect the text.
    local out
    out="$("$ADB" connect "$target")"
    echo "$out"
    [[ "$out" == *"connected to"* ]] || die "connect failed -- pair again ($0 pair)"
    mkdir -p "$STATE_DIR"
    echo "$target" > "$STATE_FILE"
}

cmd_status() {
    echo "JAVA_HOME    $JAVA_HOME"
    echo "ANDROID_HOME $ANDROID_HOME"
    echo "last target  $(cat "$STATE_FILE" 2>/dev/null || echo '(none)')"
    echo
    "$ADB" devices -l
}

# --- build / deploy --------------------------------------------------------

cmd_build() {
    info "assembleDebug (JDK $(basename "$JAVA_HOME"))"
    (cd "$APP_DIR" && ./gradlew assembleDebug)
    ls -lh "$APK"
}

cmd_test() {
    info "testDebugUnitTest (no device needed)"
    (cd "$APP_DIR" && ./gradlew testDebugUnitTest)
}

cmd_install() {
    require_device
    [[ -f "$APK" ]] || die "no APK -- run: $0 build"
    info "installing $(basename "$APK")"
    # A build from another machine carries a different debug signing key and
    # cannot be replaced in place; uninstall first when that is the case.
    if ! "$ADB" install -r "$APK" 2>&1 | tee /dev/stderr | grep -q '^Success'; then
        die "install failed -- if signatures do not match: $0 uninstall"
    fi
}

cmd_uninstall() {
    require_device
    "$ADB" uninstall "$PACKAGE"
}

cmd_launch() {
    require_device
    "$ADB" shell am start -n "$PACKAGE/$ACTIVITY" >/dev/null
    info "launched $PACKAGE"
}

cmd_deploy() { cmd_build; cmd_install; cmd_launch; }

cmd_logs() {
    require_device
    local pid
    pid="$("$ADB" shell pidof "$PACKAGE" | tr -d '\r')" || true
    [[ -n "$pid" ]] || die "$PACKAGE is not running -- run: $0 launch"
    info "logcat for pid $pid (Ctrl-C to stop)"
    "$ADB" logcat --pid="$pid"
}

usage() {
    cat <<'USAGE'
tools/android-dev.sh <command>   (run from android_app/)

  pair [IP:PORT CODE]  pair with the tablet (prompts if arguments omitted)
  connect [IP:PORT]    connect; reuses the last target when omitted
  status               show toolchain paths and attached devices

  build                ./gradlew assembleDebug
  test                 run JVM unit tests (no device needed)
  install              install the debug APK
  launch               start the app
  deploy               build + install + launch
  logs                 follow logcat for this app only
  uninstall            remove the app from the device

Typical session after toggling Wireless debugging on the tablet:
  tools/android-dev.sh pair      # ports and code change every toggle
  tools/android-dev.sh connect
  tools/android-dev.sh deploy
USAGE
}

case "${1:-}" in
    pair)      shift; cmd_pair "$@" ;;
    connect)   shift; cmd_connect "$@" ;;
    status)    cmd_status ;;
    build)     cmd_build ;;
    test)      cmd_test ;;
    install)   cmd_install ;;
    launch)    cmd_launch ;;
    deploy)    cmd_deploy ;;
    logs)      cmd_logs ;;
    uninstall) cmd_uninstall ;;
    ""|-h|--help|help) usage ;;
    *) die "unknown command: $1 (try --help)" ;;
esac
