#!/usr/bin/env python3
"""mock_server.py - offline mock of the altzin.com coin API.

Implements the same protocol as the real site (see src/api.c) with an
in-memory chain, so the client can be integration-tested without touching
the network.  Extra knobs to exercise the client's reliability code:

  --chaos          another "miner" advances the chain head periodically
  --flaky N        1 in N requests fails with HTTP 503 before processing
  --difficulty N   required leading zero hex digits (default 4, faster)

The chosen port (0 = ephemeral) is printed on the first stdout line.
"""
import argparse
import hashlib
import json
import random
import string
import sys
import threading
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from urllib.parse import parse_qs

GENESIS = "0000000693076ce09affc78c599cc4bea2188b5cf356597f5e5d12903e48bde1"
ALPHABET = string.ascii_letters + string.digits


class State:
    def __init__(self, difficulty, chaos_interval, flaky):
        self.lock = threading.Lock()
        self.accounts = {}   # credential -> {"username", "tokens": [hash...]}
        self.usernames = {}  # username -> credential
        self.head = GENESIS
        self.difficulty = difficulty
        self.chaos_interval = chaos_interval
        self.flaky = flaky
        self.rng = random.Random(1234)
        self.requests = 0
        self.accepted = 0
        self.flaked = 0

    def new_account(self):
        with self.lock:
            while True:
                user = "".join(self.rng.choice(ALPHABET) for _ in range(11))
                cred = "".join(self.rng.choice(ALPHABET) for _ in range(11))
                if user not in self.usernames and cred not in self.accounts:
                    break
            self.accounts[cred] = {"username": user, "tokens": []}
            self.usernames[user] = cred
            return user, cred

    def chaos_loop(self):
        while True:
            time.sleep(self.chaos_interval)
            with self.lock:
                self.head = "".join(self.rng.choice("0123456789abcdef") for _ in range(64))
                sys.stderr.write("[mock] chaos head -> %s\n" % self.head[:16])
                sys.stderr.flush()


def make_handler(state):
    class Handler(BaseHTTPRequestHandler):
        protocol_version = "HTTP/1.1"

        def log_message(self, fmt, *args):  # silence
            pass

        def _send(self, code, body, ctype="application/json; charset=utf-8"):
            data = body.encode("utf-8") if isinstance(body, str) else body
            self.send_response(code)
            self.send_header("Content-Type", ctype)
            self.send_header("Content-Length", str(len(data)))
            self.end_headers()
            self.wfile.write(data)

        def _json(self, obj, code=200):
            self._send(code, json.dumps(obj, ensure_ascii=False))

        def _html(self, text):
            self._send(200, text, "text/html; charset=UTF-8")

        def do_GET(self):
            self._html("<h1>代币系统</h1>")

        def do_POST(self):
            with state.lock:
                state.requests += 1
                n = state.requests
                if state.flaky and state.rng.randint(1, state.flaky) == 1:
                    state.flaked += 1
                    flaked = True
                else:
                    flaked = False
            if flaked:
                self._send(503, "服务暂时不可用", "text/plain; charset=utf-8")
                return

            length = int(self.headers.get("Content-Length") or 0)
            raw = self.rfile.read(length).decode("utf-8", "replace")
            form = parse_qs(raw, keep_blank_values=True)
            api = (form.get("api") or [""])[0]

            if api == "create_account":
                user, cred = state.new_account()
                self._html(
                    "账户已创建。<br>\r\n"
                    "                用户名：<strong>%s</strong><br>\r\n"
                    "                密码：<strong>%s</strong><br>\r\n"
                    "                请妥善保存，丢失将无法登录。<br>\r\n"
                    "                <a href=\"index.php?credential=%s\">使用此密码直接进入</a> |\r\n"
                    "                <a href=\"index.php\">返回</a>\n" % (user, cred, cred))
                return

            cred = (form.get("credential") or [""])[0]
            with state.lock:
                acct = state.accounts.get(cred)

            if not cred:
                self._json({"error": "请先登录"})
                return
            if acct is None:
                self._json({"error": "凭证无效"})
                return

            if api == "get_status":
                with state.lock:
                    self._json({"ok": True, "username": acct["username"],
                                "token_count": len(acct["tokens"]),
                                "latest_hash": state.head})
                return

            if api == "submit_token":
                inp = (form.get("input") or [""])[0]
                with state.lock:
                    prev = state.head
                    if not inp.startswith(prev):
                        self._json({"error": "输入必须以当前上一个代币哈希为前缀"})
                        return
                    digest = hashlib.sha256(inp.encode("utf-8")).hexdigest()
                    if not digest.startswith("0" * state.difficulty):
                        self._json({"error": "哈希未满足难度"})
                        return
                    state.head = digest
                    acct["tokens"].append(digest)
                    state.accepted += 1
                    self._json({"ok": True, "hash": digest, "count": len(acct["tokens"]),
                                "prev_hash": prev, "latest_hash": digest})
                return

            if api == "transfer":
                target = (form.get("target_username") or [""])[0]
                try:
                    count = int((form.get("count") or ["0"])[0])
                except ValueError:
                    self._json({"error": "数量无效"})
                    return
                if count <= 0:
                    self._json({"error": "转账数量必须大于 0"})
                    return
                if target == acct["username"]:
                    self._json({"error": "不能向自己转账"})
                    return
                with state.lock:
                    tcred = state.usernames.get(target)
                    tacct = state.accounts.get(tcred) if tcred else None
                    if tacct is None:
                        self._json({"error": "目标账户不存在"})
                        return
                    if count > len(acct["tokens"]):
                        self._json({"error": "代币数量不足"})
                        return
                    moved = acct["tokens"][:count]  # server picks the oldest tokens
                    acct["tokens"] = acct["tokens"][count:]
                    tacct["tokens"].extend(moved)
                    self._json({"ok": True, "moved": moved,
                                "from_count": len(acct["tokens"]),
                                "to_count": len(tacct["tokens"])})
                return

            self._json({"error": "未知 API"})

    return Handler


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--port", type=int, default=0)
    ap.add_argument("--difficulty", type=int, default=4)
    ap.add_argument("--chaos", type=float, default=0.0,
                    help="seconds between random chain head changes (0 = off)")
    ap.add_argument("--flaky", type=int, default=0,
                    help="1 in N requests gets HTTP 503 (0 = off)")
    args = ap.parse_args()

    state = State(args.difficulty, args.chaos, args.flaky)
    if args.chaos > 0:
        threading.Thread(target=state.chaos_loop, daemon=True).start()

    server = ThreadingHTTPServer(("127.0.0.1", args.port), make_handler(state))
    print(server.server_address[1], flush=True)
    sys.stderr.write("[mock] listening on 127.0.0.1:%d difficulty=%d chaos=%s flaky=%s\n" % (
        server.server_address[1], args.difficulty, args.chaos, args.flaky))
    sys.stderr.flush()
    try:
        server.serve_forever()
    except KeyboardInterrupt:
        pass


if __name__ == "__main__":
    main()
