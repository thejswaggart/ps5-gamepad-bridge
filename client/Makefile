# ghostpad client payload — PS4 + PS5, one source tree
#
#   make            build both payloads
#   make ps5        build the PS5 payload only  -> gamepad-bridge-ps5.elf
#   make ps4        build the PS4 payload only  -> gamepad-bridge-ps4.elf
#   make clean      remove both payloads
#   make deploy           deploy the PS5 payload (nc-style)
#   make deploy-ps4      deploy the PS4 payload
#
# PS5_PAYLOAD_SDK / PS4_PAYLOAD_SDK default to the local SDKs; override
# with e.g. PS5_PAYLOAD_SDK=/other/path make ps5

PS5_HOST  ?= PS5
PS4_HOST  ?= ps4pro
PS5_PORT  ?= 9021
PS4_PORT  ?= 9090

PS5_PAYLOAD_SDK ?= /home/aipc/projects/ps5-payload-sdk
PS4_PAYLOAD_SDK ?= /home/aipc/projects/ps4-payload-sdk
export PS5_PAYLOAD_SDK PS4_PAYLOAD_SDK

.PHONY: all ps5 ps4 clean deploy deploy-ps4

all: ps5 ps4

ps5:
	$(MAKE) PLATFORM=ps5 gamepad-bridge-ps5.elf

ps4:
	$(MAKE) PLATFORM=ps4 gamepad-bridge-ps4.elf

clean:
	rm -f gamepad-bridge-ps5.elf gamepad-bridge-ps4.elf
	rm -f pbs/common/process/*.o pbs/platform/ps4/system/*.o pbs/platform/ps4/worker/*.o

deploy: ps5
	nc -w 8 $(PS5_HOST) $(PS5_PORT) < gamepad-bridge-ps5.elf

deploy-ps4: ps4
	nc -w 8 $(PS4_HOST) $(PS4_PORT) < gamepad-bridge-ps4.elf

# ── per-platform build (run via the ps5 / ps4 targets above) ──────────
# The platform is selected by the -D define: __PROSPERO__ (PS5) /
# __ORBIS__ (PS4); gc_main.c & hidpad.c switch on it via #ifdef.
ifeq ($(PLATFORM),ps5)
include $(PS5_PAYLOAD_SDK)/toolchain/prospero.mk
CFLAGS  += -D__PROSPERO__ -Wall -Wextra -g -O2 -fPIC -fno-stack-protector
LDFLAGS += -lScePad -lSceUserService -lSceSystemService -lpthread -ldl
else ifeq ($(PLATFORM),ps4)
include $(PS4_PAYLOAD_SDK)/toolchain/orbis.mk
CFLAGS  += -D__ORBIS__ -Wall -Wextra -g -O2 -fPIC -fno-stack-protector
LDFLAGS += -lScePad -lSceUserService -lSceSystemService -lpthread -ldl -lkernel_sys
# nexHEN PS4 backend: the virtual pad is injected into SceShellUI (libScePad + mbus bind + an in-host
# worker thread) instead of created via /dev/hid, because nexHEN runs each payload in its own bare
# process. Uses the pbs-payload process-injection sources vendored under client/pbs/ (pinned @2895d87).
PBS_CFLAGS := -DPBS_PS4 -DPBS_PS4_DYNAMIC_LAYOUT=1 -Ipbs -Wno-unused-parameter
PBS_OBJS := \
	pbs/common/process/inject.o \
	pbs/platform/ps4/system/control.o \
	pbs/platform/ps4/system/credentials.o \
	pbs/platform/ps4/system/layout.o \
	pbs/platform/ps4/system/layout_runtime.o \
	pbs/platform/ps4/worker/client.o \
	pbs/platform/ps4/worker/remote.o \
	pbs/platform/ps4/worker/boot.o
else
$(if $(PLATFORM),$(error PLATFORM must be ps5 or ps4))
endif

gamepad-bridge-ps5.elf: gc_main.c hidpad.c mbus_seat.c hello_out.c rumble_out.c gc_types.h padframe.h hidpad.h mbus_seat.h hello_out.h rumble_out.h
	$(CC) $(CFLAGS) -o $@ gc_main.c hidpad.c mbus_seat.c hello_out.c rumble_out.c $(LDFLAGS)

# Vendored pbs-payload objects, built with their own warning flags (GhostPad uses no -Werror, so the
# upstream style doesn't break the build; -Wno-unused-parameter just keeps the output quiet).
pbs/%.o: pbs/%.c
	$(CC) $(CFLAGS) $(PBS_CFLAGS) -c $< -o $@

gamepad-bridge-ps4.elf: gc_main.c hidpad.c hello_out.c rumble_out.c pad_nexhen.c $(PBS_OBJS) gc_types.h padframe.h hidpad.h hello_out.h rumble_out.h pad_nexhen.h
	$(CC) $(CFLAGS) $(PBS_CFLAGS) -o $@ gc_main.c hidpad.c hello_out.c rumble_out.c pad_nexhen.c $(PBS_OBJS) $(LDFLAGS)

