# RAINBOW movie player: any mp4/mkv in input/ -> 256x480i RAINBOW video at 8 sectors a picture
# with KING ADPCM stereo sound, on a bootable disc.
#
#   make                        encode input/ (or a generated test clip when input/ is empty),
#                               build, link the disc: rainbow_movie.cue
#   make INPUT=path/movie.mkv   any file ffmpeg reads
#   make SECTORS=7              video sectors a picture (8: the most that streams; 7: more margin)
#   make FIT=stretch            4:3 sources fill the frame (contain: letterbox, the default; crop)
#   make MAX_SECONDS=20         encode only the start (quick tests)
#   make validate               headless emulator run: the player's counters and screenshots
#   make master                 the disc laid out for pressing (build/master/; tools/disc/README.md)
#   make ddp                    ... and a DDP 2.00 fileset of it (needs openddp)
#
# Encoding takes a while (every field is searched over the RAINBOW scales on all cores);
# it is redone only when the input or an encode setting changes.

PCFX_TOOLKIT_ROOT ?= $(abspath ../..)
ROOT           := $(PCFX_TOOLKIT_ROOT)
NAME           ?= rainbow_movie

INPUT_FILES    := $(sort $(wildcard input/*.mp4 input/*.mkv input/*.MP4 input/*.MKV input/*.mov input/*.webm))
TEST_CLIP      := build/testclip.mkv
INPUT          ?= $(if $(INPUT_FILES),$(firstword $(INPUT_FILES)),$(TEST_CLIP))
SECTORS        ?= 8
FIT            ?= contain
RATE           ?= 0
GAIN_DB        ?= 0
MAX_SECONDS    ?=
AUDIO          ?= 1
TEST_SECONDS   ?= 12
FRAMES         ?= 3000

# The movie is appended to the data track; lbas.h names it BINARY_LBA_MOVIE_RMV and the
# boot program BINARY_LBA_RAINBOW_MOVIE_PROGRAM_BIN (cdlink runs in build/).
APPEND         := build/movie.rmv
LBA_DEFINE     := BINARY_LBA_MOVIE_RMV
DISC_TITLE     := RAINBOW MOVIE
DISC_DATE      := 20261215
include $(PCFX_TOOLKIT_ROOT)/scripts/pcfx-rules.mk

.PHONY: movie validate FORCE

ADPCM_ENC      := build/host/king-adpcm-enc
$(ADPCM_ENC): $(ROOT)/tools/rainbow/king_adpcm_enc.c
	@mkdir -p $(dir $@)
	cc -O2 -Wall -o $@ $<

# A test clip when input/ is empty: moving colour bars and a counter, a different tone on
# each channel (left 440 Hz, right 660 Hz) so a swapped or missing voice is audible.
$(TEST_CLIP):
	@mkdir -p $(dir $@)
	ffmpeg -v error -y -f lavfi -i testsrc2=size=640x480:rate=30000/1001 \
	  -f lavfi -i "sine=frequency=440:sample_rate=48000" \
	  -f lavfi -i "sine=frequency=660:sample_rate=48000" \
	  -filter_complex "[1:a][2:a]join=inputs=2:channel_layout=stereo[a]" \
	  -map 0:v -map "[a]" -t $(TEST_SECONDS) -c:v libx264 -pix_fmt yuv420p -c:a flac $@

# Re-encode when the input or any encode setting changes, not on every make.
ENCODE_ARGS    := $(INPUT) $(SECTORS) $(FIT) $(RATE) $(GAIN_DB) $(MAX_SECONDS) $(AUDIO)
build/encode.args: FORCE
	@mkdir -p build
	@echo '$(ENCODE_ARGS)' | cmp -s - $@ || echo '$(ENCODE_ARGS)' > $@

build/movie.rmv: $(INPUT) build/encode.args $(ADPCM_ENC) \
                 $(ROOT)/tools/rainbow/rainbow_movie.py $(ROOT)/tools/rainbow/rainbow_codec.py
	$(PYTHON) $(ROOT)/tools/rainbow/rainbow_movie.py $(INPUT) $@ \
	  --sectors $(SECTORS) --fit $(FIT) --rate $(RATE) --gain-db $(GAIN_DB) \
	  $(if $(MAX_SECONDS),--max-seconds $(MAX_SECONDS)) $(if $(filter 0,$(AUDIO)),--no-audio) \
	  --adpcm-enc $(ADPCM_ENC) --header build/movie_info.h \
	  --preview build/movie_preview.png --report build/movie.json

movie: build/movie.rmv

validate: cd
	$(PYTHON) $(ROOT)/tools/rainbow/validate_movie.py --cue $(abspath $(DISC_CUE)) \
	  --map $(abspath $(MAP)) --movie build/movie.rmv --out build/validate
