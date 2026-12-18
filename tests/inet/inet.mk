# inet.mk - internet radio's sources and its PC tests (included by the Makefile)
INET_SRCS := src/inet/live.c src/inet/hls.c src/inet/web.c src/inet/net/conn.c src/inet/net/http.c src/inet/net/rng.c
INET_HDRS := $(wildcard src/inet/*.h src/inet/net/*.h)
INET_INC  := -Isrc/inet -Isrc/inet/net -Ivendor/bearssl/inc
FF_PS5    := build/ffmpeg/ps5
FF_PC     := build/ffmpeg/pc
FF_LIBS   := -lavformat -lavcodec -lswresample -lavutil
# FFmpeg's sound decoders, built once on demand (tools/ffmpeg-libs.sh: fetches FFmpeg n7.1.1, a few minutes)
$(FF_PS5)/lib/libavcodec.a:
	sh tools/ffmpeg-libs.sh ps5
$(FF_PC)/lib/libavcodec.a:
	sh tools/ffmpeg-libs.sh pc

# BearSSL (vendor/bearssl, MIT): one static library for the console, one for the PC
BR_SRCS  := $(wildcard vendor/bearssl/src/*.c vendor/bearssl/src/*/*.c)
BR_FLAGS := -O2 -w -Ivendor/bearssl/inc -Ivendor/bearssl/src
BR_OBJS  := $(patsubst vendor/bearssl/src/%.c,build/br/ps5/%.o,$(BR_SRCS))
BR_HOBJS := $(patsubst vendor/bearssl/src/%.c,build/br/pc/%.o,$(BR_SRCS))
build/br/ps5/%.o: vendor/bearssl/src/%.c
	@mkdir -p $(dir $@)
	@$(CC) -target x86_64-sie-ps5 $(BR_FLAGS) -c -o $@ $<
build/br/pc/%.o: vendor/bearssl/src/%.c
	@mkdir -p $(dir $@)
	@$(HOST_CC) $(BR_FLAGS) -c -o $@ $<
build/libbearssl.a: $(BR_OBJS)
	@rm -f $@; ar rcs $@ $^
build/libbearssl-pc.a: $(BR_HOBJS)
	@rm -f $@; ar rcs $@ $^

INET_HCFLAGS := -std=gnu11 -O1 -g -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers -Wno-format-truncation -D_GNU_SOURCE \
                $(INET_INC) -I$(FF_PC)/include
SAN ?= -fsanitize=address,undefined -fno-omit-frame-pointer
INET_HLIBS := build/libbearssl-pc.a -L$(FF_PC)/lib $(FF_LIBS) -lpthread -lm

# a station on the PC, saved as a WAV: make build/inet_play && build/inet_play <url> 30 out.wav
build/inet_play: tests/inet/play.c $(INET_SRCS) $(INET_HDRS) build/libbearssl-pc.a $(FF_PC)/lib/libavcodec.a
	$(HOST_CC) $(INET_HCFLAGS) $(SAN) -o $@ tests/inet/play.c $(INET_SRCS) $(INET_HLIBS)

# the fake stations' sound (needs ffmpeg on the PC) and the stream test
build/inet_media/hls/p5.ts: tests/inet/media.sh
	sh tests/inet/media.sh
build/inet_test: tests/inet/test.c $(INET_SRCS) $(INET_HDRS) build/libbearssl-pc.a build/inet_media/hls/p5.ts $(FF_PC)/lib/libavcodec.a
	$(HOST_CC) $(INET_HCFLAGS) $(SAN) -o $@ tests/inet/test.c $(INET_SRCS) $(INET_HLIBS)

# the directory against the real Radio Browser (needs the internet; not in make check)
build/dir_test: tests/inet/dir.c src/inet/inet.c src/jellyfin/json.c $(INET_SRCS) $(INET_HDRS) build/libbearssl-pc.a $(FF_PC)/lib/libavcodec.a
	$(HOST_CC) $(INET_HCFLAGS) $(SAN) -o $@ tests/inet/dir.c src/inet/inet.c src/jellyfin/json.c $(INET_SRCS) $(INET_HLIBS)
