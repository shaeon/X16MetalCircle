#
# Makefile - X16MetalCircle (bare-metal Commander X16 emulator for Raspberry Pi 3, 4 and 5, AArch64)
#
# Use ./build.sh (it fetches circle-stdlib and builds Circle first), or:
#   make CIRCLESTDLIB=/path/to/configured/circle-stdlib
#
CIRCLESTDLIB ?= ../circle-stdlib
include $(CIRCLESTDLIB)/Config.mk

SRC_OBJS = src/main.o src/kernel.o src/display.o src/fbmem.o src/pi5sound.o src/input.o src/logitech.o src/menu.o src/settings.o src/configtxt.o src/exclusions.o \
           src/audio_out.o src/platform_circle.o src/machine.o src/render_core.o \
           src/imgcache.o src/fileio.o src/ieee_prg.o src/roms.o \
           src/idle.o src/governor.o src/framesync.o src/hdmi_aspect.o src/cardguard.o src/uart16550.o src/midicard.o src/serialcard.o src/net/modem.o src/midiio.o src/hosttime.o src/summertime.o \
           src/net/network.o src/net/webserver.o src/net/webtext.o src/net/filecopy.o src/net/logring.o src/net/webdaemon.o src/net/netstats.o src/net/webfiles.o src/net/wificonfig.o \
           src/update/update.o src/update/updater.o src/update/updatefs.o src/update/zipfile.o src/update/inflate.o \
           src/update/httpsclient.o src/update/circleglue.o

-include $(CIRCLEHOME)/Config.mk                 # (RASPPI)
ifeq ($(strip $(RASPPI)),5)                     # its display controller
SRC_OBJS += src/pi5plane.o src/kms/common/filter.o src/kms/pi5/dlist.o src/kms/pi5/hvs.o
endif

# upstream x16-emulator core (see docs/PORTING.md for what was changed)
CORE_OBJS = x16core/audio.o x16core/sound_model.o x16core/sound_queue.o x16core/cartridge.o x16core/i2c.o x16core/iso_8859_15.o \
            x16core/joystick.o x16core/keyboard.o x16core/rtc.o \
            x16core/sdcard.o x16core/serial.o x16core/smc.o x16core/stubs.o \
            x16core/vera_pcm.o x16core/vera_psg.o x16core/vera_spi.o x16core/via.o \
            x16core/video.o x16core/video_render.o x16core/video_render_c1.o \
            x16core/cpu_unity.o x16core/ymglue.o x16core/ymfm/ymfm_opm.o

# Mbed TLS (HTTPS, for the updates): all of it is compiled; what is not configured is empty
TLS_OBJS = $(patsubst %.c,%.o,$(wildcard third_party/mbedtls/library/*.c))
third_party/mbedtls/library/ctr_drbg.o: CFLAGS += -Wno-array-bounds

OBJS = $(SRC_OBJS) $(CORE_OBJS) $(TLS_OBJS)

include $(CIRCLEHOME)/Rules.mk

C_STANDARD = -std=gnu11
INCLUDE := $(CIRCLE_STDLIB_INCLUDES) $(INCLUDE)
INCLUDE += -I shim -I x16core -I x16core/cpu -I x16core/ymfm -I src -I $(CIRCLEHOME)/addon
INCLUDE += -I third_party/mbedtls/include -I third_party/mbedtls
DEFINE += -DMBEDTLS_CONFIG_FILE='"zxmc_config.h"'
OPTIMIZE = -O3
# the emulator core is plain C with its own warnings policy
CFLAGS += -Wno-unused-function -Wno-unused-variable -Wno-parentheses

# FatFs must not write to the card while the X16 has it (platform_circle.cpp)
LDFLAGS += --wrap=disk_write --wrap=disk_status

LIBS := $(CIRCLEHOME)/lib/sound/libsound.a \
        $(CIRCLEHOME)/addon/wlan/hostap/wpa_supplicant/libwpa_supplicant.a \
        $(CIRCLEHOME)/addon/wlan/libwlan.a \
        $(CIRCLEHOME)/lib/net/libnet.a $(CIRCLEHOME)/lib/sched/libsched.a $(CIRCLE_STDLIB_LIBS)

ifneq ($(wildcard roms/rom.bin),)
DEFINE += -DHAVE_ROM
endif
src/roms.o: $(wildcard roms/rom.bin)

# The second renderer needs a completely private copy of the VERA replica:
# same object, every global symbol renamed with a c1_ prefix.
x16core/video_render_c1.o: x16core/video_render.o
	@echo "  DUP   $@"
	@sh tools/dup_replica.sh $(PREFIX)objcopy $< $@

-include $(DEPS)
