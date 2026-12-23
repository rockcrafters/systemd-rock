.SUFFIXES:

.DEFAULT_GOAL := help

.PHONY: help
help:  ## Show this help
	@awk 'BEGIN {FS = ":.*?## "} /^##@/ {printf "\n\033[1m%s\033[0m\n", substr($$0, 5)} /^[a-zA-Z0-9_.\/-]+:.*?## / {printf "  \033[36m%-14s\033[0m %s\n", $$1, $$2}' $(MAKEFILE_LIST)

VERSION ?= 259-26.04
DOCKER ?= docker
IMAGE ?= systemd:$(VERSION)
# e.g. --destructive-mode when building inside a throwaway vm
ROCKCRAFT_ARGS ?=

# macos reports arm64, linux reports aarch64
UNAME_M := $(shell uname -m)
ifeq ($(UNAME_M),x86_64)
  NATIVE_ARCH := amd64
else ifneq ($(filter $(UNAME_M),aarch64 arm64),)
  NATIVE_ARCH := arm64
else
  $(error unsupported host arch: $(UNAME_M))
endif

SPREAD_FILTER ?= docker:ubuntu-26.04-$(NATIVE_ARCH)

ROCK_DIR := systemd/$(VERSION)
ROCK := $(ROCK_DIR)/systemd_$(VERSION)_$(NATIVE_ARCH).rock
SRCS := $(shell find $(ROCK_DIR)/files -type f) $(ROCK_DIR)/rockcraft.yaml

# the runtime contract, see the readme
BOOT_FLAGS := --security-opt writable-cgroups=true --tmpfs /run

##@ build

.PHONY: build
build: $(ROCK)  ## Pack the rock for the native arch

$(ROCK): $(SRCS) makefile
	@[ "$$(uname -s)" = Linux ] || { \
		echo "packing needs linux: rockcraft is linux-only" >&2 ; exit 1 ; }
	cd $(@D) && rockcraft pack $(ROCKCRAFT_ARGS)

.PHONY: size
size:  ## Show the size of the packed rock
	@du -h $(ROCK)

.PHONY: clean
clean:  ## Remove the packed rock
	rm -f systemd/*/*.rock

##@ run

.PHONY: load
load: $(ROCK)  ## Load the rock into the local docker daemon
	skopeo --insecure-policy copy oci-archive:$(ROCK) docker-daemon:$(IMAGE)

.PHONY: run
run:  ## Run the loaded rock
	$(DOCKER) rm -f systemd-rock 2>/dev/null || true
	$(DOCKER) run -d --name systemd-rock $(BOOT_FLAGS) $(IMAGE)

.PHONY: shell
shell:  ## Open a shell in the running rock
	$(DOCKER) exec -it systemd-rock sh

.PHONY: stop
stop:  ## Stop and remove the running rock
	$(DOCKER) rm -f systemd-rock

##@ test

.PHONY: test
test: $(ROCK)  ## Run the spread tests (narrow via SPREAD_FILTER=..)
	spread $(SPREAD_FILTER)
