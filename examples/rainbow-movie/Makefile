# RAINBOW 480i RMV2 movie player: any mp4/mkv in input/ -> 256x448 interlaced
# (centered in 256x480) with beam-search KING ADPCM stereo sound on a bootable disc.
#
#   make                        encode input/ (or a generated test clip when input/ is empty),
#                               build, link the disc with track 3 movie: build/rainbow_movie.cue
#   make INPUT=path/movie.mkv   any file ffmpeg reads
#   make MOVIE_MODE=1           2048-byte Mode 1 movie track fallback (default: 2 = Form 2, 2324 B)
#   make SECTORS=8              target video sectors per drawing (default: 9 for Form 2, 10.25 for Mode 1)
#   make DRIVE_RATE=142         drive streaming budget in sectors/s (default: 142)
#   make MOVIE_COPIES=2         number of movie copies on track 3 (default: 2)
#   make FIT=stretch            4:3 sources fill the frame (contain: letterbox, default; crop)
#   make MAX_SECONDS=20         encode only the start (quick tests)
#   make validate               headless emulator gate: counters, sound, screenshot
#   make master                 the disc laid out for pressing (build/master/; tools/disc/README.md)
#   make ddp                    ... and a DDP 2.00 fileset of it (needs openddp)

PCFX_TOOLKIT_ROOT ?= $(abspath ../..)
ROOT           := $(PCFX_TOOLKIT_ROOT)
NAME           ?= rainbow_movie
MOVIE_MODE     ?= 2

ifeq ($(MOVIE_MODE),1)
export MOVIE_BYTES := 2048
SECTORS        ?= 10.25
else ifeq ($(MOVIE_MODE),2)
export MOVIE_BYTES := 2324
SECTORS        ?= 9
else
$(error MOVIE_MODE must be 1 or 2)
endif

MOVIE_COPIES   ?= 2
export MOVIE_COPIES

DRIVE_RATE     ?= 142
INPUT_FILES    := $(sort $(wildcard input/*.mp4 input/*.mkv input/*.MP4 input/*.MKV input/*.mov input/*.webm))
TEST_CLIP      := build/testclip.mkv
INPUT          ?= $(if $(INPUT_FILES),$(firstword $(INPUT_FILES)),$(TEST_CLIP))
FIT            ?= contain
GAIN_DB        ?= 0
MAX_SECONDS    ?=
AUDIO          ?= 1
TEST_SECONDS   ?= 12
FRAMES         ?= 3000

INCLUDES       := -Ibuild
ASSET_TARGETS  := build/movie_header.h
DISC_TITLE     := RAINBOW MOVIE
DISC_DATE      := 20261219
CDDA_DIR       :=

# Append the movie as track 3 (raw 2352-byte MODE2/2352 Form 2 or MODE1/2352).
# pcfx-rules.mk runs CD_FINISH after finish_cd.py on every relink.
CD_FINISH      = PYTHONPATH=$(ROOT)/tools/disc $(PYTHON) $(ROOT)/tools/rainbow/f2track.py $(abspath $(DISC_CUE)) $(abspath build/movie.rmv)

include $(PCFX_TOOLKIT_ROOT)/scripts/pcfx-rules.mk

.PHONY: movie validate check-map FORCE

RB             := $(ROOT)/tools/rainbow
ADPCM_ENC      := build/host/king-adpcm-beam
FIELD_SO       := build/host/field.so

$(ADPCM_ENC): $(RB)/king_adpcm_beam.c
	@mkdir -p $(dir $@)
	cc -O2 -Wall -o $@ $<

$(FIELD_SO): $(RB)/field.c $(RB)/rainbow_codec.py
	@mkdir -p $(dir $@)
	$(PYTHON) -c "import sys; sys.path.insert(0, '$(RB)'); import rainbow_movie as m; m.write_tables_h('build/host/tables.h')"
	cc -O3 -shared -fPIC -Ibuild/host $(RB)/field.c -o $@ -lm

# A test clip when input/ is empty: moving colour bars and a counter, a different tone on
# each channel (left 440 Hz, right 660 Hz) so a swapped or missing voice is audible.
$(TEST_CLIP):
	@mkdir -p $(dir $@)
	ffmpeg -v error -y -f lavfi -i testsrc2=size=640x480:rate=30000/1001 \
	  -f lavfi -i "sine=frequency=440:sample_rate=48000" \
	  -f lavfi -i "sine=frequency=660:sample_rate=48000" \
	  -filter_complex "[1:a][2:a]join=inputs=2:channel_layout=stereo[a]" \
	  -map 0:v -map "[a]" -t $(TEST_SECONDS) -c:v libx264 -pix_fmt yuv420p -c:a flac $@

ENCODE_ARGS    := $(INPUT) $(MOVIE_MODE) $(SECTORS) $(DRIVE_RATE) $(MOVIE_COPIES) $(FIT) $(GAIN_DB) $(MAX_SECONDS) $(AUDIO)
build/encode.args: FORCE
	@mkdir -p build
	@echo '$(ENCODE_ARGS)' | cmp -s - $@ || echo '$(ENCODE_ARGS)' > $@

build/movie.rmv build/movie_header.h &: $(INPUT) build/encode.args $(ADPCM_ENC) $(FIELD_SO) \
                                       $(RB)/rainbow_movie.py $(RB)/rainbow_codec.py $(RB)/checks.py
	$(PYTHON) $(RB)/rainbow_movie.py $(INPUT) build/movie.rmv \
	  --sector-bytes $(MOVIE_BYTES) --sectors $(SECTORS) --drive-rate $(DRIVE_RATE) \
	  --copies $(MOVIE_COPIES) --fit $(FIT) --gain-db $(GAIN_DB) --cold \
	  $(if $(MAX_SECONDS),--max-seconds $(MAX_SECONDS)) $(if $(filter 0,$(AUDIO)),--no-audio) \
	  --field-so $(FIELD_SO) --adpcm-enc $(ADPCM_ENC) \
	  --header build/movie_header.h \
	  --preview build/movie_preview.png --report build/movie.json

movie: build/movie.rmv build/movie_header.h

check-map: cd
	@awk '$$NF == "." && $$(NF-2) == "__end" { end = strtonum("0x" $$1) } END { if (!end || end >= 0x1F0000) { printf "ERROR: program ends at 0x%X, past BIOS work area 0x1F0000\n", end; exit 1 } printf "OK: program ends at 0x%X (< 0x1F0000)\n", end }' $(MAP)

validate: check-map
	$(PYTHON) $(RB)/validate_movie.py --cue $(abspath $(DISC_CUE)) \
	  --map $(abspath $(MAP)) --movie build/movie.rmv \
	  --sector-bytes $(MOVIE_BYTES) --out build/validate
