# Example app for libwiieth: make (after building the library in the top directory) -> TARGET.dol
.SUFFIXES:
ifeq ($(strip $(DEVKITPPC)),)
$(error "Please set DEVKITPPC in your environment. export DEVKITPPC=<path to>devkitPro/devkitPPC")
endif
include $(DEVKITPRO)/libogc2/wii_rules

TARGET   := wiieth-$(notdir $(CURDIR))
BUILD    := build
WIIETH   := $(CURDIR)/../..

CFLAGS   := -g -O2 -Wall $(MACHDEP) -I$(WIIETH)/include -I$(LIBOGC_INC) $(EXTRA)
LDFLAGS  := -g $(MACHDEP) -Wl,-Map,$(BUILD)/$(TARGET).map
LIBS     := -L$(WIIETH)/lib -lwiieth -L$(LIBOGC_LIB) -lfat -lwiiuse -lbte -logc -lm

CFILES   := $(wildcard source/*.c)
OFILES   := $(patsubst source/%.c,$(BUILD)/%.o,$(CFILES)) $(BUILD)/usbstorage_profile.o

.PHONY: all clean
all: $(TARGET).dol

$(TARGET).dol: $(BUILD)/$(TARGET).elf
	@elf2dol $< $@
	@echo built $(CURDIR)/$@

$(BUILD)/$(TARGET).elf: $(OFILES) $(WIIETH)/lib/libwiieth.a
	@$(CC) $(OFILES) $(LDFLAGS) $(LIBS) -o $@

$(BUILD)/usbstorage_profile.o: driver/usbstorage_profile.c
	@mkdir -p $(BUILD)
	@echo $<
	@$(CC) -g -O2 -DLIBOGC_INTERNAL -DGEKKO -DHW_RVL -mcpu=750 -meabi -msdata=sysv -mhard-float -Wa,-mbroadway -ffunction-sections -fdata-sections -fno-strict-aliasing -Wall -Wno-address-of-packed-member -Wno-prio-ctor-dtor -I/ogc-src -I$(LIBOGC_INC) -I$(LIBOGC_INC)/ogc -I$(LIBOGC_INC)/ogc/machine $(EXTRA) -c $< -o $@

$(BUILD)/%.o: source/%.c
	@mkdir -p $(BUILD)
	@echo $<
	@$(CC) -MMD -MP $(CFLAGS) -c $< -o $@

clean:
	rm -rf $(BUILD) $(TARGET).dol

-include $(OFILES:.o=.d)
