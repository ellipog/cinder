VERSION := 48.0.11
PACKAGE := wasmtime-v$(VERSION)-x86_64-linux-c-api
SHA256 := e19c436df3926a5e7010fd2540e21e6d6d6e4542278bb4e8a332c8020844b8b6
WASMTIME := build/$(PACKAGE)
LIBS := -L build -L $(WASMTIME)/lib

.PHONY: app test demo demo-native libdir

app: build/runner build/cinder_accent.wasm

# cinder-core, the program inside every release (see dist).
CORE := build/standalone

NATIVE :=manifest.calx readme.calx native/arm64.calx native/assets.calx native/assets_locate.calx native/assets/cinder-icon.svg native/assets/cinder-icon.json native/assets/translate-icon.json native/assets/wallpaper-icon.json native/composer.calx native/composer_locate.calx native/config.calx native/discord.calx native/dispatch.calx native/dispatch_locate.calx native/elf.calx native/layout.calx native/macho.calx native/pe.calx native/hook.calx native/inject.calx native/locate.calx native/media.calx native/media_clip.calx native/media_dbus.calx native/media_dialog.calx native/media_image.calx native/media_locate.calx native/media_target.calx native/menu_locate.calx native/plan.calx native/settings.calx native/settings_art.calx native/settings_kit.calx native/settings_locate.calx native/settings_model.calx native/settings_pages.calx native/setting_values.calx native/sidebar.calx native/tile_art.calx native/store_page.calx native/theme.calx native/theme_file.calx native/theme_locate.calx native/video.calx native/video_locate.calx native/video_codecs.calx native/video_send.calx native/video_send_locate.calx native/ui_locate.calx native/ui_mount.calx native/ui_render.calx native/ui_settings.calx native/ui_state.calx native/ui_tree.calx native/ui_views.calx native/views.calx native/views_locate.calx native/views_spec.calx native/x86.calx

NATIVE += $(wildcard native/assets/*.png) native/assets/translate-on.json
build/native/libcinder_native.a: $(NATIVE)
	mkdir -p build/native
	calx build --staticlib --release --cpu x86-64 -o $@ native/inject.calx

build/native/libcinder.so: native/preload.c native/exports.map build/native/libcinder_native.a build/libcinder_app.a build/libcinder_host.a build/libcinder_wasm.a build/libcinder_native_rt.a build/libcinder_ui.a build/libcinder_theme_rt.a build/libcinder_views.a build/libcinder_video.a build/libcinder_audio.a build/libcinder_net.a build/libcinder_experiments.a build/libcinder_panic.a
	$(CC) -O2 -Wall -Wextra -shared -fPIC -o $@ native/preload.c -Wl,--whole-archive build/native/libcinder_native.a -Wl,--no-whole-archive build/libcinder_host.a build/libcinder_wasm.a build/libcinder_native_rt.a build/libcinder_ui.a build/libcinder_theme_rt.a build/libcinder_views.a build/libcinder_video.a build/libcinder_app.a build/libcinder_audio.a build/libcinder_net.a build/libcinder_experiments.a build/libcinder_panic.a -Wl,--version-script=native/exports.map -ldl -lpthread -lm

$(CORE)/cinder: core.calx desktop.calx manifest.calx phoenix.calx $(NATIVE) | build
	mkdir -p $(CORE)
	calx build --release --cpu x86-64 -o $@ $<

$(WASMTIME)/LICENSE: $(WASMTIME)/lib/libwasmtime.so
	echo "$(SHA256)  $(WASMTIME).tar.xz" | sha256sum -c -
	tar -xf $(WASMTIME).tar.xz -C build $(PACKAGE)/LICENSE

libdir:
	@echo "$(CURDIR)/$(WASMTIME)/lib"

build/runner: runner.calx manifest.calx sdk.calx build/libcinder_bridge.a
	calx build $(LIBS) -o $@ $<

test: app build/cinder_accent.so build/limits.wasm build/imports.wasm
	calx fmt --check core.calx desktop.calx manifest.calx migration.calx phoenix.calx runner.calx sdk.calx examples plugins tests
	calx test phoenix.calx
	CINDER_LIB="$(CURDIR)/$(WASMTIME)/lib" calx test desktop.calx
	calx test $(LIBS) runner.calx

demo: build/libcinder_bridge.a build/cinder_accent.wasm
	calx run $(LIBS) runner.calx -- examples/cinder_accent.toml build/cinder_accent.wasm --grant-dark

demo-native: build/libcinder_bridge.a build/cinder_accent.so
	calx run $(LIBS) runner.calx -- examples/cinder_accent.toml "$(CURDIR)/build/cinder_accent.so" --grant-light --trust-native

build:
	mkdir -p build

$(WASMTIME)/lib/libwasmtime.so: | build
	curl -fLsS https://github.com/bytecodealliance/wasmtime/releases/download/v$(VERSION)/$(PACKAGE).tar.xz -o build/$(PACKAGE).tar.xz
	echo "$(SHA256)  build/$(PACKAGE).tar.xz" | sha256sum -c -
	tar -xf build/$(PACKAGE).tar.xz -C build $(PACKAGE)/include $(PACKAGE)/lib/libwasmtime.so

build/libcinder_bridge.a: wasmtime_bridge.c $(WASMTIME)/lib/libwasmtime.so
	$(CC) -std=c11 -O2 -Wall -Wextra -Werror -I$(WASMTIME)/include -c $< -o build/wasmtime_bridge.o
	$(AR) rcs $@ build/wasmtime_bridge.o

build/cinder_accent.wasm: examples/cinder_accent.calx sdk.calx | build
	calx build --target wasm32 -o $@ $<

build/cinder_accent.so: examples/cinder_accent.calx sdk.calx | build
	calx build --cdylib -o $@ $<

build/%.wasm: tests/%.calx | build
	calx build --target wasm32 -o $@ $<

# Menu plugins (ABI 2).
.PHONY: test-plugins
PLUGIN_TEST := build/plugin-test

app: build/relative_time.wasm
test: test-plugins
$(CORE)/cinder: sdk.calx native/config.calx
build/menu_cases.wasm: sdk.calx

build/relative_time.wasm: examples/relative_time.calx sdk.calx | build
	calx build --target wasm32 -o $@ $<

# A debug cinder-core with the bundled layout, for tests/plugin_action.calx.
$(PLUGIN_TEST)/cinder: core.calx desktop.calx manifest.calx phoenix.calx sdk.calx $(NATIVE) build/runner
	mkdir -p $(PLUGIN_TEST)/build
	calx build -o $@ $<
	install -m755 build/runner $(PLUGIN_TEST)/build/runner
	ln -sf "$(CURDIR)/$(WASMTIME)/lib/libwasmtime.so" $(PLUGIN_TEST)/build/libwasmtime.so

test-plugins: $(PLUGIN_TEST)/cinder build/relative_time.wasm build/menu_cases.wasm
	calx test manifest.calx
	calx test sdk.calx
	calx test tests/plugin_action.calx

# Plugin store: the client in cinder-core and the registry server.
.PHONY: test-registry
STORE := store.calx registry/protocol.calx readme.calx release.calx
$(CORE)/cinder $(PLUGIN_TEST)/cinder: $(STORE)

build/cinder-registry: registry/server.calx registry/protocol.calx registry/page.calx native/share_link.calx native/tile_art.calx manifest.calx readme.calx | build
	calx build --release --cpu x86-64 -o $@ $<

# Plugin READMEs: the Markdown parser, image checks and the registry's README rules.
.PHONY: test-readme
test: test-readme
test-readme:
	calx fmt --check readme.calx
	calx test readme.calx
	calx test registry/protocol.calx

# Share links (cinder.moe/p/NAME): reading them from messages, the card in
# chat, and the page the registry serves behind them.
build/native/libcinder_native.a: native/share_link.calx native/share_chat.calx native/share_card.calx
.PHONY: test-share
test: test-share
test-share: build/libcinder_host.a
	calx fmt --check native/share_link.calx native/share_chat.calx native/share_card.calx registry/page.calx
	calx test native/share_link.calx
	calx test native/share_chat.calx
	calx test registry/page.calx
	rm -rf -- "$(CURDIR)/build/share-test"
	mkdir -p "$(CURDIR)/build/share-test"
	CINDER_CONFIG="$(CURDIR)/build/share-test" calx test -L build native/share_card.calx

# Needs bwrap and prlimit. CINDER_TEST_GITHUB=1 adds one import from codeload.github.com.
test-registry: build/cinder-registry $(PLUGIN_TEST)/cinder
	calx fmt --check store.calx release.calx registry examples/plugins tests/registry.calx tests/store_native
	calx test registry/protocol.calx
	calx test tests/registry.calx

# Link preview cards and site icons from brand/og.html. Needs chromium and magick.
.PHONY: og
SHOT := chromium --headless=new --disable-gpu --hide-scrollbars --force-device-scale-factor=1 --virtual-time-budget=3000
OG_PAGE := file://$(CURDIR)/brand/og.html
og: | build
	$(SHOT) --window-size=1200,630 --screenshot=$(CURDIR)/site/og.png $(OG_PAGE)
	$(SHOT) --window-size=1280,640 --screenshot=$(CURDIR)/brand/github-social.png $(OG_PAGE)
	$(SHOT) --window-size=180,180 --screenshot=$(CURDIR)/site/apple-touch-icon.png "$(OG_PAGE)#icon"
	$(SHOT) --window-size=256,256 --screenshot=$(CURDIR)/build/og-icon.png "$(OG_PAGE)#icon"
	magick $(CURDIR)/build/og-icon.png -define icon:auto-resize=48,32,16 $(CURDIR)/site/favicon.ico

# One-file release: the stripped program with its payload appended (tools/pack.calx).
.PHONY: dist test-install
CINDER_VERSION ?= dev
CLI := cli.calx gui.calx migration.calx release.calx platform.calx platform/paths.calx platform/linux.calx platform/windows.calx platform/win32.calx platform/macos.calx native/macho_patch.calx setup.calx
DIST := build/dist
DIST_NAME ?= cinder-linux-x86_64
PAYLOAD := libcinder.so sdk.calx build/runner build/libwasmtime.so build/cinder_accent.wasm examples/cinder_accent.toml cinder.svg LICENSE Wasmtime-LICENSE
PAYLOAD_INPUTS := build/native/libcinder.so sdk.calx build/runner build/cinder_accent.wasm $(WASMTIME)/LICENSE examples/cinder_accent.toml brand/cinder-logo.svg LICENSE tools/pack.calx
INSTALL_TEST := build/install-test
WINDOW := window.calx $(wildcard window/*.calx window/*.ttf window/*.alpha) brand/CinderCut.ttf
$(CORE)/cinder $(PLUGIN_TEST)/cinder: $(CLI) $(WINDOW)
app: $(PLUGIN_TEST)/cinder

# $(call stage,DIR) lays the payload out in DIR as a release folder.
define stage
install -Dm644 build/native/libcinder.so $(1)/libcinder.so
install -Dm755 build/runner $(1)/build/runner
install -Dm644 $(WASMTIME)/lib/libwasmtime.so $(1)/build/libwasmtime.so
install -Dm644 build/cinder_accent.wasm $(1)/build/cinder_accent.wasm
install -Dm644 examples/cinder_accent.toml $(1)/examples/cinder_accent.toml
install -Dm644 brand/cinder-logo.svg $(1)/cinder.svg
install -Dm644 sdk.calx $(1)/sdk.calx
install -Dm644 LICENSE $(1)/LICENSE
install -Dm644 $(WASMTIME)/LICENSE $(1)/Wasmtime-LICENSE
endef

# Repacked on every run, so CINDER_VERSION always takes effect.
dist:
	CINDER_VERSION=$(CINDER_VERSION) DIST_NAME=$(DIST_NAME) calx run tools/build_dist.calx

# Two packed debug builds with test versions, for tests/install.calx.
$(INSTALL_TEST)/v1/$(DIST_NAME) $(INSTALL_TEST)/v2/$(DIST_NAME) &: $(PLUGIN_TEST)/cinder $(PAYLOAD_INPUTS)
	$(call stage,$(INSTALL_TEST)/stage)
	calx run tools/pack.calx -- $(INSTALL_TEST)/v1/$(DIST_NAME) $(PLUGIN_TEST)/cinder 1.0.0-test 0 $(INSTALL_TEST)/stage $(PAYLOAD)
	calx run tools/pack.calx -- $(INSTALL_TEST)/v2/$(DIST_NAME) $(PLUGIN_TEST)/cinder 1.0.1-test 0 $(INSTALL_TEST)/stage $(PAYLOAD)

$(INSTALL_TEST)/pgrep: tests/fixture_pgrep.calx
	mkdir -p $(INSTALL_TEST)
	calx build -o $@ $<

test: test-install
test-install: $(INSTALL_TEST)/v1/$(DIST_NAME) $(INSTALL_TEST)/v2/$(DIST_NAME) $(INSTALL_TEST)/pgrep
	calx fmt --check $(CLI) window.calx window platform native/win tests/win tools/pack.calx tools/build_dist.calx tools/subset_font.calx tools/logo_mask.calx tests/install.calx
	calx test migration.calx
	calx test release.calx
	calx test setup.calx
	calx test platform/linux.calx
	calx test platform/win32.calx
	calx test platform/macos.calx
	calx test native/macho_patch.calx
	calx test window.calx
	calx test window/canvas.calx
	calx test tests/install.calx

# Windows: cinder.exe and the cinder.dll it loads into Phoenix. Calx doesn't
# cross-compile, so run these on Windows.
.PHONY: windows test-windows
WIN := build/windows

windows:
	mkdir -p $(WIN)
	calx build --cdylib --release -o $(WIN)/cinder.dll native/win/cinder_dll.calx
	calx build --release -o $(WIN)/cinder.exe core.calx

test-windows: windows
	calx build -o $(WIN)/fake_discord.exe tests/win/fake_discord.calx
	calx build -o $(WIN)/run_with_cinder.exe tests/win/run_with_cinder.calx
	calx test platform/win32.calx
	calx run tests/win/launch.calx -- $(WIN) $(WIN)/launch-test

# Plugin host (docs/plugins/host.md). The bus's C core: every program or test
# that imports native.bus links it, so pass `-L build` and depend on it.
build/native/libcinder_native.a: native/bus.calx
# The plugin UI's state cell (native/ui_core.c).
build/libcinder_ui.a: native/ui_core.c | build
	$(CC) -std=c11 -O2 -Wall -Wextra -Werror -fPIC -c $< -o build/ui_core.o
	$(AR) rcs $@ build/ui_core.o
# The views state cell and stub memory (native/views_rt.c). Slot swaps go
# through libcinder's patch helper in native/native_plugins_rt.c.
build/libcinder_views.a: native/views_rt.c | build
	$(CC) -std=c11 -O2 -Wall -Wextra -Werror -fPIC -c $< -o build/views_rt.o
	$(AR) rcs $@ build/views_rt.o

.PHONY: test-views
test: test-views
test-views: build/libcinder_host.a build/libcinder_wasm.a build/libcinder_native_rt.a build/libcinder_ui.a build/libcinder_theme_rt.a build/libcinder_views.a build/libcinder_net.a
	calx fmt --check native/views.calx native/views_locate.calx native/views_spec.calx
	calx test -L build native/views.calx
	calx test native/views_locate.calx
	calx test native/views_spec.calx

# The plugin UI's test plugin, run in the plugin host outside Discord
# (tests/ui_e2e.calx).
build/ui_mounts.wasm: examples/plugins/ui_mounts/plugin.calx sdk.calx | build
	calx build --target wasm32 -o $@ $<

.PHONY: test-ui
test: test-ui
test-ui: build/ui_mounts.wasm build/libcinder_host.a build/libcinder_wasm.a build/libcinder_native_rt.a build/libcinder_ui.a build/libcinder_app_test.a
	rm -rf -- "$(CURDIR)/build/test-ui"
	mkdir -p "$(CURDIR)/build/test-ui"
	CINDER_CONFIG="$(CURDIR)/build/test-ui" CINDER_WASMTIME="$(CURDIR)/$(WASMTIME)/lib/libwasmtime.so" calx test -L build tests/ui_e2e.calx
	calx test native/ui_render.calx
	calx test native/ui_state.calx
	calx test native/ui_tree.calx
	calx test -L build native/discord_test.calx
	calx fmt --check native/message_show.calx native/message_show_test.calx
	calx test -L build native/message_show_test.calx

# messages.show (native/message_show.calx), which ui_mount draws on.
build/native/libcinder_native.a: native/message_show.calx

build/libcinder_host.a: native/host_core.c | build
	$(CC) -std=c11 -O2 -Wall -Wextra -Werror -fPIC -c $< -o build/host_core.o
	$(AR) rcs $@ build/host_core.o
# The theme's state pointer and atomics (native/theme.calx). Tests of
# native/theme.calx link it too, with `-L build`.
build/libcinder_theme_rt.a: native/theme_rt.c | build
	$(CC) -std=c11 -O2 -Wall -Wextra -Werror -fPIC -c $< -o build/theme_rt.o
	$(AR) rcs $@ build/theme_rt.o

.PHONY: test-theme
test: test-theme
test-theme: build/libcinder_host.a build/libcinder_theme_rt.a
	calx test native/theme_file.calx
	calx test -L build native/theme.calx

# Cinder's settings pages: their art, what they show, and the store's side.
# native/store_page.calx links what libcinder.so does.
SETTINGS := native/setting_values.calx native/settings.calx native/settings_art.calx native/tile_art.calx native/settings_kit.calx native/settings_locate.calx native/settings_model.calx native/settings_pages.calx native/store_page.calx
.PHONY: test-settings
test: test-settings
test-settings: build/native/libcinder.so build/libcinder_app.a build/libcinder_views.a
	calx fmt --check $(SETTINGS)
	calx test native/settings_art.calx
	calx test native/tile_art.calx
	calx test native/setting_values.calx
	calx test native/settings_model.calx
	calx test native/settings_pages.calx
	calx test -L build native/store_page.calx
# The in-process WebAssembly host's side of the bridge. It opens Wasmtime
# with dlopen, so it needs only the headers.
build/libcinder_wasm.a: wasmtime_bridge.c $(WASMTIME)/lib/libwasmtime.so
	$(CC) -std=c11 -O2 -Wall -Wextra -Werror -fPIC -DCINDER_WASMTIME_DLOPEN -I$(WASMTIME)/include -c $< -o build/wasm_host.o
	$(AR) rcs $@ build/wasm_host.o
build/native/libcinder_native.a: native/host.calx native/host_perms.calx native/host_wasm.calx

# The host's test plugin, and the host end to end with it in an empty config.
build/host_demo.wasm: examples/plugins/host_demo/plugin.calx sdk.calx | build
	calx build --target wasm32 -o $@ $<

.PHONY: test-host
test: test-host
test-host: build/libcinder_host.a build/libcinder_wasm.a build/libcinder_native_rt.a build/host_demo.wasm
	calx fmt --check native/bus.calx native/host.calx native/host_perms.calx native/host_wasm.calx examples/plugins/host_demo tests/host_e2e.calx tests/host_async_e2e.calx
	calx test -L build native/bus.calx
	calx test native/host_perms.calx
	calx test -L build native/host.calx
	rm -rf -- "$(CURDIR)/build/host-test"
	mkdir -p "$(CURDIR)/build/host-test"
	CINDER_CONFIG="$(CURDIR)/build/host-test" CINDER_WASMTIME="$(CURDIR)/$(WASMTIME)/lib/libwasmtime.so" calx test -L build tests/host_e2e.calx
	rm -rf -- "$(CURDIR)/build/host-async-test"
	mkdir -p "$(CURDIR)/build/host-async-test"
	CINDER_CONFIG="$(CURDIR)/build/host-async-test" CINDER_WASMTIME="$(CURDIR)/$(WASMTIME)/lib/libwasmtime.so" calx test -L build tests/host_async_e2e.calx

# Media (docs/plugins/media.md): its unit tests, then the Save image example
# end to end in the host. That part downloads Discord's default avatar, so
# test-media needs the internet and isn't part of `make test`.
build/save_image.wasm: examples/plugins/save_image/plugin.calx sdk.calx | build
	calx build --target wasm32 -o $@ $<

.PHONY: test-media
test-media: build/libcinder_host.a build/libcinder_wasm.a build/libcinder_native_rt.a build/save_image.wasm
	calx fmt --check native/media.calx native/media_clip.calx native/media_dbus.calx native/media_dialog.calx native/media_image.calx native/media_locate.calx native/media_target.calx examples/plugins/save_image tests/media_e2e.calx
	CINDER_DISCORD_API=http://127.0.0.1/api/v9 calx test -L build native/media.calx
	calx test native/media_clip.calx
	calx test native/media_dbus.calx
	calx test native/media_dialog.calx
	calx test native/media_image.calx
	calx test native/media_target.calx
	rm -rf -- "$(CURDIR)/build/media-test"
	mkdir -p "$(CURDIR)/build/media-test/config" "$(CURDIR)/build/media-test/downloads"
	CINDER_CONFIG="$(CURDIR)/build/media-test/config" XDG_DOWNLOAD_DIR="$(CURDIR)/build/media-test/downloads" CINDER_WASMTIME="$(CURDIR)/$(WASMTIME)/lib/libwasmtime.so" calx test -L build tests/media_e2e.calx

# Voice messages and audio (docs/plugins/voice.md): the unit tests, the
# frame tap against a fake PipeWire, PulseAudio and media engine, then the
# Voice messages example end to end in the host, which needs ffmpeg.
# test-voice-capture records through a private PipeWire server, so it
# needs pipewire and isn't part of `make test`.
VOICE := native/audio.calx native/audio_locate.calx native/voice.calx native/voice_device.calx native/voice_encode.calx native/voice_record.calx
build/native/libcinder_native.a: $(VOICE)
# The tap patches through libcinder's one patch helper, so its archive
# carries native_plugins_rt.o too: what links cinder_audio needn't name
# cinder_native_rt, and a link that has both takes one copy.
build/libcinder_audio.a: native/audio_core.c build/libcinder_native_rt.a | build
	$(CC) -std=c11 -O2 -Wall -Wextra -Werror -fPIC -c $< -o build/audio_core.o
	$(AR) rcs $@ build/audio_core.o build/native_plugins_rt.o
build/voice_messages.wasm: examples/plugins/voice_messages/plugin.calx sdk.calx | build
	calx build --target wasm32 -o $@ $<

.PHONY: test-voice test-voice-capture
test: test-voice
test-voice: build/libcinder_audio.a build/libcinder_host.a build/libcinder_wasm.a build/libcinder_native_rt.a build/voice_messages.wasm
	calx fmt --check $(VOICE) examples/plugins/voice_messages tests/audio_hooks.calx tests/audio_tap.calx tests/voice_capture.calx tests/voice_e2e.calx
	calx test native/voice_encode.calx
	calx test -L build native/voice_device.calx
	calx test -L build native/voice_record.calx
	calx test -L build native/voice.calx
	calx test -L build native/audio.calx
	calx test native/audio_locate.calx
	calx test examples/plugins/voice_messages/plugin.calx
	rm -rf -- "$(CURDIR)/build/audio-tap"
	mkdir -p "$(CURDIR)/build/audio-tap"
	calx run -L build tests/audio_tap.calx -- "$(CURDIR)/build/audio-tap"
	calx run -L build tests/audio_hooks.calx -- "$(CURDIR)/build/audio-tap"
	rm -rf -- "$(CURDIR)/build/voice-test"
	mkdir -p "$(CURDIR)/build/voice-test"
	CINDER_DISCORD_API=http://127.0.0.1/api/v9 CINDER_CONFIG="$(CURDIR)/build/voice-test" CINDER_WASMTIME="$(CURDIR)/$(WASMTIME)/lib/libwasmtime.so" calx test -L build tests/voice_e2e.calx
test-voice-capture:
	rm -rf -- "$(CURDIR)/build/voice-capture"
	mkdir -p "$(CURDIR)/build/voice-capture"
	calx run tests/voice_capture.calx -- "$(CURDIR)/build/voice-capture"

# Discord's idle-call check and the Keep Calls Going plugin
# (plugins/keep_calls, docs/plugins/voice.md): the unit tests, the
# hook on a stand-in for the check, then the plugin end to end in the host.
CALLS := native/call_idle.calx native/call_idle_locate.calx
build/native/libcinder_native.a: $(CALLS)
build/keep_calls.wasm: plugins/keep_calls/plugin.calx sdk.calx | build
	calx build --target wasm32 -o $@ $<

.PHONY: test-keep-calls
test: test-keep-calls
test-keep-calls: build/libcinder_host.a build/libcinder_wasm.a build/libcinder_native_rt.a build/keep_calls.wasm
	calx fmt --check $(CALLS) plugins/keep_calls tests/call_idle_hooks.calx tests/keep_calls_e2e.calx
	calx test native/call_idle_locate.calx
	calx test -L build native/call_idle.calx
	calx test plugins/keep_calls/plugin.calx
	rm -rf -- "$(CURDIR)/build/call-idle"
	mkdir -p "$(CURDIR)/build/call-idle"
	calx run -L build tests/call_idle_hooks.calx -- "$(CURDIR)/build/call-idle"
	rm -rf -- "$(CURDIR)/build/keep-calls-test"
	mkdir -p "$(CURDIR)/build/keep-calls-test"
	CINDER_CONFIG="$(CURDIR)/build/keep-calls-test" CINDER_WASMTIME="$(CURDIR)/$(WASMTIME)/lib/libwasmtime.so" calx test -L build tests/keep_calls_e2e.calx

# The Translate example (examples/plugins/translate): its unit tests, then
# the plugin end to end in the host against a fake LibreTranslate.
build/translate.wasm: examples/plugins/translate/plugin.calx sdk.calx | build
	calx build --target wasm32 -o $@ $<

.PHONY: test-translate
test: test-translate
test-translate: build/libcinder_host.a build/libcinder_wasm.a build/libcinder_native_rt.a build/translate.wasm
	calx fmt --check examples/plugins/translate tests/translate_e2e.calx
	calx test examples/plugins/translate/plugin.calx
	rm -rf -- "$(CURDIR)/build/translate-test"
	mkdir -p "$(CURDIR)/build/translate-test"
	CINDER_CONFIG="$(CURDIR)/build/translate-test" CINDER_WASMTIME="$(CURDIR)/$(WASMTIME)/lib/libwasmtime.so" calx test -L build tests/translate_e2e.calx

# The phx tool and the Phoenix atlas (docs/plugins/devtools.md). Rerun
# `make atlas` for each new Phoenix build; PHOENIX picks another binary.
.PHONY: atlas
PHOENIX ?= $(shell ls -1t $(HOME)/.config/discord/phoenix-*/bin/discord-phoenix 2>/dev/null | head -n 1)

build/phx: tools/phx.calx tools/atlas.calx $(wildcard native/*.calx) | build
	calx build --release -o $@ $<

atlas: build/phx
	build/phx "$(PHOENIX)" atlas docs/plugins/atlas

# Dev mode and the inspector (docs/plugins/devtools.md).
build/native/libcinder_native.a: native/inspect.calx native/inspect_dev.calx native/inspect_files.calx
build/cinder-dev: tools/dev.calx native/config.calx native/inspect_files.calx | build
	calx build --release -o $@ $<

.PHONY: test-devtools
test-devtools: build/libcinder_host.a
	calx fmt --check tools/phx.calx tools/atlas.calx tools/dev.calx native/inspect.calx native/inspect_dev.calx native/inspect_files.calx
	calx test -L build native/inspect.calx
	calx test -L build native/inspect_dev.calx

# Native plugins (docs/plugins/native.md): the loader, its C part, and the
# example native plugins, each a Calx cdylib built against sdk_native.calx.
NATIVE_PLUGINS := native/native_plugins.calx native/native_plugins_abi.calx
build/native/libcinder_native.a: $(NATIVE_PLUGINS)
build/libcinder_native_rt.a: native/native_plugins_rt.c | build
	$(CC) -std=c11 -O2 -Wall -Wextra -Werror -fPIC -c $< -o build/native_plugins_rt.o
	$(AR) rcs $@ build/native_plugins_rt.o
build/plugins/%.so: examples/plugins/%/plugin.calx sdk_native.calx $(NATIVE_PLUGINS) | build
	mkdir -p build/plugins
	calx build --cdylib --release -o $@ $<
# The plugin native_plugins.calx's fixture_plugin test loads.
build/native_fixture.so: tests/native_fixture.calx sdk_native.calx $(NATIVE_PLUGINS) build/libcinder_native_rt.a | build
	calx build --cdylib -L build -l cinder_native_rt -o $@ $<

.PHONY: test-native
test: test-native
test-native: build/libcinder_host.a build/libcinder_native_rt.a build/native_fixture.so
	calx fmt --check sdk_native.calx native/native_plugins.calx native/native_plugins_abi.calx tests/native_fixture.calx
	calx test -L build native/native_plugins.calx
	calx test -L build -l cinder_native_rt sdk_native.calx

# The media_codecs example's GStreamer elements are C, built against
# GStreamer's headers (gst-plugins-base); they open every library they call
# at run time. build/media_codecs_test.so carries libcinder's helpers for
# loading outside Discord, and build/gst/libgstcinderaac.so and
# build/gst/libgstcinderh265.so are the elements as GStreamer plugin files.
# test-media-codecs needs ffmpeg with libx265 and GStreamer's base, good and
# bad plugins and tools, so it isn't part of `make test`. Its GStreamer sees
# only the system plugins in CODECS_GST, so no other decoder can be picked.
CODECS_DIR = plugins/media_codecs
CODECS_C = $(CODECS_DIR)/codecs.c $(CODECS_DIR)/aac.c $(CODECS_DIR)/h265.c
CODECS_CFLAGS = -std=c11 -O2 -Wall -Wextra -Werror -fPIC $(shell pkg-config --cflags gstreamer-audio-1.0 gstreamer-video-1.0)
CODECS_GST = coreelements app typefindfunctions playback isomp4 audioparsers audioconvert wavenc videoparsersbad videoconvertscale
CODECS_TEST = $(CURDIR)/build/codecs-test
CODECS_ENV = CODECS_TEST_DIR="$(CODECS_TEST)" CODECS_GST_PLUGINS="$(CURDIR)/build/gst" GST_REGISTRY_1_0="$(CODECS_TEST)/registry.bin" GST_PLUGIN_SYSTEM_PATH_1_0="$(CODECS_TEST)/system" GST_PLUGIN_PATH_1_0=
build/media_codecs/%.o: $(CODECS_DIR)/%.c $(CODECS_DIR)/codecs.h | build
	mkdir -p build/media_codecs
	$(CC) $(CODECS_CFLAGS) -c $< -o $@
build/libmedia_codecs.a: build/media_codecs/codecs.o build/media_codecs/aac.o build/media_codecs/h265.o
	rm -f -- "$(CURDIR)/$@"
	$(AR) rcs $@ $^
build/plugins/media_codecs.so: $(CODECS_DIR)/plugin.calx sdk_native.calx $(NATIVE_PLUGINS) build/libmedia_codecs.a | build
	mkdir -p build/plugins
	calx build --cdylib --release -L build -o $@ $<
build/media_codecs_test.so: $(CODECS_DIR)/plugin.calx sdk_native.calx $(NATIVE_PLUGINS) build/libmedia_codecs.a build/libcinder_native_rt.a | build
	calx build --cdylib -L build -l cinder_native_rt -o $@ $<
build/gst/libgstcinderaac.so: $(CODECS_C) $(CODECS_DIR)/codecs.h | build
	mkdir -p build/gst
	$(CC) $(CODECS_CFLAGS) -DCINDER_CODECS_STANDALONE_AAC -shared -o $@ $(CODECS_C) -ldl -lpthread
build/gst/libgstcinderh265.so: $(CODECS_C) $(CODECS_DIR)/codecs.h | build
	mkdir -p build/gst
	$(CC) $(CODECS_CFLAGS) -DCINDER_CODECS_STANDALONE_H265 -shared -o $@ $(CODECS_C) -ldl -lpthread

.PHONY: test-media-codecs
test-media-codecs: build/libcinder_host.a build/libcinder_native_rt.a build/media_codecs_test.so build/gst/libgstcinderaac.so build/gst/libgstcinderh265.so
	calx fmt --check $(CODECS_DIR)/plugin.calx tests/media_codecs_e2e.calx tests/media_codecs_h265.calx tests/media_codecs_late.calx
	rm -rf -- "$(CODECS_TEST)"
	mkdir -p "$(CODECS_TEST)/config" "$(CODECS_TEST)/h265" "$(CODECS_TEST)/late" "$(CODECS_TEST)/system"
	d="$$(pkg-config --variable=pluginsdir gstreamer-1.0)"; for p in $(CODECS_GST); do test -e "$$d/libgst$$p.so" || { echo "test-media-codecs needs GStreamer's $$p plugin"; exit 1; }; ln -s "$$d/libgst$$p.so" "$(CODECS_TEST)/system/"; done
	$(CODECS_ENV) CINDER_CONFIG="$(CODECS_TEST)/config" calx test -L build tests/media_codecs_e2e.calx
	$(CODECS_ENV) CINDER_CONFIG="$(CODECS_TEST)/h265" calx test -L build tests/media_codecs_h265.calx
	$(CODECS_ENV) CINDER_CONFIG="$(CODECS_TEST)/late" calx test -L build tests/media_codecs_late.calx

# screen_share's C, which captures with Hyprland and sends with PipeWire. It
# needs the headers of wayland-client and libpipewire-0.3, and opens both
# libraries at run time. SHARE_SAN adds sanitizer flags.
SHARE_DIR = plugins/screen_share
SHARE_OBJ = $(patsubst $(SHARE_DIR)/%.c,build/screen_share/%.o,$(wildcard $(SHARE_DIR)/*.c $(SHARE_DIR)/protocol/*.c))
SHARE_CFLAGS = -std=c11 -O2 -Wall -Wextra -Werror -fPIC $(shell pkg-config --cflags wayland-client libpipewire-0.3) $(SHARE_SAN)
build/screen_share/%.o: $(SHARE_DIR)/%.c $(wildcard $(SHARE_DIR)/*.h $(SHARE_DIR)/protocol/*.h) | build
	mkdir -p $(dir $@)
	$(CC) $(SHARE_CFLAGS) -c $< -o $@
build/libscreen_share.a: $(SHARE_OBJ)
	rm -f -- "$(CURDIR)/$@"
	$(AR) rcs $@ $^
build/plugins/screen_share.so: $(wildcard $(SHARE_DIR)/*.calx) sdk_native.calx $(NATIVE_PLUGINS) build/libscreen_share.a | build
	mkdir -p build/plugins
	calx build --cdylib --release -L build -o $@ $(SHARE_DIR)/plugin.calx

# Shares a window or screen of the running Hyprland through the plugin's
# stand-in for the session bus, without Discord:
#     build/screen_share_live window ADDRESS SECONDS
build/screen_share_live: tests/screen_share_live.calx $(wildcard $(SHARE_DIR)/*.calx) sdk_native.calx $(NATIVE_PLUGINS) build/libscreen_share.a build/libcinder_native_rt.a | build
	calx build -L build -l cinder_native_rt -o $@ $<

# The unit tests, then the plugin built from what its [build] table names,
# with the store's flags (native_script in registry/protocol.calx).
SHARE_STORE = $(CURDIR)/build/screen_share_store
.PHONY: test-screen-share
test-screen-share: build/libscreen_share.a build/libcinder_native_rt.a build/screen_share_live
	calx fmt --check $(SHARE_DIR) tests/screen_share_live.calx
	for m in apps capture hyprland portal; do calx test -L build -l cinder_native_rt $(SHARE_DIR)/$$m.calx || exit 1; done
	rm -rf -- "$(SHARE_STORE)"
	mkdir -p "$(SHARE_STORE)"
	set -eu; i=0; for c in $$(sed -n 's/^c = \[\(.*\)\]$$/\1/p' $(SHARE_DIR)/plugin.toml | tr -d '",'); do clang -std=c11 -O2 -fPIC -Wall -Werror $$(pkg-config --cflags wayland-client libpipewire-0.3) -c "$(SHARE_DIR)/$$c" -o "$(SHARE_STORE)/$$i.o"; i=$$((i + 1)); done
	$(AR) rcs "$(SHARE_STORE)/libscreen_share.a" "$(SHARE_STORE)"/*.o
	calx build --cdylib --release --cpu x86-64 -L "$(SHARE_STORE)" -o "$(SHARE_STORE)/plugin.so" $(SHARE_DIR)/plugin.calx

# Start-up: hooks come out again when the hook arena can't be made
# executable (native/hook.calx), and libcinder's panic hook
# (native/panic_rt.c) on a real panic in a Calx library.
build/libcinder_panic.a: native/panic_rt.c | build
	$(CC) -std=c11 -O2 -Wall -Wextra -Werror -fPIC -c $< -o build/panic_rt.o
	$(AR) rcs $@ build/panic_rt.o
build/panic_lib.a: tests/panic_lib.calx | build
	calx build --staticlib -o $@ $<
build/panic_host: tests/panic_host.c build/panic_lib.a build/libcinder_panic.a
	$(CC) -std=c11 -O2 -Wall -Wextra -Werror -o $@ tests/panic_host.c build/panic_lib.a build/libcinder_panic.a -ldl -lpthread -lm

.PHONY: test-start
test: test-start
test-start: build/panic_host
	calx fmt --check native/hook.calx tests/panic_lib.calx
	calx test native/hook.calx
	rm -rf -- "$(CURDIR)/build/panic-test"
	mkdir -p "$(CURDIR)/build/panic-test"
	build/panic_host "$(CURDIR)/build/panic-test"

# App (docs/plugins/app.md): navigation, keyboard shortcuts, the window,
# links and notifications, and the C cell that keeps the area's state.
APP := native/app.calx native/app_locate.calx native/app_os.calx native/keys.calx native/nav.calx
build/native/libcinder_native.a: $(APP)
build/libcinder_app.a: native/app_core.c | build
	$(CC) -std=c11 -O2 -Wall -Wextra -Werror -fPIC -c $< -o build/app_core.o
	$(AR) rcs $@ build/app_core.o
# What preload.c gives libcinder.so, for native/app_test.calx alone.
build/libcinder_app_test.a: native/app_test.c | build
	$(CC) -std=c11 -O2 -Wall -Wextra -Werror -fPIC -c $< -o build/app_test.o
	$(AR) rcs $@ build/app_test.o

.PHONY: test-app
test: test-app
test-app: build/libcinder_host.a build/libcinder_app.a build/libcinder_app_test.a
	calx fmt --check $(APP) native/app_test.calx
	calx test native/keys.calx
	calx test native/nav.calx
	calx test native/app_os.calx
	calx test native/app_locate.calx
	calx test -L build native/app_test.calx

# Video (docs/plugins/video.md): the op 1 hook's state cell and code patch,
# its unit tests, and the codec fix example end to end in the host.
build/libcinder_video.a: native/video_core.c | build
	$(CC) -std=c11 -O2 -Wall -Wextra -Werror -fPIC -c $< -o build/video_core.o
	$(AR) rcs $@ build/video_core.o
build/video_codec_fix.wasm: examples/plugins/video_codec_fix/plugin.calx sdk.calx | build
	calx build --target wasm32 -o $@ $<

.PHONY: test-video
test: test-video
test-video: build/libcinder_host.a build/libcinder_wasm.a build/libcinder_native_rt.a build/libcinder_video.a build/video_codec_fix.wasm
	calx fmt --check native/video.calx native/video_codecs.calx native/video_locate.calx native/video_send.calx native/video_send_locate.calx examples/plugins/video_codec_fix tests/video_e2e.calx
	calx test native/video_codecs.calx
	calx test native/video_send_locate.calx
	calx test native/video_locate.calx
	calx test -L build native/video_send.calx
	calx test -L build native/video.calx
	calx test examples/plugins/video_codec_fix/plugin.calx
	rm -rf -- "$(CURDIR)/build/video-test"
	mkdir -p "$(CURDIR)/build/video-test"
	CINDER_CONFIG="$(CURDIR)/build/video-test" CINDER_WASMTIME="$(CURDIR)/$(WASMTIME)/lib/libwasmtime.so" calx test -L build tests/video_e2e.calx

# Network (docs/plugins/network.md): the gateway, HTTP and state cache hooks,
# and the C cell that keeps their flags, locks, session token and swapped
# buffers.
NET := native/net.calx native/net_locate.calx native/net_request.calx native/net_state.calx native/net_outgoing.calx
build/native/libcinder_native.a: $(NET)
build/libcinder_net.a: native/net_core.c | build
	$(CC) -std=c11 -O2 -Wall -Wextra -Werror -fPIC -c $< -o build/net_core.o
	$(AR) rcs $@ build/net_core.o

.PHONY: test-network
test: test-network
test-network: build/libcinder_host.a build/libcinder_net.a
	calx fmt --check $(NET)
	calx test -L build native/net_state.calx
	calx test -L build native/net_request.calx
	calx test -L build native/net_outgoing.calx
	calx test -L build native/net.calx

# Message Logger (plugins/message_logger): its unit tests, then the plugin
# in the host with the state cache, fed gateway messages.
build/message_logger.wasm: plugins/message_logger/plugin.calx sdk.calx | build
	calx build --target wasm32 -o $@ $<

.PHONY: test-message-logger
test: test-message-logger
test-message-logger: build/libcinder_host.a build/libcinder_wasm.a build/libcinder_native_rt.a build/libcinder_net.a build/message_logger.wasm
	calx fmt --check plugins/message_logger tests/message_logger_e2e.calx
	calx test plugins/message_logger/plugin.calx
	set -e; for t in logs_everything keeps_what_would_be_lost; do \
	  rm -rf -- "$(CURDIR)/build/message-logger-test"; \
	  mkdir -p "$(CURDIR)/build/message-logger-test"; \
	  CINDER_CONFIG="$(CURDIR)/build/message-logger-test" CINDER_WASMTIME="$(CURDIR)/$(WASMTIME)/lib/libwasmtime.so" calx test -L build tests/message_logger_e2e.calx $$t; \
	done

# Translator (plugins/translator): its unit tests, then the plugin in the
# host with the state cache, against a fake LibreTranslate on 127.0.0.1.
build/translator.wasm: plugins/translator/plugin.calx sdk.calx | build
	calx build --target wasm32 -o $@ $<

.PHONY: test-translator
test: test-translator
test-translator: build/libcinder_host.a build/libcinder_wasm.a build/libcinder_native_rt.a build/libcinder_net.a build/translator.wasm
	calx fmt --check plugins/translator tests/translator_e2e.calx
	calx test plugins/translator/plugin.calx
	rm -rf -- "$(CURDIR)/build/translator-test"
	mkdir -p "$(CURDIR)/build/translator-test"
	CINDER_CONFIG="$(CURDIR)/build/translator-test" CINDER_WASMTIME="$(CURDIR)/$(WASMTIME)/lib/libwasmtime.so" calx test -L build tests/translator_e2e.calx

# Hide Blocked Users (plugins/hide_blocked): its unit tests, then the
# plugin in the host with the state cache, fed gateway messages and HTTP
# requests and answers.
build/hide_blocked.wasm: plugins/hide_blocked/plugin.calx sdk.calx | build
	calx build --target wasm32 -o $@ $<

.PHONY: test-hide-blocked
test: test-hide-blocked
test-hide-blocked: build/libcinder_host.a build/libcinder_wasm.a build/libcinder_native_rt.a build/libcinder_net.a build/libcinder_video.a build/hide_blocked.wasm
	calx fmt --check plugins/hide_blocked tests/hide_blocked_e2e.calx
	calx test plugins/hide_blocked/plugin.calx
	rm -rf -- "$(CURDIR)/build/hide-blocked-test"
	mkdir -p "$(CURDIR)/build/hide-blocked-test"
	CINDER_CONFIG="$(CURDIR)/build/hide-blocked-test" LIBDISCORD_DATA_DIR="$(CURDIR)/build/hide-blocked-test/phoenix" CINDER_WASMTIME="$(CURDIR)/$(WASMTIME)/lib/libwasmtime.so" calx test -L build tests/hide_blocked_e2e.calx

# DM Wallpapers (plugins/dm_wallpaper): its unit tests, then the
# plugin in the host with the state cache, fed gateway messages, HTTP
# requests and answers, and clicks, with fakes for uploads, downloads and
# the file picker. Then how long big pictures and long pages keep it busy,
# with the host built as it is for people. Each test has its own folder.
build/dm_wallpaper.wasm: plugins/dm_wallpaper/plugin.calx sdk.calx | build
	calx build --target wasm32 -o $@ $<

.PHONY: test-dm_wallpaper
test: test-dm_wallpaper
test-dm_wallpaper: build/libcinder_host.a build/libcinder_wasm.a build/libcinder_native_rt.a build/libcinder_net.a build/dm_wallpaper.wasm
	calx fmt --check plugins/dm_wallpaper tests/dm_wallpaper_e2e.calx
	calx test plugins/dm_wallpaper/plugin.calx
	set -e; for t in shares_wallpapers large_pictures long_pages; do \
	  rm -rf -- "$(CURDIR)/build/dm-wallpaper-test"; \
	  mkdir -p "$(CURDIR)/build/dm-wallpaper-test"; \
	  CINDER_CONFIG="$(CURDIR)/build/dm-wallpaper-test" CINDER_WASMTIME="$(CURDIR)/$(WASMTIME)/lib/libwasmtime.so" calx test --release -L build tests/dm_wallpaper_e2e.calx $$t; \
	  if [ -f "$(CURDIR)/build/dm-wallpaper-test/times" ]; then cat "$(CURDIR)/build/dm-wallpaper-test/times"; fi; \
	done

# Saved messages (docs/plugins/network.md): `saved.hide_authors` and the
# sweep of Phoenix's store at start, on stores laid out as Phoenix's.
build/native/libcinder_native.a: native/saved.calx
.PHONY: test-saved
test: test-saved
test-saved: build/libcinder_host.a
	calx fmt --check native/saved.calx
	rm -rf -- "$(CURDIR)/build/saved-test"
	mkdir -p "$(CURDIR)/build/saved-test"
	CINDER_CONFIG="$(CURDIR)/build/saved-test" calx test -L build native/saved.calx

# Experiments (docs/internals/experiments.md): the page's state cell, and
# the unit tests of the list, the overrides pref and the page's rows.
EXPERIMENTS := native/experiments.calx native/experiments_live.calx native/experiments_locate.calx native/experiments_page.calx
build/native/libcinder_native.a: $(EXPERIMENTS)
build/libcinder_experiments.a: native/experiments_rt.c | build
	$(CC) -std=c11 -O2 -Wall -Wextra -Werror -fPIC -c $< -o build/experiments_rt.o
	$(AR) rcs $@ build/experiments_rt.o

.PHONY: test-experiments
test: test-experiments
test-experiments: build/libcinder_host.a build/libcinder_experiments.a build/libcinder_video.a build/libcinder_native_rt.a build/libcinder_app.a
	calx fmt --check $(EXPERIMENTS)
	calx test native/experiments.calx
	calx test -L build native/experiments_page.calx
