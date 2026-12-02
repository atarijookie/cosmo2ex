TARGET  = ce_dd.prg
SLIM    = yes
USE_LOWLEVEL_PEXEC = no

# control verbosity. use make V=1 to show commands
V = 0

#ONPC    = yes

AS       = m68k-atari-mint-as
CC       = m68k-atari-mint-gcc
STRIP    = m68k-atari-mint-strip
PRGFLAGS = m68k-atari-mint-flags
ASFLAGS     = -m68000
ASFLAGS030  = -m68030
CFLAGSCOM   = -fomit-frame-pointer -Wall -Wno-multichar
CFLAGSCOM   += -fno-common
CFLAGS      = -O2 -m68000 $(CFLAGSCOM)
CFLAGS030   = -O2 -m68030 $(CFLAGSCOM)
LDFLAGS  = -Wl,--traditional-format
LDLIBS   = -lgcc -L../libacsiscsi -lacsiscsi
DEPFLAGS = -MM -MT $(patsubst %.d,%.o,$@) -MT $@

ACTUAL_CC := $(CC)
CC_0 = @echo "[$(if $(findstring .d,$@),Building dependencies for,Compiling $(if $(findstring 030,$@),030,68k) code)] $<"; $(ACTUAL_CC)
CC_1 = $(ACTUAL_CC)
CC = $(CC_$(V))
CCL_0 = @echo "[Linking final app] $@"; $(ACTUAL_CC)
CCL_1 = $(ACTUAL_CC)
CC_LINK = $(CCL_$(V))
ACTUAL_AS := $(AS)
AS_0 = @echo "[Assembling $(if $(findstring 030,$@),030,68k) code] $<"; $(ACTUAL_AS)
AS_1 = $(ACTUAL_AS)
AS = $(AS_$(V))

AT_0 := @
AT_1 :=
AT = $(AT_$(V))

HDR      = xbra.h \
           gemdos.h gemdos_errno.h translated.h \
           bios.h main.h \
           global.h screen.h screencast.h ce_extension.h ikbd_emu.h
CSRC     = xbra.c \
           gemdos.c gemdos_rw.c \
           bios.c main.c \
           screen.c screencast.c ce_extension.c ikbd_emu.c
SSRC     = gemdos_asm.s bios_asm.s screenirq.s ikbd_emu_asm.s

ifeq ($(USE_LOWLEVEL_PEXEC),yes)
    CSRC += gemdos_pexec_lowlevel.c
    SSRC += harddrive_lowlevel.s
else
    CSRC += gemdos_pexec.c
    CFLAGS += -DMANUAL_PEXEC
endif

ifeq ($(SLIM),yes)
    CFLAGS    += -nostdlib -DSLIM
    STARTUP    = startup.s
    CSRC      += ../libacsiscsi/stdlib.c
    HDR       += ../libacsiscsi/stdlib.h
endif

ifeq ($(ONPC),yes)
    CFLAGS    += -DONPC
endif

DEPS    = $(CSRC:.c=.d)
OBJS    = $(CSRC:.c=.o) $(SSRC:.s=.o)
OBJS030 = ../libacsiscsi/cache030.o

# the config drive in the source tree - ce_cores serves it directly when CONFIG_DRIVE_DIR points here (.env.local), and
# reloads the driver for booting when it changes, so build + reset the ST is all that's needed to test a new driver
CONFIGDRIVE_PRG = ../ce_cores/configdrive/drivers/$(TARGET)

all: $(TARGET) $(CONFIGDRIVE_PRG)

$(CONFIGDRIVE_PRG): $(TARGET)
	$(AT)mkdir -p $(dir $@)
	$(AT)cp $< $@.tmp && mv -f $@.tmp $@
	@echo "[Copied to config drive] $@"

.PHONY: all

$(TARGET): $(STARTUP) $(OBJS) $(OBJS030)
	$(CC_LINK) $(CFLAGS) $(LDFLAGS) -o $@ $^ $(LDLIBS)
	$(AT)$(STRIP) -s $@
	$(AT)$(PRGFLAGS) $@ --mno-fastram --mno-fastalloc --mno-fastload

%030.o: %030.s
	$(AS) $(ASFLAGS030) -c -o $@ $<

depend:	$(DEPS)

%.o: %.c %.d

# main.c shows the build date (__DATE__) on start, so build it every time to have the date current
main.o: FORCE
FORCE:
.PHONY: FORCE

%.d:	%.c
	$(CC) $(CFLAGS) $(DEPFLAGS) -o $@ $<

clean:	depclean
	$(AT)$(RM) $(TARGET) *~ $(OBJS) $(OBJS030)

depclean:
	$(AT)$(RM) $(DEPS)

ifneq ($(MAKECMDGOALS),clean)
ifneq ($(MAKECMDGOALS),depclean)
-include $(DEPS)
endif
endif
