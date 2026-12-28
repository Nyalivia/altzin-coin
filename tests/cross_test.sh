#!/usr/bin/env bash
# cross_test.sh - compile and run the SHA-256 unit test for every available
# architecture toolchain: native, x86, x64, ARMv7 (and ARMv8 via cross gcc).
# x86/x64/ARMv7 binaries run under qemu-user when they cannot run natively.
set -u
cd "$(dirname "$0")/.."

OUT=build/cross
mkdir -p "$OUT"
FAIL=0
declare -a SUMMARY

have() { command -v "$1" >/dev/null 2>&1; }

# run_arch <label> <cc> <arch> <qemu> <sysroot>
run_arch() {
    local label=$1 cc=$2 arch=$3 qemu=$4 sysroot=$5
    if ! have "$cc"; then
        echo "[skip] $label: 未找到 $cc"
        SUMMARY+=("$label: skip (no compiler)")
        return
    fi
    local bin="$OUT/test_sha256-$label"
    local srcs="tests/test_sha256.c src/sha256.c src/util.c"
    local extra=()
    case "$arch" in
        x86|x64) srcs="$srcs src/sha256_x86.c" ;;
        armv7) srcs="$srcs src/sha256_arm_neon.c"; extra=(-marm -mfpu=crypto-neon-fp-armv8) ;;
        armv8) srcs="$srcs src/sha256_arm_neon.c"; extra=(-march=armv8-a+crypto) ;;
        armv9) srcs="$srcs src/sha256_arm_neon.c"
               extra=(-march=armv9-a+crypto -DALTZIN_ARM_BACKEND_NAME=\"armv9-sha2\") ;;
    esac
    if ! "$cc" -O2 -std=c11 -D_GNU_SOURCE -Iinclude -Wall -Wextra "${extra[@]}" \
            -o "$bin" $srcs -lpthread -lm; then
        echo "[FAIL] $label: 编译失败"
        SUMMARY+=("$label: FAIL (compile)")
        FAIL=1
        return
    fi

    local runner=()
    if [ -n "$qemu" ]; then
        if "$bin" --quiet >/dev/null 2>&1; then
            runner=()                         # runs natively (x86 on x64 host etc.)
        elif have "$qemu"; then
            runner=("$qemu" -cpu max -L "$sysroot")
        else
            echo "[skip] $label: 编译成功，但没有 $qemu 无法运行"
            SUMMARY+=("$label: compile-only")
            return
        fi
    fi

    local out
    if out=$("${runner[@]}" "$bin" --quiet 2>&1); then
        local backend
        backend=$(printf '%s\n' "$out" | sed -n 's/^backend=//p' | head -1)
        echo "[ok]   $label: $backend"
        SUMMARY+=("$label: ok ($backend)")
    else
        echo "[FAIL] $label: 运行失败"
        printf '%s\n' "$out" | sed 's/^/       /' >&2
        SUMMARY+=("$label: FAIL (run)")
        FAIL=1
    fi
}

echo "== 本机架构 =="
UNAME_M=$(uname -m)
case "$UNAME_M" in
    aarch64|arm64) run_arch "native($UNAME_M)" "cc" armv8 "" "" ;;
    x86_64)        run_arch "native($UNAME_M)" "cc" x64 "" "" ;;
    i?86)          run_arch "native($UNAME_M)" "cc" x86 "" "" ;;
    armv7*|armv8l) run_arch "native($UNAME_M)" "cc" armv7 "" "" ;;
    *)             echo "未知本机架构 $UNAME_M，跳过 native";;
esac

echo "== 交叉架构 =="
run_arch x86   i686-linux-gnu-gcc      x86   qemu-i386      /usr/i686-linux-gnu
run_arch x64   x86_64-linux-gnu-gcc    x64   qemu-x86_64    /usr/x86_64-linux-gnu
run_arch armv7 arm-linux-gnueabihf-gcc armv7 qemu-arm       /usr/arm-linux-gnueabihf
run_arch armv8 aarch64-linux-gnu-gcc   armv8 qemu-aarch64   /usr/aarch64-linux-gnu
run_arch armv9 aarch64-linux-gnu-gcc   armv9 qemu-aarch64   /usr/aarch64-linux-gnu

echo
echo "== 汇总 =="
for line in "${SUMMARY[@]}"; do echo "  $line"; done
exit $FAIL
