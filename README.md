# altzin-coin

[altzin.com 代币系统](https://www.altzin.com/coin/index.php) 的 **C 语言命令行客户端**：
创建账户、查看状态、多线程挖矿（PoW）、转账，支持一次性命令和交互式命令行两种用法。

- 纯 C11 + POSIX，依赖只有 `libcurl`（HTTPS）与 `pthread`
- 一份代码同时支持 **x86 / x64 / ARMv7 / ARMv8 / ARMv9**：按 CPU 自动选用 SHA-256 硬件加速指令，没有加速指令的机器自动回退到可移植 C 实现
- 挖矿用 midstate 预计算 + 单块压缩，8 线程在本机 ARMv8 上约 **36 MHash/s**，几秒就能挖到 1 个代币
- 网络层带超时、连接复用、指数退避重试；链头被别人推进时自动切换重挖；提交前本地复验
- 凭证保存在权限 600 的配置文件里，原子写入

> **免责声明**
> 本项目是非官方的第三方客户端，与 altzin.com 及其运营者无任何关联，也未获其授权或认可。
> 仅供学习、研究和个人使用：请遵守目标网站的使用规则，合理控制并发与请求频率，不要滥用或给服务器造成负担。
> 使用本软件产生的一切后果（包括账户/代币损失、被服务方限制等）由使用者自行承担。
> 本项目不包含目标网站的任何代码、图片或文案素材；如权利人有异议，请联系删除或调整。

```
altzin> status
用户：DemoUser456
代币：1
链头：00000073d25a479c31766550961a1fdbc610f720f2939dc6cb629bb834f3519d

altzin> mine 8 -n 1
已开始后台挖矿（线程 8，难度 6 个前导 0）。mine status 查看进度，mine stop 停止。
✔ 挖到代币 #2  hash=000000e2253239dbdb3e516ac89e6be3532fbf399979378ebf9995d85179cc84  (尝试 12858835 次, 用时 0.5s)
```

## 功能特性

| 功能 | 一次性命令 | 交互模式 |
| --- | --- | --- |
| 创建账户 | `altzin-coin create` | `create` |
| 登录（保存/验证凭证） | `altzin-coin login <凭证>` | `login <凭证>` |
| 退出登录（清除本地凭证） | `altzin-coin logout` | `logout` |
| 查看状态 | `altzin-coin status` | `status` |
| 挖矿 | `altzin-coin mine -w 8 -n 1` | `mine 8 -n 1`（后台运行）/ `mine status` / `mine stop` |
| 转账 | `altzin-coin transfer <用户名> <数量>` | `transfer <用户名> <数量>` |
| 交互命令行 | — | 不带参数直接运行 `altzin-coin` |

脚本可用 `--json` 得到机器可读输出（见下文）。

## 支持的平台与架构

同一个二进制在**同一架构家族内按 CPU 能力在运行时自动选择后端**，
没有对应硬件指令的 CPU 会回退到可移植 C 实现，不会出现“非法指令”崩溃。

| 架构 | 加速后端 | 编译器开关 / 选项 | 运行时检测 |
| --- | --- | --- | --- |
| **x64**（x86_64） | Intel/AMD SHA 扩展（SHA-NI） | `ARCH=x64`（自动检测） | `CPUID`：SSE2 + SSSE3 + SSE4.1 + SHA |
| **x86**（32 位 i386 及以上） | Intel/AMD SHA 扩展（SHA-NI） | `ARCH=x86` | 同上 |
| **ARMv7**（32 位 ARM，硬浮点） | ARMv8 加密扩展（SHA-2，部分 Cortex-A7/A15/A53 变体可选带） | `ARCH=armv7`，该文件用 `-mfpu=crypto-neon-fp-armv8` 编译 | `getauxval`：`HWCAP_NEON` + `HWCAP2_SHA2` |
| **ARMv8-A**（AArch64） | ARMv8 加密扩展（SHA-2，标配） | `ARCH=armv8`（`uname -m` 为 aarch64 时自动选择） | `getauxval`：`HWCAP_SHA2` |
| **ARMv9-A**（AArch64） | 同上，按 v9 指令集编译 | `ARCH=armv9`（`-march=armv9-a+crypto`） | 同上（v9 必带） |
| 其他架构（RISC-V 等） | 可移植 C（无硬件加速） | `ARCH=portable`（任意架构均可编译） | — |

实现要点：

- `src/sha256.c` 可移植实现 + 运行时后端分发；
- `src/sha256_arm_neon.c` 一份源码同时服务 AArch64（ARMv8/ARMv9）和 ARMv7 的加密扩展；
  单独编译，只有该翻译单元启用加密指令；
- `src/sha256_x86.c` 用函数级 `__attribute__((target("sse2,ssse3,sse4.1,sha")))`
  编译 SHA-NI 代码，基线指令集不变，CPU 不支持时根本不会调用；
- 可通过环境变量 `ALTZIN_SHA256_BACKEND=portable` 强制使用可移植实现（调试/对比用）。

## 构建

依赖：

- C11 编译器（GCC 9+ / Clang 10+；ARMv9 需要 GCC 12+）、`make`、`pthread`
- `libcurl` 开发包：Debian/Ubuntu 上 `sudo apt-get install libcurl4-openssl-dev`

```bash
make                 # 自动检测本机架构并构建 ./altzin-coin
make test            # 单元测试 + 集成测试（内置 mock 服务器，不访问外网）
make check-cross     # 有交叉工具链和 qemu-user 时：编译并运行各架构 SHA-256 测试
make clean
sudo make install    # 安装到 /usr/local/bin（可用 PREFIX= 修改）
```

交叉编译示例：

```bash
make CC=arm-linux-gnueabihf-gcc ARCH=armv7            # ARMv7
make CC=aarch64-linux-gnu-gcc   ARCH=armv8            # ARMv8
make CC=aarch64-linux-gnu-gcc   ARCH=armv9            # ARMv9
make CC=i686-linux-gnu-gcc      ARCH=x86              # 32 位 x86
make CC=x86_64-linux-gnu-gcc    ARCH=x64              # x64
make ARCH=portable                                    # 纯可移植 C
```

> 交叉编译完整程序需要目标架构的 libcurl；只想编译/运行与架构相关的挖矿核心，
> 可以直接用 `tests/test_sha256.c`（只依赖 libc，见 `tests/cross_test.sh`）。
> 本机验证：x86、x64、ARMv7、ARMv8、ARMv9 的测试均在 qemu-user 下通过，
> 并分别落到 `sha-ni`、`armv7-sha2`、`armv8-sha2`、`armv9-sha2` 后端。

### 预编译发行版（GitHub Releases）

在 Actions 页面手动运行 `Release` 工作流（或 `gh workflow run Release -f tag=v1.0.0`）后，GitHub Actions 会用 5 个矩阵 job
交叉编译出全部架构的二进制并发布到仓库的 **Releases** 页面（工作流只在手动触发时运行，推送分支/标签不会自动构建）：

| 资产 | 架构 | 构建方式 |
| --- | --- | --- |
| `altzin-coin-<ver>-x64-linux.tar.gz` | x86_64 | 原生 gcc + libcurl |
| `altzin-coin-<ver>-x86-linux.tar.gz` | x86 (i386) | `gcc-i686-linux-gnu` + `libcurl4-openssl-dev:i386` |
| `altzin-coin-<ver>-armv7-linux-gnueabihf.tar.gz` | ARMv7 硬浮点 | qemu 模拟的 `ubuntu:24.04` arm/v7 容器内原生编译 |
| `altzin-coin-<ver>-armv8-linux-aarch64.tar.gz` | ARMv8-A | qemu 模拟的 `ubuntu:24.04` arm64 容器内原生编译 |
| `altzin-coin-<ver>-armv9-linux-aarch64.tar.gz` | ARMv9-A | 同上，`ARCH=armv9`（`-march=armv9-a+crypto`） |
| `SHA256SUMS.txt` | — | 以上压缩包的 SHA-256 校验和 |

每个压缩包里是 `altzin-coin` 可执行文件 + `README.md` + `LICENSE`；每个矩阵 job 构建后都会对产物
跑 `--version`/`--help` 冒烟测试（x86 用 qemu-i386，ARM 三个架构在容器里直接执行）。二进制动态链接系统的 `libcurl`
（Debian/Ubuntu：`sudo apt-get install libcurl4`），运行时自动选择当前 CPU 的 SHA-256 后端。

发版方法（先确保 `include/coin.h` 的 `ALTZIN_VERSION` 与标签一致，工作流会校验）：

```bash
# 仅在 Actions 页面手动触发：Actions → Release → Run workflow，或：
gh workflow run Release -f tag=v1.0.0
```

## 使用

### 一次性命令

```bash
# 创建账户（凭证自动保存到 ~/.config/altzin-coin/config，权限 600）
altzin-coin create

# 查看状态
altzin-coin status
# 用户：DemoUser456
# 代币：1
# 链头：00000073d25a479c31766550961a1fdbc610f720f2939dc6cb629bb834f3519d

# 挖矿：8 线程，挖到 1 个就停（-t 30 表示最多跑 30 秒）
altzin-coin mine -w 8 -n 1

# 转账
altzin-coin transfer DemoUser789 1

# 用已有凭证登录（换机器时）
altzin-coin login DEMOcred123

# 清除本机保存的凭证
altzin-coin logout
```

挖矿时的前台输出（TTY 下为实时刷新的一行）：

```
挖矿中 | 36.5 MH/s | 线程 8 | 已尝试 32548991 | 本轮 0.9s | 本次代币 0
✔ 挖到代币 #1  hash=00000073d25a...  (尝试 32548991 次, 用时 0.9s)
挖矿结束：本次挖到 1 个代币，共尝试 32548991 次，用时 1.8 秒
```

### 交互模式

直接运行 `altzin-coin`（或 `altzin-coin repl`）进入交互命令行，会显示提示符 `altzin> `：

```
$ altzin-coin
altzin-coin 1.0.0 交互模式（输入 help 查看命令，quit 退出）
altzin(未登录)> create
账户已创建，凭证已保存到 /root/.config/altzin-coin/config（权限 600）
...
altzin> mine 8
已开始后台挖矿（线程 8，难度 6 个前导 0）。mine status 查看进度，mine stop 停止。
altzin> mine status
挖矿状态：运行中  后端：armv8-sha2  线程：8  难度：6
当前链头：00000073d25a479c31766550961a1fdbc610f720f2939dc6cb629bb834f3519d
本次已挖：1 个代币  已尝试：12858835 次  已用时：0.5 秒  速率：25.1 MH/s
altzin> mine stop
[mine] 挖矿已结束：本次挖到 1 个代币，尝试 12858835 次，用时 1.0 秒
altzin> quit
```

交互命令：

| 命令 | 说明 |
| --- | --- |
| `create` | 创建新账户并保存凭证 |
| `login <凭证>` | 保存并验证凭证 |
| `logout` | 清除本地凭证 |
| `status` | 查看账户状态 |
| `mine [线程数] [-w N] [-n 个数] [-t 秒]` | **后台**开始挖矿；`mine start 8` 等价 |
| `mine status` | 查看后台挖矿进度（速率、尝试次数、当前链头） |
| `mine stop` | 停止挖矿并显示本次统计 |
| `transfer <用户名> <数量>` | 转账（别名 `send`） |
| `config` | 显示配置与当前 SHA-256 后端 |
| `help` / `quit`、`exit` | 帮助 / 退出 |

后台挖矿时仍可输入 `status`、`transfer` 等命令；`Ctrl-C` 停止挖矿，再按一次（或输入 `quit`）退出。

### 全局选项

```
用法：altzin-coin [全局选项] [命令 [参数...]]

  -c, --credential <凭证>    本次使用指定凭证（不写入配置）
  -u, --url <地址>           API 地址（默认 https://www.altzin.com/coin/index.php）
  -w, --workers <N>          挖矿线程数（默认：CPU 核数）
  -n, --tokens <K>           挖矿：挖到 K 个代币后停止
  -t, --time <秒>            挖矿：运行指定秒数后停止
  -C, --config <路径>        配置文件路径（默认 ~/.config/altzin-coin/config）
      --difficulty <N>       PoW 需要的前导 0 个数（默认 6，与服务端规则一致）
      --retries <N>          网络临时失败的重试次数（默认 4）
      --json                 以 JSON 输出结果（便于脚本处理）
  -q, --quiet                安静模式（不显示进度）
  -v, --verbose              输出诊断信息（含重试日志）
  -V, --version / -h, --help
```

选项可以写在子命令前后（GNU `getopt_long` 重排）：`altzin-coin mine -w 8 -n 1` 与
`altzin-coin -w 8 -n 1 mine` 等价。

### 配置文件与环境变量

默认配置文件：`$ALTZIN_COIN_CONFIG`，否则 `$XDG_CONFIG_HOME/altzin-coin/config`，
否则 `~/.config/altzin-coin/config`。格式为简单的 `key=value`（含登录凭证，权限 600）：

```ini
url=https://www.altzin.com/coin/index.php
credential=DEMOcred123
username=DemoUser123
workers=0        # 0 = 自动（CPU 核数）
difficulty=6
retries=4
```

环境变量：`ALTZIN_COIN_CONFIG`、`ALTZIN_COIN_CREDENTIAL`、`ALTZIN_COIN_URL`、
`ALTZIN_SHA256_BACKEND=portable`。优先级：命令行参数 > 环境变量 > 配置文件 > 默认值。

### JSON 输出（脚本集成）

| 命令 | 输出 |
| --- | --- |
| `create --json` | `{"ok":true,"username":"…","credential":"…","config":"…"}` |
| `login --json` | `{"ok":true,"username":"…","token_count":0}` |
| `status --json` | `{"ok":true,"username":"…","token_count":1,"latest_hash":"…"}` |
| `transfer --json` | `{"ok":true,"target":"…","moved":1,"from_count":0,"to_count":1}` |
| `mine --json` | 逐行事件：`{"event":"token","hash":"…","input":"…","token_count":1,"tries":…,"seconds":…}`，结束时 `{"event":"done","ok":true,"tokens_mined":1,"tries":…,"seconds":…,"restarts":0,"submit_failures":0}` |

失败时退出码非 0，错误信息（包括服务器原话，如 `代币数量不足`）写到 stderr。

## 工作原理

### 服务端协议

站点自身的前端就是一个表单 + 一段 JavaScript，客户端直接复刻它的请求：
向 `index.php` POST `application/x-www-form-urlencoded`，字段 `api` 选择操作：

| api | 参数 | 响应 |
| --- | --- | --- |
| `create_account` | — | HTML，含 `用户名：<strong>…</strong>` / `密码：<strong>…</strong>` |
| `get_status` | `credential`, `ajax=1` | `{"ok":true,"username":…,"token_count":…,"latest_hash":…}` |
| `submit_token` | `credential`, `ajax=1`, `input` | `{"ok":true,"hash":…,"count":…,"latest_hash":…}` |
| `transfer` | `credential`, `ajax=1`, `target_username`, `count` | `{"ok":true,"moved":[…],"from_count":…,"to_count":…}` |
| 任意 | 出错 | `{"error":"…"}` |

凭证（`credential`）随每个请求附带，不依赖 Cookie。转账时服务器选取最老的代币，不保留转账记录。

### 挖矿算法

规则：以当前「全局链头哈希」（64 个十六进制字符）为前缀，追加任意内容，使
`SHA256(前缀 + 内容)` 的十六进制结果以 **6 个 0** 开头。

本客户端的做法（`src/sha256.c`、`src/miner.c`）：

1. 前缀正好 64 字节 = 一个 SHA-256 块，把它压成 **midstate**（每轮只算一次）；
2. 追加固定 20 位十进制 nonce：`前缀(64B) + nonce(20B)` 共 84 字节，补齐后仍在**一个块**内，
   每个 nonce 只做一次压缩函数调用，直接把状态字与目标比较（`h0 < 256` 即 6 个前导 0）；
3. 默认开 `CPU 核数` 个线程，用原子计数器按 4096 个 nonce 一块分配区间（随机起点，避免与其他客户端撞车）；
4. 主线程每秒 `get_status` 同步链头：别人推进了链就取消本轮、换新链头重挖；
5. 找到候选后先用**可移植实现**独立复验（防硬件后端 bug），再 `submit_token`；
   提交被拒（链头刚变）就同步链头继续。

### 性能

单线程挖矿吞吐（`./tests/test_sha256 --bench`，本工作区 8 核 ARMv8 实测）：

| 实现 | 单线程 |
| --- | --- |
| 可移植 C（`portable`） | 1.62 MHash/s |
| ARMv8 加密指令（`armv8-sha2`） | 15.29 MHash/s（**9.4×**） |
| 8 线程端到端（对着真实服务器） | 32.5M 次尝试 / 0.89s ≈ **36.5 MHash/s** |

浏览器 JS 版每算一个哈希要走 `crypto.subtle` 的 Promise，本实现用硬件指令直接跑满全部核心，
实际挖一个币通常不到 2 秒（难度 6 的期望值是 2²⁴ ≈ 1678 万次尝试）。

## 可靠性设计

- **网络**：连接超时 10s、总超时 30s、低速中止 15s；HTTP 2xx 之外只对 429/5xx/传输错误重试（默认 4 次，
  指数退避 300ms 起 + 随机抖动）；线程内复用 libcurl 句柄和 keep-alive 连接；
- **协议**：所有响应必须通过完整 JSON 解析和字段校验（哈希必须是 64 位十六进制、`ok:true`），
  否则视为错误；`error` 字段原样上报；
- **挖矿**：每轮先同步链头；每秒轮询检测链头变化；提交前本地复验；提交失败/状态失败有上限次数，
  不会无限空转；连续失败 5 次以上（外层）才放弃并报错；
- **并发**：工作线程只做计算、不碰网络，信号被屏蔽在挖矿主线程处理；网络句柄按线程隔离（`pthread_key`）；
  状态快照用互斥锁保护；
- **信号**：`Ctrl-C`/`SIGTERM` 优雅停止挖矿并打印统计（一次性 `mine` 退出码 130）；交互模式下
  第一次 `Ctrl-C` 停挖矿、不退出程序；
- **凭证**：`write_file_atomic`（同目录临时文件 + `fchmod 600` + `fsync` + `rename`），
  不会留下半截配置；配置文件权限强制 600；
- **输入校验**：用户名/凭证只接受可打印非空白 ASCII 且限长，数量、线程数、难度都有范围检查；
- **内存安全**：越界检查的字符串复制、固定长度哈希校验、JSON 嵌套深度上限；
  单元测试与集成测试覆盖正常与异常路径。

## 测试

```bash
make test             # 单元测试（SHA-256 / JSON / 工具与配置）+ 集成测试
make check-cross      # 各架构编译并在 qemu-user 下运行 SHA-256 单元测试
```

- `tests/test_sha256.c`：NIST 向量、流式更新、midstate/单块等价性、前导 0 判定、
  硬件后端与可移植实现的逐块比对（含已知命中）；`--bench` 可测速。不依赖 libcurl/OpenSSL，可交叉编译。
- `tests/test_json.c`：真实响应样例、转义/代理对、畸形输入、嵌套炸弹。
- `tests/test_util.c`：URL 编码、严格数字解析、用户名/凭证校验、固定宽度 nonce、
  参数切分、原子写文件与权限、配置读写。
- `tests/mock_server.py` + `tests/integration.sh`：用 Python 起一个协议一致的 mock 服务器
  （内存链、可调难度），覆盖创建账户、状态、挖矿、转账成功/失败分支、登录/退出、交互模式、
  后台挖矿、以及「链头每 0.5 秒被随机推进 + 25% 请求返回 503」的混乱网络场景。
- `tests/cross_test.sh`：本机 + x86 + x64 + ARMv7 + ARMv8 + ARMv9 的 SHA-256 测试（qemu-user）。

当前状态：`make test` 全部通过；`make check-cross` 全部架构通过
（native aarch64=armv8-sha2、x86=sha-ni、x64=sha-ni、armv7=armv7-sha2、armv8=armv8-sha2、armv9=armv9-sha2）。

## 目录结构

```
altzin-coin/
├── Makefile                  多架构构建 / 测试 / 安装
├── include/                  公共头文件
│   ├── coin.h                常量、配置结构、全局选项
│   ├── sha256.h              SHA-256 与挖矿原语、后端接口
│   ├── json.h / http.h / api.h / miner.h / cli.h / util.h
├── src/
│   ├── main.c                参数解析、一次性命令分发
│   ├── cli.c                 app_* 动作与交互模式（REPL）
│   ├── miner.c               多线程挖矿循环、链头同步、统计
│   ├── api.c                 协议封装（create/get_status/submit_token/transfer）
│   ├── http.c                libcurl 封装：重试、超时、线程内连接复用
│   ├── json.c                严格的迷你 JSON 解析器
│   ├── sha256.c              可移植 SHA-256 + midstate + 后端分发
│   ├── sha256_arm_neon.c     ARMv8/ARMv9（AArch64）与 ARMv7 加密扩展后端
│   ├── sha256_x86.c          x86/x64 SHA-NI 后端（CPUID 运行时检测）
│   ├── config.c              配置文件与凭证存储
│   └── util.c                POSIX 工具函数
├── tests/                    单元测试、mock 服务器、集成与跨架构测试
└── .github/workflows/
    ├── ci.yml                GitHub Actions：本机构建测试 + 交叉架构测试
    └── release.yml           GitHub Actions：五架构交叉构建并发布 GitHub Release
```

## 安全提示

- 凭证 = 账户的唯一密码，本地以明文存于权限 600 的配置文件；请不要分享该文件或截图。
  服务器没有找回机制，丢了凭证就找不回账户。
- 重要账户建议用 `-c/--credential` 或环境变量临时传入，而不是落盘。
- 客户端只访问 `--url` 指定的 HTTPS 地址，默认校验证书；不会发送凭证到其他主机。
- 请合理使用：默认挖矿线程数 = CPU 核数，请勿在公共或多用户环境中滥用造成对方服务器压力。

## 致谢与来源

- SHA-NI 后端（`src/sha256_x86.c`）的轮函数序列改写自 Jeffrey Walton 的
  [SHA-Intrinsics](https://github.com/noloader/SHA-Intrinsics)（公有领域，源自 Intel/miTLS 的示例代码）。
- ARM 加密扩展后端（`src/sha256_arm_neon.c`）按 ARM 官方 intrinsic 文档
  （`vsha256hq_u32`、`vsha256h2q_u32`、`vsha256su0q_u32`、`vsha256su1q_u32`）给出的消息调度顺序编写。
- 其余代码（协议客户端、挖矿循环、JSON 解析、HTTP 封装、CLI、测试）均为本项目原创。
- 本项目是 altzin.com 网页工具的第三方客户端，与 altzin.com 无隶属关系。

## 许可

[MIT](LICENSE) © 2026 Nyalivia

可自由使用、修改、分发与商用，只需保留版权声明与许可声明；软件按“原样”提供，不附带任何担保。
欢迎提交 Issue / Pull Request，贡献的代码默认以 MIT 协议合入。
