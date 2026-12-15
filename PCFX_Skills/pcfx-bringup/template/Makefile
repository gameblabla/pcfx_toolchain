PCFX_TOOLKIT_ROOT ?= $(firstword $(foreach d,. .. ../.. ../../.. ../../../..,$(if $(wildcard $(d)/scripts/pcfx-rules.mk),$(abspath $(d)))))
OUT := .
include $(PCFX_TOOLKIT_ROOT)/scripts/pcfx-rules.mk
