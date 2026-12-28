# altzin-coin - Makefile
#
# 用法：
#   make                         本机架构自动检测并构建
#   make ARCH=x64|x86|armv7|armv8|armv9|portable
#   make CC=arm-linux-gnueabihf-gcc ARCH=armv7     交叉编译
#   make test                    单元测试 + 集成测试（mock 服务器）
#   make check-cross             用交叉工具链 + qemu 测试各架构的 SHA-256 后端

CC ?= cc
ARCH ?= auto
BUILD_DIR ?= build
PREFIX ?= /usr/local
BINDIR ?= $(PREFIX)/bin

SRCS := src/main.c src/util.c src/config.c src/sha256.c src/json.c src/http.c \
        src/api.c src/miner.c src/cli.c
PER_ARCH_SRCS :=
CRYPTO_FLAGS :=
ARCH_CFLAGS :=

# ---- 架构选择（默认按 uname -m 自动检测） --------------------------------
ifeq ($(ARCH),auto)
  UNAME_M := $(shell uname -m)
  ifneq ($(filter $(UNAME_M),x86_64 amd64),)
    ARCH := x64
  else ifneq ($(filter i386 i486 i586 i686,$(UNAME_M)),)
    ARCH := x86
  else ifneq ($(filter aarch64 arm64,$(UNAME_M)),)
    ARCH := armv8
  else ifneq ($(filter armv7l armv7 armv8l,$(UNAME_M)),)
    ARCH := armv7
  else
    ARCH := portable
  endif
endif

ifeq ($(ARCH),x64)
  # Intel/AMD SHA 扩展（SHA-NI）：函数级 target 属性 + 运行时 CPUID 检测
  PER_ARCH_SRCS := src/sha256_x86.c
else ifeq ($(ARCH),x86)
  PER_ARCH_SRCS := src/sha256_x86.c
else ifeq ($(ARCH),armv7)
  # ARMv8 加密扩展的可选实现（部分 Cortex-A7/A15/A53 变体带此扩展）
  PER_ARCH_SRCS := src/sha256_arm_neon.c
  CRYPTO_FLAGS := -marm -mfpu=crypto-neon-fp-armv8
else ifeq ($(ARCH),armv8)
  # ARMv8-A：SHA-2 加密扩展
  PER_ARCH_SRCS := src/sha256_arm_neon.c
  CRYPTO_FLAGS := -march=armv8-a+crypto
else ifeq ($(ARCH),armv9)
  # ARMv9-A：SHA-2 扩展为标配，源码与 armv8 相同，按 v9 指令集编译
  PER_ARCH_SRCS := src/sha256_arm_neon.c
  CRYPTO_FLAGS := -march=armv9-a+crypto -DALTZIN_ARM_BACKEND_NAME=\"armv9-sha2\"
  ARCH_CFLAGS := -march=armv9-a+crypto -DALTZIN_ARM_BACKEND_NAME=\"armv9-sha2\"
else ifeq ($(ARCH),portable)
  # 仅可移植 C 实现（任意架构都能编译）
  ARCH_CFLAGS := -DALTZIN_NO_HW_BACKEND
else
  $(error 未知的 ARCH=$(ARCH)；可选：x64 x86 armv7 armv8 armv9 portable)
endif

WARN := -Wall -Wextra -Wshadow -Wpointer-arith -Wcast-qual -Wstrict-prototypes \
        -Wmissing-prototypes -Wformat=2 -Wno-format-nonliteral -Wundef
CFLAGS ?= -O3 -g
override CFLAGS += -std=c11 -D_GNU_SOURCE -Iinclude -fno-strict-aliasing $(WARN) $(ARCH_CFLAGS)
LDFLAGS ?=
LDLIBS := -lcurl -lpthread -lm

BIN := altzin-coin
OBJS := $(patsubst src/%.c,$(BUILD_DIR)/%.o,$(SRCS) $(PER_ARCH_SRCS))

all: $(BIN)

$(BIN): $(OBJS)
	$(CC) $(LDFLAGS) -o $@ $(OBJS) $(LDLIBS)
	@chmod 755 $@

$(BUILD_DIR):
	mkdir -p $(BUILD_DIR)

$(BUILD_DIR)/%.o: src/%.c | $(BUILD_DIR)
	$(CC) $(CFLAGS) -MMD -MP -c -o $@ $<

# ARM 加密后端单独编译，只有这个翻译单元启用加密扩展指令
$(BUILD_DIR)/sha256_arm_neon.o: src/sha256_arm_neon.c | $(BUILD_DIR)
	$(CC) $(CFLAGS) $(CRYPTO_FLAGS) -MMD -MP -c -o $@ $<

-include $(OBJS:.o=.d)

# ---- 测试 -----------------------------------------------------------------
TEST_CFLAGS := $(CFLAGS) $(CRYPTO_FLAGS)
TEST_LIBS := -lpthread -lm

tests/test_sha256: tests/test_sha256.c src/sha256.c src/util.c $(PER_ARCH_SRCS)
	$(CC) $(TEST_CFLAGS) -o $@ $^ $(TEST_LIBS)

tests/test_json: tests/test_json.c src/json.c src/util.c
	$(CC) $(CFLAGS) -o $@ $^ $(TEST_LIBS)

tests/test_util: tests/test_util.c src/util.c src/config.c
	$(CC) $(CFLAGS) -o $@ $^ $(TEST_LIBS)

test-unit: tests/test_sha256 tests/test_json tests/test_util
	./tests/test_sha256
	./tests/test_json
	./tests/test_util

test-integration: $(BIN)
	bash tests/integration.sh ./$(BIN)

test: test-unit test-integration

check-cross:
	bash tests/cross_test.sh

clean:
	rm -rf $(BUILD_DIR) $(BIN) tests/test_sha256 tests/test_json tests/test_util

install: $(BIN)
	install -d $(DESTDIR)$(BINDIR)
	install -m 755 $(BIN) $(DESTDIR)$(BINDIR)/$(BIN)

uninstall:
	rm -f $(DESTDIR)$(BINDIR)/$(BIN)

.PHONY: all test test-unit test-integration check-cross clean install uninstall
