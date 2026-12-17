SHELL := /bin/bash
.DEFAULT_GOAL := test
VERSION := v1.21.0
REVISION := 020efe1f51833db0cb29ec4aae44a9b1d62c1036
UPSTREAM := https://github.com/AndreZiviani/odi-oss.git
SOURCE := build/odi-oss
IMAGE_DIR := $(SOURCE)/out/image
CHECK := $(CURDIR)/checks/reference.sha256

.PHONY: download release verify test audit run debug clean install uninstall kill

download:
	git clone --quiet --depth=1 --branch $(VERSION) $(UPSTREAM) $(SOURCE)
	test "$$(git -C $(SOURCE) rev-parse HEAD)" = "$(REVISION)"

release:
	test "$$(git -C $(SOURCE) rev-parse HEAD)" = "$(REVISION)" && git -C $(SOURCE) diff --exit-code HEAD
	$(MAKE) -C $(SOURCE) image-all ROOT_PW=locked VERSION=$(VERSION)

verify:
	! compgen -G "$(IMAGE_DIR)/root-password*" >/dev/null
	cd $(IMAGE_DIR) && sha256sum --strict --check "$(CHECK)"

test:
	grep -Ex '[a-f0-9]{64}  v[0-9]+\.[0-9]+\.[0-9]+\.tar' "$(CHECK)" | cut -c67- | grep -Fx '$(VERSION).tar'
	git diff --check HEAD

audit: test
	actionlint

run: download release verify
debug: test
	git ls-remote --exit-code $(UPSTREAM) refs/tags/$(VERSION)

clean:
	@echo 'Build trees are kept for inspection. Use a fresh checkout for each reference build.'

install uninstall kill:
	@echo 'The reference build has no resident process or host installation.'
