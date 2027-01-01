# Standalone host tests, no radio required.
#   make test     the codec
#   make window   the real window on LVGL: needs the lvgl submodule and, for app_window.h, the headers of
#                 liquid-dsp and ft8_lib (build-host/deps after the PC build, else DEPS=<include directory>)
SRC := ../../src
TOP := ../..
CFLAGS ?= -O2 -g
DEPS ?= $(TOP)/build-host/deps/include

PARTS := published matches bits tuning noise fades example loopback quiet long_clean long_noise long_ends unknown

test: build/selcall_test
	@$(MAKE) --no-print-directory -j4 $(PARTS:%=part-%)

$(PARTS:%=part-%): part-%: build/selcall_test
	@./$< $*

build/selcall_test: selcall_test.c $(SRC)/selcall.c $(SRC)/selcall.h
	mkdir -p build
	$(CC) $(CFLAGS) -UNDEBUG -std=gnu11 -Wall -Wextra -I$(SRC) -o $@ $(filter %.c,$^) -lm

LVGL := $(shell find $(TOP)/lvgl/src -name '*.c')
GUI  := -D_GNU_SOURCE -DLV_DRAW_NEON=0 -DLV_CONF_INCLUDE_SIMPLE -DLV_LVGL_H_INCLUDE_SIMPLE \
        -I$(TOP) -I$(SRC) -I$(TOP)/lvgl -I$(DEPS)

window: build/window_test
	./$< build

build/window_test: window_test.c $(SRC)/dialog_selcall.c $(SRC)/selcall.c $(SRC)/selcall.h $(SRC)/app_frame.c build/liblvgl.a
	$(CC) $(CFLAGS) -UNDEBUG -std=gnu11 -Wall -Wextra -Wno-unused-parameter $(GUI) -include $(SRC)/i18n_hook.h -o $@ \
		window_test.c $(SRC)/selcall.c $(SRC)/app_frame.c $(SRC)/fonts/sony_20.c $(SRC)/fonts/sony_22.c \
		$(SRC)/fonts/sony_24.c build/liblvgl.a -lm -lpthread

build/liblvgl.a: $(LVGL:$(TOP)/lvgl/src/%.c=build/lvgl/%.o)
	$(AR) rc $@ $^

build/lvgl/%.o: $(TOP)/lvgl/src/%.c
	mkdir -p $(@D)
	$(CC) -O1 -w $(GUI) -c -o $@ $<

clean:
	rm -rf build

.PHONY: test window clean $(PARTS:%=part-%)
