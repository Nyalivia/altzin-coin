#!/usr/bin/env bash
# integration.sh - end-to-end tests of the CLI against tests/mock_server.py.
# Usage: bash tests/integration.sh [./altzin-coin]
set -u
cd "$(dirname "$0")/.."

BIN=${1:-./altzin-coin}
BIN=$(cd "$(dirname "$BIN")" && pwd)/$(basename "$BIN")
[ -x "$BIN" ] || { echo "找不到可执行文件 $BIN（先运行 make）" >&2; exit 1; }

TMP=$(mktemp -d)
PIDS=()
cleanup() {
    for p in "${PIDS[@]:-}"; do kill "$p" 2>/dev/null || true; done
    rm -rf "$TMP"
}
trap cleanup EXIT

fail() { echo "FAIL: $*" >&2; exit 1; }
pass() { echo "ok: $*"; }
json_field() { python3 -c 'import json,sys; print(json.load(sys.stdin)[sys.argv[1]])' "$1"; }

# start_server <difficulty> <chaos-interval> <flaky>  -> sets URL / SRV_PID
start_server() {
    local log="$TMP/mock-$RANDOM"
    python3 tests/mock_server.py --port 0 --difficulty "$1" --chaos "$2" --flaky "$3" \
        >"$log.out" 2>"$log.err" &
    SRV_PID=$!
    PIDS+=("$SRV_PID")
    for _ in $(seq 1 100); do
        [ -s "$log.out" ] && break
        kill -0 "$SRV_PID" 2>/dev/null || fail "mock server 提前退出: $(cat "$log.err")"
        sleep 0.1
    done
    local port
    port=$(head -1 "$log.out")
    [ -n "$port" ] || fail "mock server 没有报告端口"
    URL="http://127.0.0.1:$port/coin/index.php"
}

echo "== 1. 基础流程 (mock 难度 4)"
start_server 4 0 0
CFG_A="$TMP/a.conf"
CFG_B="$TMP/b.conf"
CFG_C="$TMP/c.conf"

OUT=$("$BIN" --config "$CFG_A" --url "$URL" --difficulty 4 --json create) || fail "create A"
echo "$OUT" | grep -q '"ok":true' || fail "create A 输出: $OUT"
USER_A=$(echo "$OUT" | json_field username)
CRED_A=$(echo "$OUT" | json_field credential)
[ -n "$USER_A" ] && [ -n "$CRED_A" ] || fail "用户名/凭证为空"
[ "$(stat -c %a "$CFG_A")" = "600" ] || fail "配置文件权限不是 600"
pass "create 账户 A ($USER_A)，配置权限 600"

"$BIN" --config "$CFG_A" --json status | grep -q '"token_count":0' || fail "status A"
pass "status 显示代币 0"

"$BIN" --config "$CFG_A" -w 2 --json mine -n 1 >"$TMP/mine.jsonl" || fail "mine 失败: $(cat "$TMP/mine.jsonl")"
grep -q '"event":"token"' "$TMP/mine.jsonl" || fail "mine 没有 token 事件"
grep -q '"event":"done"' "$TMP/mine.jsonl" || fail "mine 没有 done 事件"
"$BIN" --config "$CFG_A" --json status | grep -q '"token_count":1' || fail "挖矿后代币不是 1"
pass "挖矿 -w 2 -n 1 得到 1 个代币"

OUT_B=$("$BIN" --config "$CFG_B" --url "$URL" --difficulty 4 --json create) || fail "create B"
USER_B=$(echo "$OUT_B" | json_field username)

if "$BIN" --config "$CFG_A" --json transfer "$USER_B" 5 2>"$TMP/err.txt"; then fail "超额转账应当失败"; fi
grep -q "代币数量不足" "$TMP/err.txt" || fail "超额转账错误信息: $(cat "$TMP/err.txt")"
if "$BIN" --config "$CFG_A" transfer "$USER_A" 1 2>"$TMP/err.txt"; then fail "给自己转账应当失败"; fi
grep -q "不能向自己转账" "$TMP/err.txt" || fail "自己转账错误信息"
if "$BIN" --config "$CFG_A" transfer nobody_here 1 2>"$TMP/err.txt"; then fail "向不存在账户转账应当失败"; fi
grep -q "目标账户不存在" "$TMP/err.txt" || fail "不存在账户错误信息"
pass "转账错误分支（余额不足/自己/不存在）"

OUT_T=$("$BIN" --config "$CFG_A" --json transfer "$USER_B" 1) || fail "转账失败"
echo "$OUT_T" | grep -q '"moved":1' || fail "transfer 输出: $OUT_T"
"$BIN" --config "$CFG_B" --json status | grep -q '"token_count":1' || fail "B 没收到代币"
"$BIN" --config "$CFG_A" --json status | grep -q '"token_count":0' || fail "A 余额未扣减"
pass "转账 1 个代币成功，双方余额正确"

"$BIN" --config "$CFG_A" logout >/dev/null || fail "logout"
if "$BIN" --config "$CFG_A" status 2>"$TMP/err.txt"; then fail "logout 后 status 应失败"; fi
grep -q "尚未登录" "$TMP/err.txt" || fail "logout 提示: $(cat "$TMP/err.txt")"
if "$BIN" --config "$CFG_A" login wrongcred99 2>"$TMP/err.txt"; then fail "错误凭证应登录失败"; fi
grep -q "凭证无效" "$TMP/err.txt" || fail "错误凭证提示: $(cat "$TMP/err.txt")"
"$BIN" --config "$CFG_A" login "$CRED_A" >/dev/null || fail "login"
"$BIN" --config "$CFG_A" --json status | grep -q "\"username\":\"$USER_A\"" || fail "login 后 status"
pass "logout / 错误凭证 / login"

echo "== 2. 交互模式"
printf 'status\nconfig\nbogus\nquit\n' | "$BIN" --config "$CFG_A" >"$TMP/repl.out" 2>&1 || fail "repl 退出码非 0"
grep -q "用户：$USER_A" "$TMP/repl.out" || fail "repl status 输出: $(cat "$TMP/repl.out")"
grep -q "未知命令" "$TMP/repl.out" || fail "repl 未知命令提示"
grep -q "SHA-256 后端" "$TMP/repl.out" || fail "repl config 输出"
pass "交互模式基本命令（status/config/未知命令/quit）"

{ echo "mine 2 -n 1"; sleep 2; echo "status"; echo "quit"; } | \
    "$BIN" --config "$CFG_B" --json >"$TMP/repl2.out" 2>&1 || fail "repl 后台挖矿退出码非 0"
grep -q '"event":"token"' "$TMP/repl2.out" || fail "后台挖矿没有产出代币: $(cat "$TMP/repl2.out")"
grep -q "已开始后台挖矿" "$TMP/repl2.out" || fail "后台挖矿开始提示"
pass "交互模式后台挖矿（mine 2 -n 1）"

printf 'create\nmine start 2\nmine status\nmine stop\nquit\n' | \
    "$BIN" --config "$CFG_C" --url "$URL" --difficulty 4 >"$TMP/repl3.out" 2>&1 || fail "repl3 退出码非 0"
grep -q "账户已创建" "$TMP/repl3.out" || fail "repl create 输出: $(cat "$TMP/repl3.out")"
grep -q "挖矿状态：" "$TMP/repl3.out" || fail "repl mine status 输出"
grep -q "挖矿已结束" "$TMP/repl3.out" || fail "repl mine stop 输出"
pass "交互模式 create / mine start / mine status / mine stop"

echo "== 3. 混乱网络：链头每 0.5 秒变化 + 25% 请求返回 503"
start_server 4 0.5 4
CFG_D="$TMP/d.conf"
OUT_D=$(timeout 60 "$BIN" --config "$CFG_D" --url "$URL" --difficulty 4 --json create) || fail "chaos create"
USER_D=$(echo "$OUT_D" | json_field username)
timeout 180 "$BIN" --config "$CFG_D" --json mine -w 4 -n 1 >"$TMP/mine-chaos.jsonl" 2>"$TMP/mine-chaos.err" \
    || fail "chaos mine 失败: $(cat "$TMP/mine-chaos.err")"
grep -q '"event":"token"' "$TMP/mine-chaos.jsonl" || fail "chaos mine 没有产出代币"
grep -q '"event":"done"' "$TMP/mine-chaos.jsonl" || fail "chaos mine 没有 done"
"$BIN" --config "$CFG_D" --json status | grep -q '"token_count":1' || fail "chaos 挖矿后代币数不对"
pass "链头频繁变化 + 503 重试下仍成功挖到代币 ($USER_D)"

echo "== 4. 命令行杂项"
"$BIN" --version | grep -q "altzin-coin 1.0.0" || fail "--version"
"$BIN" --help | grep -q "用法" || fail "--help"
"$BIN" --bogus-flag >/dev/null 2>&1
[ $? -eq 2 ] || fail "未知选项退出码应为 2"
"$BIN" nosuchcmd >/dev/null 2>&1
[ $? -eq 2 ] || fail "未知命令退出码应为 2"
"$BIN" --config "$CFG_A" transfer "$USER_B" notanumber >/dev/null 2>&1
[ $? -eq 2 ] || fail "无效数量退出码应为 2"
pass "帮助/版本/参数校验退出码"

echo "全部集成测试通过"
