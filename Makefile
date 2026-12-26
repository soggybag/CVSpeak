# CVSpeak build. The repository root is the VCV Rack plugin, as the VCV
# Library build expects; the desktop tools and tests share the same core.
#
# VCV Rack plugin (Rack SDK in sdk/Rack-SDK, or set RACK_DIR):
#   make               build the plugin (plugin.dylib / .so / .dll)
#   make dist          package dist/CVSpeak-<version>-<os>-<cpu>.vcvplugin
#   make install       package and copy into Rack's plugin folder (alias: vcv-install)
#   make vcv-link      symlink this folder into Rack's plugin folder instead (then `make` is enough)
#   make clean         remove plugin and desktop build output
#
# Desktop (DSP core, no Rack needed):
#   make test          build and run unit tests
#   make render        speak every word into build/render.wav
#   make screens       print the display screens as ASCII art
#   make panel         regenerate res/CVSpeak.svg + src/panel_layout.hpp from tools/make_panel.py
#   make panel-preview  same, plus build/panel_preview.png with component outlines (macOS)
#
# Firmware (Pico SDK in sdk/pico-sdk, see firmware/README.md):
#   make firmware      build build/firmware/cvspeak.uf2
#   make firmware-breadboard  same for a bare Pico 2 + MCP4725 (build/firmware-breadboard/cvspeak.uf2)
#   add SSD1306=1 to either for a 0.96in SSD1306 OLED instead of the 1.3in SH1106
#   add OLEDFRAME=1 to firmware-breadboard to show only a frame on the OLED's edge pixels
#   add LOADTEST=1 to firmware-breadboard to hold FORMANT at +1.5 oct (worst-case load)
#
# Hardware (KiCad 10, kicad-cli):
#   make schematic     regenerate hardware/CVSpeak.kicad_sch from hardware/scripts/build_sch.py, then run ERC
#   make words         regenerate dsp/src/words_generated.cpp from tools/words.txt + phrases.txt (macOS)
#   make phrases       regenerate dsp/src/phrases_generated.cpp from tools/phrases.txt
#   make bank          write the built-in vocabulary as build/builtin.cvbank + build/builtin-bank.uf2
#                      (bank format: dsp/include/cvspeak/bank.h; build/desktop/bank_tool info FILE lists one)
#   make banks [SAY="Reed (English (US))"]
#                      build every bank in BANKS from banks/<name>/ and pack them into
#                      build/cvspeak-banks.cvbank + .uf2 (the BANK menu's library)
#   make script BANK=banks/core [MISSING=1]
#                      print the reading script for a bank (banks/RECORDING.md)
#   make split BANK=banks/core TAKE=take.wav [MISSING=1] [FROM=word] [DROP=7,12] [GAP=0.3] [FORCE=1]
#                      cut a recorded take into <word>.wav files in the bank folder
#   make listen        speak every word and phrase of build/cvspeak-banks.cvbank into build/listen/
#   make web           build the bank maker page (web/) into build/web (needs sdk/emsdk, see web/README.md)
#   make web-serve     the same, then serve it at http://localhost:8123
#   make mybank BANK=banks/mine [SAY="Reed (English (US))"]
#                      build a bank from a folder of WAVs -> build/mine.cvbank + .uf2 (see banks/README.md)

# ---- VCV Rack plugin ---------------------------------------------------------

RACK_DIR ?= sdk/Rack-SDK

FLAGS += -Idsp/include

# src/dsp_core.cpp compiles the shared core from dsp/src as a unity build.
SOURCES += $(wildcard src/*.cpp)

DISTRIBUTABLES += res
DISTRIBUTABLES += $(wildcard LICENSE*)

# Without the SDK the desktop targets below still work (e.g. `make test` in CI).
ifneq ($(wildcard $(RACK_DIR)/plugin.mk),)
include $(RACK_DIR)/plugin.mk

# The shared core is C++17; the SDK defaults to C++11.
CXXFLAGS := $(filter-out -std=c++11,$(CXXFLAGS)) -std=c++17
ifdef ARCH_MAC
# Rack SDK targets macOS 10.9; new libc++ warns about it on every file.
CXXFLAGS += -Wno-\#warnings
endif
else
all dist install dep:
	@echo "Rack SDK not found at '$(RACK_DIR)'. See readme.md, or set RACK_DIR."; exit 1
clean:
	rm -rf build
endif

# ---- Desktop tools and tests ---------------------------------------------------
# Separate flags: Rack's plugin flags (-fPIC, SDK includes) aren't wanted here.
# Outputs go to build/desktop so they don't mix with the plugin's object files.

DESKTOP_CXX ?= c++
DESKTOP_CXXFLAGS := -std=c++17 -O2 -Wall -Wextra -Wdouble-promotion -Idsp/include -Itools
DESKTOP := build/desktop

DSP_SRC := $(wildcard dsp/src/*.cpp)
DSP_HDR := $(wildcard dsp/include/cvspeak/*.h)
# The encoder produces words_generated.cpp, so it must not link against it.
ENCODER_SRC := dsp/src/lpc_format.cpp dsp/src/lpc_analysis.cpp dsp/src/lpc_encoder.cpp

RACK_USER_DIR_MAC ?= $(HOME)/Library/Application Support/Rack2
RACK_PLUGINS := $(RACK_USER_DIR_MAC)/plugins-mac-arm64

.PHONY: web web-serve web-test bank banks listen mybank script split desktop test render screens panel panel-preview schematic firmware firmware-breadboard words phrases vcv vcv-install vcv-link

desktop: $(DESKTOP)/tests $(DESKTOP)/render $(DESKTOP)/lpc_encode $(DESKTOP)/ui_preview $(DESKTOP)/bank_tool

$(DESKTOP)/tests: tests/test_main.cpp $(DSP_SRC) $(DSP_HDR)
	@mkdir -p $(@D)
	$(DESKTOP_CXX) $(DESKTOP_CXXFLAGS) -o $@ tests/test_main.cpp $(DSP_SRC)

$(DESKTOP)/render: tools/render.cpp tools/wav.h $(DSP_SRC) $(DSP_HDR)
	@mkdir -p $(@D)
	$(DESKTOP_CXX) $(DESKTOP_CXXFLAGS) -o $@ tools/render.cpp $(DSP_SRC)

$(DESKTOP)/ui_preview: tools/ui_preview.cpp $(DSP_SRC) $(DSP_HDR)
	@mkdir -p $(@D)
	$(DESKTOP_CXX) $(DESKTOP_CXXFLAGS) -o $@ tools/ui_preview.cpp $(DSP_SRC)

$(DESKTOP)/bank_tool: tools/bank_tool.cpp tools/wav.h $(DSP_SRC) $(DSP_HDR)
	@mkdir -p $(@D)
	$(DESKTOP_CXX) $(DESKTOP_CXXFLAGS) -o $@ tools/bank_tool.cpp $(DSP_SRC)

$(DESKTOP)/lpc_encode: tools/lpc_encode.cpp tools/wav.h $(ENCODER_SRC) $(DSP_HDR)
	@mkdir -p $(@D)
	$(DESKTOP_CXX) $(DESKTOP_CXXFLAGS) -o $@ tools/lpc_encode.cpp $(ENCODER_SRC)

test: $(DESKTOP)/tests
	./$(DESKTOP)/tests

render: $(DESKTOP)/render
	./$(DESKTOP)/render build/render.wav

screens: $(DESKTOP)/ui_preview
	./$(DESKTOP)/ui_preview

# The default library, in BANK menu order.
BANKS ?= core solfege poetry chant speeches numbers-station
banks: $(DESKTOP)/bank_tool
	@mkdir -p build/banks
	@for b in $(BANKS); do \
		echo "== $$b"; \
		./$(DESKTOP)/bank_tool make "banks/$$b" "build/banks/$$b.cvbank" $(if $(SAY),--say "$(SAY)") \
			> "build/banks/$$b.log" 2>&1 || { cat "build/banks/$$b.log"; exit 1; }; \
		grep -E 'CLIPPED|quiet|SILENT|long' "build/banks/$$b.log"; tail -2 "build/banks/$$b.log"; \
	done
	./$(DESKTOP)/bank_tool pack build/cvspeak-banks.cvbank $(foreach b,$(BANKS),build/banks/$(b).cvbank)

SPLIT_FLAGS = $(if $(MISSING),--missing) $(if $(FROM),--from "$(FROM)")
script: $(DESKTOP)/bank_tool
	@if [ -z "$(BANK)" ]; then echo 'usage: make script BANK=banks/<folder> [MISSING=1] [FROM=word]'; exit 2; fi
	@./$(DESKTOP)/bank_tool script "$(BANK)" $(SPLIT_FLAGS)

split: $(DESKTOP)/bank_tool
	@if [ -z "$(BANK)" ] || [ -z "$(TAKE)" ]; then echo 'usage: make split BANK=banks/<folder> TAKE=take.wav [MISSING=1] [FROM=word] [DROP=7,12] [GAP=0.3] [FORCE=1]'; exit 2; fi
	@./$(DESKTOP)/bank_tool split "$(TAKE)" "$(BANK)" $(SPLIT_FLAGS) $(if $(DROP),--drop $(DROP)) $(if $(GAP),--gap $(GAP)) $(if $(FORCE),--force)

listen: $(DESKTOP)/bank_tool
	rm -rf build/listen
	./$(DESKTOP)/bank_tool render build/cvspeak-banks.cvbank build/listen

mybank: $(DESKTOP)/bank_tool
	@if [ -z "$(BANK)" ]; then echo 'usage: make mybank BANK=banks/<folder> [SAY="voice"]'; exit 2; fi
	./$(DESKTOP)/bank_tool make "$(BANK)" "build/$(notdir $(patsubst %/,%,$(BANK))).cvbank" $(if $(SAY),--say "$(SAY)")

bank: $(DESKTOP)/bank_tool
	./$(DESKTOP)/bank_tool build build/builtin.cvbank
	./$(DESKTOP)/bank_tool uf2 build/builtin.cvbank build/builtin-bank.uf2

# ---- Bank maker page (web/) ---------------------------------------------------
# Emscripten from sdk/emsdk, or whatever em++ is on the PATH (as in CI).
EMXX ?= $(firstword $(wildcard sdk/emsdk/upstream/emscripten/em++) em++)
WEB := build/web
WEB_CORE := $(filter-out %_generated.cpp,$(DSP_SRC))
WEB_LISTS := core solfege poetry chant speeches numbers-station
$(WEB)/cvspeak.js: web/cvspeak_web.cpp $(WEB_CORE) $(DSP_HDR)
	@mkdir -p $(@D)
	$(EMXX) -std=c++17 -O3 -Wall -Wextra -Idsp/include -o $@ web/cvspeak_web.cpp $(WEB_CORE) \
		-sMODULARIZE -sEXPORT_ES6 -sEXPORT_NAME=createCVSpeak -sENVIRONMENT=web,node -sALLOW_MEMORY_GROWTH \
		-sFILESYSTEM=0 -sEXPORTED_FUNCTIONS=_malloc,_free \
		-sEXPORTED_RUNTIME_METHODS=HEAPU8,HEAPF32,HEAP32,UTF8ToString

web: $(WEB)/cvspeak.js
	@mkdir -p $(WEB)/lists
	cp web/*.html web/*.css web/*.js $(WEB)/
	@for b in $(WEB_LISTS); do for f in words phrases; do cat banks/$$b/$$f.txt > $(WEB)/lists/$$b.$$f.txt 2>/dev/null || true; done; done

web-serve: web
	python3 -m http.server 8123 --bind 127.0.0.1 --directory $(WEB)

# The page's encoder, bank and UF2 writers against the desktop bank_tool.
web-test: web $(DESKTOP)/bank_tool
	@sed "s/'.\/cvspeak.js'/'.\/cvspeak.mjs'/" $(WEB)/lib.js > $(WEB)/lib.mjs && cp $(WEB)/cvspeak.js $(WEB)/cvspeak.mjs
	node web/test.mjs; s=$$?; rm -f $(WEB)/lib.mjs $(WEB)/cvspeak.mjs; exit $$s

# Word indices can shift when the vocabulary changes, so phrases are rebuilt too.
words: $(DESKTOP)/lpc_encode tools/words.txt tools/phrases.txt tools/make_words.sh tools/make_phrases.py
	bash tools/make_words.sh
	python3 tools/make_phrases.py

phrases:
	python3 tools/make_phrases.py

OLED_FLAG = -DCVSPEAK_SSD1306=$(if $(SSD1306),ON,OFF)
# Breadboard audio: MCP4725 I2C DAC by default (MCP4725=0 for an ES8388 board,
# MCP4725_SLOW=1 for a 400 kHz bus and 12 kHz audio).
MCP4725 ?= 1
DAC_FLAGS = -DCVSPEAK_MCP4725=$(if $(filter 1,$(MCP4725)),ON,OFF) -DCVSPEAK_MCP4725_SLOW=$(if $(MCP4725_SLOW),ON,OFF)
# Both builds run from SRAM (copy_to_ram) by default, so flash cache misses can't stall the audio loop.
# Bench 2026-11-26 (breadboard, speaking): core 1 load 25-29% from flash, 10-14% from RAM. RAM=0 runs from flash.
RAM ?= 1
RAM_FLAG = -DCVSPEAK_RAM=$(if $(filter 1,$(RAM)),ON,OFF)

firmware:
	cmake -S firmware -B build/firmware -DPICO_SDK_PATH=$(CURDIR)/sdk/pico-sdk $(OLED_FLAG) $(RAM_FLAG)
	cmake --build build/firmware -j8

firmware-breadboard:
	cmake -S firmware -B build/firmware-breadboard -DPICO_SDK_PATH=$(CURDIR)/sdk/pico-sdk -DCVSPEAK_BREADBOARD=ON $(OLED_FLAG) $(DAC_FLAGS) $(RAM_FLAG) -DCVSPEAK_LOADTEST=$(if $(filter 1,$(LOADTEST)),ON,OFF) -DCVSPEAK_OLED_FRAME=$(if $(filter 1,$(OLEDFRAME)),ON,OFF)
	cmake --build build/firmware-breadboard -j8

panel:
	python3 tools/make_panel.py

KICAD_CLI ?= /Applications/KiCad/KiCad.app/Contents/MacOS/kicad-cli
schematic:
	cd hardware && python3 scripts/make_symbols.py && python3 scripts/build_sch.py
	cd hardware && $(KICAD_CLI) sch erc --exit-code-violations --severity-error -o build-erc.rpt CVSpeak.kicad_sch

panel-preview:
	python3 tools/make_panel.py --preview

# Aliases from when the plugin lived in vcv/.
vcv: all

vcv-install:
	@if [ -L "$(RACK_PLUGINS)/CVSpeak" ]; then \
		echo "Rack's CVSpeak folder is a symlink (make vcv-link); just run 'make'."; exit 1; fi
	$(MAKE) install

vcv-link: all
	mkdir -p "$(RACK_PLUGINS)"
	rm -rf "$(RACK_PLUGINS)/CVSpeak" "$(RACK_PLUGINS)"/CVSpeak-*.vcvplugin
	ln -s "$(CURDIR)" "$(RACK_PLUGINS)/CVSpeak"
	@echo "Linked. From now on: quit Rack, 'make', reopen Rack."
