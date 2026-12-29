PREFIX ?= $(HOME)/.local
BINDIR ?= $(PREFIX)/bin
BUILD_DIR ?= build
CMAKE ?= cmake
GENERATOR ?= $(if $(shell command -v ninja 2>/dev/null),Ninja,Unix Makefiles)
CONFIGURE_ARGS := -S . -B $(BUILD_DIR) -G "$(GENERATOR)" -DCMAKE_BUILD_TYPE=Release \
	-DCMAKE_INSTALL_PREFIX=$(PREFIX)
ifneq ($(origin CC),default)
CONFIGURE_ARGS += -DCMAKE_C_COMPILER=$(CC)
endif

.PHONY: all check test snapshots install uninstall clean plasma

all:
	$(CMAKE) $(CONFIGURE_ARGS)
	$(CMAKE) --build $(BUILD_DIR)

plasma:
	$(CMAKE) $(CONFIGURE_ARGS) -DKOI_BUILD_PLASMA=ON
	$(CMAKE) --build $(BUILD_DIR)

test:
	$(CMAKE) $(CONFIGURE_ARGS)
	$(CMAKE) --build $(BUILD_DIR) --target test_swim
	./$(BUILD_DIR)/test_swim

snapshots: all
	$(CMAKE) --build $(BUILD_DIR) --target snapshots

check:
	$(MAKE) test
	$(MAKE) snapshots

install: all
	$(CMAKE) --install $(BUILD_DIR)

uninstall:
	@if [ -f $(BUILD_DIR)/install_manifest.txt ]; then \
		xargs -r rm -f < $(BUILD_DIR)/install_manifest.txt; \
	fi
	$(RM) $(BINDIR)/koi

clean:
	$(RM) -r $(BUILD_DIR) koi
