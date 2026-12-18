SHELL := /bin/bash
.DEFAULT_GOAL := test

VERSION := v1.21.0
REVISION := 020efe1f51833db0cb29ec4aae44a9b1d62c1036
UPSTREAM := https://github.com/AndreZiviani/odi-oss.git
SOURCE := build/odi-oss
IMAGE_DIR := $(SOURCE)/out/image
CHECK := $(CURDIR)/checks/reference.sha256

.PHONY: help download prepare target toolchain kernel userspace pon luci rootfs image \
        telem image-epon release verify test audit run debug clean ci status install uninstall kill

help:
	@echo "RTL9602C OpenWrt development targets:"
	@echo "  make test        Run local verification, privacy, UI and firmware gate tests"
	@echo "  make audit       Run make test plus actionlint and shell syntax checks"
	@echo "  make status      Show repository, upstream pin and GitHub Actions status"
	@echo "  make download    Clone pinned odi-oss GPON reference into build/odi-oss"
	@echo "  make prepare     Reconcile EPON PR 578 onto v1.21.0 into build/odi-reconciled"
	@echo "  make target      Stage the RTL9602C OpenWrt target into build/openwrt"
	@echo "  make toolchain   Probe the pinned ODI uClibc-ng toolchain container (Docker)"
	@echo "  make kernel      Run the OpenWrt + ODI Linux 6.18.68 kernel smoke build (Docker)"
	@echo "  make userspace   Build, ISA-audit and QEMU-test OpenWrt + LuCI runtime (Docker)"
	@echo "  make pon         Run reconciled EPON host tests locally"
	@echo "  make luci        Validate LuCI XPON backend, overview widget and JS syntax"
	@echo "  make rootfs      Verify experimental firmware assembly script inputs"
	@echo "  make image       Assemble and verify the experimental OpenWrt + LuCI firmware (Docker)"
	@echo "  make image-epon  Assemble and verify the lean headless-epon + sfp-telem firmware (Docker)"
	@echo "  make telem       Build (ASan/UBSan + release) and test native C sfp-telem daemon locally"
	@echo "  make release     Compile unmodified odi-oss v1.21.0 GPON reference (Docker)"
	@echo "  make verify      Check reference tarball SHA-256 and absence of credential files"
	@echo "  make ci          Show latest GitHub Actions workflow runs"
	@echo "  make debug       Verify upstream tag reachability and local test suite"
	@echo "  make clean       Report retained build trees without deleting inspection state"

download:
	@if [ ! -d "$(SOURCE)/.git" ]; then \
		git clone --quiet --depth=1 --branch $(VERSION) $(UPSTREAM) $(SOURCE); \
	fi
	test "$$(git -C $(SOURCE) rev-parse HEAD)" = "$(REVISION)"

prepare:
	scripts/reconcile-epon.sh build/odi-oss build/epon-base build/epon build/odi-reconciled

target:
	scripts/stage-target.sh

toolchain:
	img=$$($(SOURCE)/toolchain/image.sh oss) && \
		docker run --rm -v "$(CURDIR):/src:ro" -w /src/build "$$img" bash ../userspace/probe-toolchain.sh

kernel:
	scripts/kernel-smoke.sh

userspace:
	img=$$($(SOURCE)/toolchain/image.sh oss) && \
		docker run --rm -v "$(CURDIR):/src" -w /src/build "$$img" bash -ec \
			'bash ../userspace/build-uci.sh && bash ../userspace/build-ubus.sh && bash ../userspace/build-runtime.sh'
	diag=$$($(SOURCE)/toolchain/image.sh diag) && \
		docker run --rm -v "$(CURDIR):/src:ro" -w /src/build "$$diag" bash -ec \
			'bash ../userspace/test-uci.sh && bash ../userspace/test-ubus.sh && bash ../userspace/test-runtime.sh'

pon:
	@test -d build/odi-reconciled || $(MAKE) prepare
	cd build/odi-reconciled && for suite in test/epon_*_test.sh; do bash "$$suite"; done

luci:
	python3 tests/xpon.py
	node --check package/luci-app-xpon/files/www/luci-static/resources/view/status/xpon.js
	node --check package/luci-app-xpon/files/www/luci-static/resources/view/status/include/25_xpon.js
	node tests/view.cjs

rootfs:
	bash -n scripts/assemble-firmware.sh
	bash -n scripts/verify-firmware.sh
	bash tests/verify-firmware.sh

telem:
	$(MAKE) -C userspace/sfp-telem clean host-san all
	python3 tests/test-sfp-telem.py userspace/sfp-telem/sfp-telem-san
	python3 tests/test-sfp-telem.py userspace/sfp-telem/sfp-telem
	$(MAKE) -C userspace/sfp-telem clean
	$(MAKE) -C userspace/odi-passwd clean host-san all
	RUNNER='' bash userspace/test-passwd.sh userspace/odi-passwd/odi-passwd-san
	RUNNER='' bash userspace/test-passwd.sh userspace/odi-passwd/odi-passwd
	$(MAKE) -C userspace/odi-passwd clean

image-epon:
	PROFILE=headless-epon OUT_DIR=out/firmware-headless-epon scripts/assemble-firmware.sh
	scripts/verify-firmware.sh --require-openwrt-auth --require-headless-epon \
		--system-map build/odi-reconciled/build/kernel-618/System.map \
		out/firmware-headless-epon/openwrt-rtl9602c-headless-epon-*.tar

image:
	scripts/assemble-firmware.sh
	scripts/verify-firmware.sh --require-openwrt-auth --require-openwrt \
		--system-map build/odi-reconciled/build/kernel-618/System.map \
		out/firmware/openwrt-rtl9602c-exp-*.tar

release:
	test "$$(git -C $(SOURCE) rev-parse HEAD)" = "$(REVISION)" && git -C $(SOURCE) diff --exit-code HEAD
	$(MAKE) -C $(SOURCE) image-all ROOT_PW=locked VERSION=$(VERSION)

verify:
	! compgen -G "$(IMAGE_DIR)/root-password*" >/dev/null
	cd $(IMAGE_DIR) && sha256sum --strict --check "$(CHECK)"

test:
	grep -Ex '[a-f0-9]{64}  v[0-9]+\.[0-9]+\.[0-9]+\.tar' "$(CHECK)" | cut -c67- | grep -Fx '$(VERSION).tar'
	git diff --check HEAD
	for s in scripts/*.sh userspace/*.sh tests/*.sh; do bash -n "$$s"; done
	for s in rootfs/common/etc/scripts/*.sh rootfs/openwrt/etc/scripts/*.sh rootfs/headless-epon/etc/scripts/*.sh; do sh -n "$$s"; done
	$(MAKE) telem
	python3 tests/xpon.py
	node tests/view.cjs
	bash tests/verify-firmware.sh

audit: test
	actionlint
	@if command -v lizard >/dev/null 2>&1; then \
		lizard -C 10 userspace/uhttpd_static_plugin.c userspace/sfp-telem/*.c userspace/odi-passwd/*.c \
			package/luci-app-xpon/files/www/luci-static/resources/view/status/xpon.js \
			package/luci-app-xpon/files/www/luci-static/resources/view/status/include/25_xpon.js; \
	fi

ci:
	gh run list --limit 10

status:
	@echo "Branch: $$(git rev-parse --abbrev-ref HEAD) @ $$(git rev-parse --short HEAD)"
	@git status -sb
	@echo "Pinned reference: $(VERSION) ($(REVISION))"
	@if command -v gh >/dev/null 2>&1; then gh run list --limit 6; fi

run: download release verify

debug: test
	git ls-remote --exit-code $(UPSTREAM) refs/tags/$(VERSION)

clean:
	@echo 'Build trees are kept for inspection. Remove build/ or out/ explicitly for a clean rebuild.'

install uninstall kill:
	@echo 'This firmware repository has no resident host process or system installation.'
