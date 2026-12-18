.DEFAULT_GOAL := all
CC ?= cc
CPPFLAGS += -Iinclude -D_POSIX_C_SOURCE=200809L
ifeq ($(shell uname -s),Darwin)
# Strict POSIX mode hides Darwin stat timestamps and O_NOFOLLOW.
CPPFLAGS += -D_DARWIN_C_SOURCE
ifneq ($(shell pkg-config --exists libjpeg 2>/dev/null && echo yes),)
CPPFLAGS += $(shell pkg-config --cflags libjpeg)
LDFLAGS += $(shell pkg-config --libs-only-L libjpeg)
endif
endif
CFLAGS ?= -O2 -g
CFLAGS += -std=c11 -Wall -Wextra -Wpedantic
LDLIBS += -ljpeg -lm
CORE := $(wildcard source/camera/*.c source/color/*.c source/image/*.c source/storage/*.c source/ui/*.c source/debug/*.c)
HEADERS := $(wildcard include/*.h source/storage/*.h source/color/*.h)

build/color-encoding-test: $(CORE) $(HEADERS) tests/color_encoding.c
	@mkdir -p build
	$(CC) $(CPPFLAGS) $(CFLAGS) $(CORE) tests/color_encoding.c $(LDFLAGS) $(LDLIBS) -o $@

build/lut-adapter-test: $(CORE) $(HEADERS) tests/lut_adapter.c
	@mkdir -p build
	$(CC) $(CPPFLAGS) $(CFLAGS) $(CORE) tests/lut_adapter.c $(LDFLAGS) $(LDLIBS) -o $@

build/lut-bake-test: $(CORE) $(HEADERS) tests/lut_bake.c
	@mkdir -p build
	$(CC) $(CPPFLAGS) $(CFLAGS) $(CORE) tests/lut_bake.c $(LDFLAGS) $(LDLIBS) -o $@

build/neutral-balance-test: $(CORE) $(HEADERS) tests/neutral_balance.c
	@mkdir -p build
	$(CC) $(CPPFLAGS) $(CFLAGS) $(CORE) tests/neutral_balance.c $(LDFLAGS) $(LDLIBS) -o $@

.PHONY: all host darkroom-engine test-darkroom-engine test test-native-integration test-raw-darkroom test-darkroom-regression test-standard-media sanitize bench 3ds clean
all: host
host: build/filmctl
build/filmctl: $(CORE) $(HEADERS) tools/host.c
	@mkdir -p build
	$(CC) $(CPPFLAGS) $(CFLAGS) $(CORE) tools/host.c $(LDFLAGS) $(LDLIBS) -o $@
darkroom-engine: build/film-darkroom
build/film-darkroom: $(CORE) $(HEADERS) tools/darkroom_engine.c
	@mkdir -p build
	$(CC) $(CPPFLAGS) $(CFLAGS) $(CORE) tools/darkroom_engine.c $(LDFLAGS) $(LDLIBS) -o $@

build/filmraw: $(CORE) $(HEADERS) tools/raw_darkroom_host.c
	@mkdir -p build
	$(CC) $(CPPFLAGS) $(CFLAGS) $(CORE) tools/raw_darkroom_host.c $(LDFLAGS) $(LDLIBS) -o $@
build/isp-replay: $(CORE) $(HEADERS) tests/isp_replay.c
	@mkdir -p build
	$(CC) $(CPPFLAGS) $(CFLAGS) $(CORE) tests/isp_replay.c $(LDFLAGS) $(LDLIBS) -o $@

build/noise-quality: $(CORE) $(HEADERS) tests/noise_quality.c
	@mkdir -p build
	$(CC) $(CPPFLAGS) $(CFLAGS) $(CORE) tests/noise_quality.c $(LDFLAGS) $(LDLIBS) -o $@

build/scene-replay: $(CORE) $(HEADERS) tests/scene_replay.c
	@mkdir -p build
	$(CC) $(CPPFLAGS) $(CFLAGS) $(CORE) tests/scene_replay.c $(LDFLAGS) $(LDLIBS) -o $@

build/grade-exports: $(CORE) $(HEADERS) tests/grade_exports.c
	@mkdir -p build
	$(CC) $(CPPFLAGS) $(CFLAGS) $(CORE) tests/grade_exports.c $(LDFLAGS) $(LDLIBS) -o $@

build/lut-limits: $(CORE) $(HEADERS) tools/lut_limits.c
	@mkdir -p build
	$(CC) $(CPPFLAGS) $(CFLAGS) -DFILM_HOST_LUT_LIMITS $(CORE) tools/lut_limits.c $(LDFLAGS) $(LDLIBS) -o $@

build/ev-grid build/offline-scene: $(CORE) $(HEADERS) tools/offline_scene.c
	@mkdir -p build
	$(CC) $(CPPFLAGS) $(CFLAGS) $(CORE) tools/offline_scene.c $(LDFLAGS) $(LDLIBS) -o $@

build/filmscene: $(CORE) $(HEADERS) tools/raw_scene_host.c
	@mkdir -p build
	$(CC) $(CPPFLAGS) $(CFLAGS) $(CORE) tools/raw_scene_host.c $(LDFLAGS) $(LDLIBS) -o $@
build/raw-darkroom-test: $(CORE) $(HEADERS) tests/raw_darkroom.c
	@mkdir -p build
	$(CC) $(CPPFLAGS) $(CFLAGS) $(CORE) tests/raw_darkroom.c $(LDFLAGS) $(LDLIBS) -o $@
build/raw-app-test: $(CORE) $(HEADERS) tests/raw_app.c
	@mkdir -p build
	$(CC) $(CPPFLAGS) $(CFLAGS) $(CORE) tests/raw_app.c $(LDFLAGS) $(LDLIBS) -o $@
build/preview-texture-test: tests/preview_texture.c include/preview_texture.h
	@mkdir -p build
	$(CC) $(CPPFLAGS) $(CFLAGS) tests/preview_texture.c $(LDFLAGS) $(LDLIBS) -o $@
build/gpu-readback-axes-test: tests/gpu_readback_axes.c include/gpu_layout.h
	@mkdir -p build
	$(CC) $(CPPFLAGS) $(CFLAGS) tests/gpu_readback_axes.c $(LDFLAGS) $(LDLIBS) -o $@
build/ae-region-test: $(CORE) $(HEADERS) tests/ae_region.c
	@mkdir -p build
	$(CC) $(CPPFLAGS) $(CFLAGS) $(CORE) tests/ae_region.c $(LDFLAGS) $(LDLIBS) -o $@
build/gray-capture-test: $(CORE) $(HEADERS) tests/gray_capture.c
	@mkdir -p build
	$(CC) $(CPPFLAGS) $(CFLAGS) $(CORE) tests/gray_capture.c $(LDFLAGS) $(LDLIBS) -o $@
build/exposure-matrix-test: $(CORE) $(HEADERS) tests/exposure_matrix.c
	@mkdir -p build
	$(CC) $(CPPFLAGS) $(CFLAGS) $(CORE) tests/exposure_matrix.c $(LDFLAGS) $(LDLIBS) -o $@
test-raw-darkroom: build/filmscene build/filmraw build/raw-darkroom-test build/raw-app-test build/roll-preview-test build/gpu-pipeline-test build/exposure-matrix-test build/gray-capture-test build/ae-region-test build/gpu-readback-axes-test build/preview-texture-test
	python3 tools/camera_runtime_contract.py --check
	./build/exposure-matrix-test
	./build/gray-capture-test
	./build/ae-region-test
	./build/gpu-readback-axes-test
	./build/preview-texture-test
	python3 tests/gray_pair_report.py
	./build/raw-darkroom-test
	./build/raw-app-test
	./build/roll-preview-test
	./build/gpu-pipeline-test
	python3 tests/raw_darkroom_export.py
	python3 tests/display_chart_calibrate.py
	python3 tests/raw_scene_pipeline.py
	$(MAKE) test-darkroom-regression test-darkroom-engine

test-darkroom-regression: build/isp-replay build/scene-replay build/raw-darkroom-test
	python3 tests/darkroom_regression.py

test-darkroom-engine: build/film-darkroom
	python3 tests/darkroom_engine.py

build/unit: $(CORE) $(HEADERS) tests/unit.c
	@mkdir -p build
	$(CC) $(CPPFLAGS) $(CFLAGS) $(CORE) tests/unit.c $(LDFLAGS) $(LDLIBS) -o $@
build/hardware-exposure-test: $(CORE) $(HEADERS) tests/hardware_exposure.c
	@mkdir -p build
	$(CC) $(CPPFLAGS) $(CFLAGS) $(CORE) tests/hardware_exposure.c $(LDFLAGS) $(LDLIBS) -o $@
build/camera-exposure-boundary-test: $(CORE) $(HEADERS) source/platform/manual_exposure_3ds.c source/platform/camera_receive_3ds.c source/platform/raw_camera_3ds.c tests/camera_exposure_boundary.c tests/probe_shim/3ds.h
	@mkdir -p build
	$(CC) $(CPPFLAGS) $(CFLAGS) -Itests/probe_shim $(filter %.c,$^) $(LDFLAGS) $(LDLIBS) -o $@
build/hardware-transport-test: $(CORE) $(HEADERS) tests/hardware_transport.c
	@mkdir -p build
	$(CC) $(CPPFLAGS) $(CFLAGS) $(CORE) tests/hardware_transport.c $(LDFLAGS) $(LDLIBS) -o $@
build/darkroom-test: $(CORE) $(HEADERS) tests/darkroom.c
	@mkdir -p build
	$(CC) $(CPPFLAGS) $(CFLAGS) $(CORE) tests/darkroom.c $(LDFLAGS) $(LDLIBS) -o $@
build/wb-composition-test: $(CORE) $(HEADERS) tests/white_balance_composition.c
	@mkdir -p build
	$(CC) $(CPPFLAGS) $(CFLAGS) $(CORE) tests/white_balance_composition.c $(LDFLAGS) $(LDLIBS) -o $@
build/roll-test: $(CORE) $(HEADERS) tests/roll.c
	@mkdir -p build
	$(CC) $(CPPFLAGS) $(CFLAGS) $(CORE) tests/roll.c $(LDFLAGS) $(LDLIBS) -o $@
build/roll-preview-test: $(CORE) $(HEADERS) tests/roll_preview.c
	@mkdir -p build
	$(CC) $(CPPFLAGS) $(CFLAGS) $(CORE) tests/roll_preview.c $(LDFLAGS) $(LDLIBS) -o $@
build/gpu-pipeline-test: $(CORE) $(HEADERS) tests/gpu_pipeline.c
	@mkdir -p build
	$(CC) $(CPPFLAGS) $(CFLAGS) $(CORE) tests/gpu_pipeline.c $(LDFLAGS) $(LDLIBS) -o $@
test: build/lut-bake-test build/neutral-balance-test build/lut-adapter-test build/color-encoding-test build/standard-media-test host build/unit build/hardware-exposure-test build/camera-exposure-boundary-test build/hardware-transport-test build/darkroom-test build/wb-composition-test build/roll-test
	./build/neutral-balance-test
	./build/lut-bake-test
	./build/lut-adapter-test
	./build/color-encoding-test
	python3 tools/camera_runtime_contract.py --check
	python3 tests/camera_ui_package.py
	./build/hardware-exposure-test
	./build/camera-exposure-boundary-test
	./build/hardware-transport-test
	./build/unit
	./build/darkroom-test
	./build/wb-composition-test
	./build/roll-test
	./build/standard-media-test
	python3 tests/dng_interop.py
	python3 tests/integration.py
	python3 tests/lut_adapter.py
	python3 tests/neutral_balance.py
	python3 tests/simulator_http.py
	python3 tests/hardware_qa_report.py
sanitize:
	$(MAKE) clean
	$(MAKE) test CFLAGS="-O1 -g -std=c11 -Wall -Wextra -Wpedantic -fsanitize=address,undefined -fno-omit-frame-pointer -fno-pie" LDFLAGS="$(LDFLAGS) -fsanitize=address,undefined -no-pie"
test-native-integration:
	python3 tools/camera_runtime_contract.py --check
	python3 tests/native_integration.py
	python3 tests/native_gallery_audit.py
bench: host
	python3 tools/fixtures.py build/luts
	for size in 17 33 65; do ./build/filmctl bench build/luts/nonlinear$$size.cube || exit; done
3ds:
	$(MAKE) -f Makefile.3ds
clean:
	rm -rf build build-3ds Film3DS.3dsx Film3DS.elf Film3DS.smdh Film3DS.map

build/standard-media-test: $(CORE) $(HEADERS) tests/standard_media.c
	@mkdir -p build
	$(CC) $(CPPFLAGS) $(CFLAGS) $(CORE) tests/standard_media.c $(LDFLAGS) $(LDLIBS) -o $@
test-standard-media: build/standard-media-test
	./build/standard-media-test
	python3 tests/dng_interop.py
