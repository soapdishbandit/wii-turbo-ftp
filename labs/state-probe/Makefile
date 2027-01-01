# make (devkitPPC + libogc + libfat-ogc) -> state-probe.dol; see README.md
.SUFFIXES:
ifeq ($(strip $(DEVKITPPC)),)
$(error "Please set DEVKITPPC in your environment")
endif
include $(DEVKITPPC)/wii_rules
TARGET := state-probe
CFLAGS := -g -O2 -Wall -Wextra -ffunction-sections -fdata-sections $(MACHDEP) -I$(LIBOGC_INC)
LDFLAGS := -g $(MACHDEP) -Wl,--gc-sections -Wl,-Map,build/$(TARGET).map
all: $(TARGET).dol
$(TARGET).dol: build/$(TARGET).elf
	@elf2dol $< $@
build/$(TARGET).elf: source/main.c source/probe_core.h
	@mkdir -p build
	$(CC) $(CFLAGS) -c source/main.c -o build/main.o
	$(CC) build/main.o $(LDFLAGS) -L$(LIBOGC_LIB) -lfat -logc -lm -o $@
clean:
	rm -rf build $(TARGET).dol
.PHONY: all clean
