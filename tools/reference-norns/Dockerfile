# Reference norns v2.9.4 image (DESIGN §9.1, ticket #14): matron, crone,
# sclang + scsynth (SuperCollider 3.13.0) and sc3-plugins 3.13.0, run headless
# on a JACK dummy backend. Built by tools/reference-norns/run.sh from a staged
# context (out/reference-norns/context/): the third_party/ submodules norns,
# supercollider and sc3-plugins at their pinned SHAs, plus this directory.
#
# Derived from third_party/norns/Dockerfile (upstream CI; read-only here):
#  - base is Debian bullseye (the distro raspios bullseye is built on) for the
#    host arch (amd64 in CI, arm64 locally), not 32-bit raspios armv8;
#  - SuperCollider and sc3-plugins build from the submodules, not tarballs;
#  - libgpiod comes from Debian (1.6.2) instead of a 1.6.4 source build;
#    matron only links it, the headless image has no GPIO;
#  - matron/wscript loses -mfpu=neon (ARM32-only; DESIGN §9.1), by sed below;
#  - off arm64, the SSD1322 panel driver is stubbed out (needs <arm_neon.h>; headless anyway).
# Works with the legacy builder (DOCKER_BUILDKIT=0): colima has no buildx.
#
# Path-lint note (#9): the norns home path appears in this directory's files
# on purpose (NORNS_HOME below): inside the image it is the real home.
FROM debian:bullseye@sha256:6f519a81440354a85eb592c5f32109ab80605f6b892455983a6f618bf87fabe9

ENV LANG=C.UTF-8 \
    DEBIAN_FRONTEND=noninteractive \
    NORNS_HOME=/home/we

# apt reads snapshot.debian.org at the base image's date: bullseye left LTS in 2026-08
# and its live mirrors drop packages; a snapshot also keeps the package set
# (cairo, freetype, pixman: DESIGN §9.1) the same on every rebuild.
ARG DEBIAN_SNAPSHOT=20260823T000000Z
RUN printf 'deb http://snapshot.debian.org/archive/debian/%s bullseye main\ndeb http://snapshot.debian.org/archive/debian/%s bullseye-updates main\ndeb http://snapshot.debian.org/archive/debian-security/%s bullseye-security main\n' \
      "$DEBIAN_SNAPSHOT" "$DEBIAN_SNAPSHOT" "$DEBIAN_SNAPSHOT" > /etc/apt/sources.list && \
    rm -f /etc/apt/sources.list.d/* && \
    apt-get -o Acquire::Check-Valid-Until=false -o Acquire::Retries=5 update -yq && \
    apt-get -o Acquire::Retries=5 install -y --no-install-recommends \
      build-essential ca-certificates cmake g++ gcc git pkg-config \
      python3 python-is-python3 \
      libasound2-dev libavahi-compat-libdnssd-dev libboost-dev libcairo2-dev \
      libevdev-dev libfftw3-dev libgpiod-dev libjack-jackd2-dev jackd2 \
      liblo-dev liblua5.3-dev libnanomsg-dev libncurses5-dev libncursesw5-dev \
      libreadline-dev libsamplerate0-dev libsndfile1-dev libudev-dev libxt-dev \
    && rm -rf /var/lib/apt/lists/*

# git_at URL SHA DIR: shallow-fetch one commit (git checks the SHA).
RUN printf '%s\n' '#!/bin/sh' 'set -e' 'mkdir -p "$3" && cd "$3" && git init -q &&' \
      'git fetch -q --depth 1 "$1" "$2" && git checkout -q FETCH_HEAD &&' \
      'test "$(git rev-parse HEAD)" = "$2" && rm -rf .git' > /usr/local/bin/git_at && \
    chmod +x /usr/local/bin/git_at

ARG LIBMONOME_URL=https://github.com/monome/libmonome
ARG LIBMONOME_SHA=dfff2bec1ce7655a21a5f3fdae1b14c5cd786f17
RUN git_at "$LIBMONOME_URL" "$LIBMONOME_SHA" /tmp/libmonome && cd /tmp/libmonome && \
    ./waf configure && ./waf && ./waf install && cd / && rm -rf /tmp/libmonome && ldconfig

# SuperCollider 3.13.0 (the #21 pin), options as upstream CI.
COPY supercollider /usr/src/supercollider
RUN mkdir /tmp/sc-build && cd /tmp/sc-build && \
    cmake -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=OFF -DENABLE_TESTSUITE=OFF \
      -DNATIVE=OFF -DINSTALL_HELP=OFF -DSC_IDE=OFF -DSC_QT=OFF -DSC_ED=OFF \
      -DSC_EL=OFF -DSUPERNOVA=OFF -DSC_VIM=OFF /usr/src/supercollider && \
    make -j"$(nproc)" && make install && cd / && rm -rf /tmp/sc-build && ldconfig

COPY sc3-plugins /usr/src/sc3-plugins
RUN mkdir /tmp/sc3p-build && cd /tmp/sc3p-build && \
    cmake -DSC_PATH=/usr/src/supercollider -DNATIVE=OFF -DCMAKE_BUILD_TYPE=Release \
      /usr/src/sc3-plugins && \
    cmake --build . -- -j"$(nproc)" && cmake --build . --target install && \
    cd / && rm -rf /tmp/sc3p-build && ldconfig

RUN useradd -m -d "$NORNS_HOME" we

# norns v2.9.4 (the third_party/norns pin), unmodified but for -mfpu=neon.
COPY norns $NORNS_HOME/norns
# Non-arm64 (linux/amd64 CI, DESIGN §9.1): ssd1322 is the SPI OLED driver, whose header includes
# <arm_neon.h> and whose update path is NEON. The headless image never drives a panel, so there
# swap ssd1322.c for no-op stubs and drop the include. A no-op on arm64 (compiled as upstream).
RUN if [ "$(uname -m)" != aarch64 ]; then \
      cd "$NORNS_HOME/norns/matron/src/hardware/screen" && \
      sed -i '/#include <arm_neon.h>/d' ssd1322.h && \
      printf '%s\n' '#include "ssd1322.h"' \
        'void ssd1322_init() {}' 'void ssd1322_deinit() {}' 'void ssd1322_refresh() {}' \
        'void ssd1322_update(cairo_surface_t *s, bool t) { (void)s; (void)t; }' \
        'void ssd1322_set_brightness(uint8_t b) { (void)b; }' \
        'void ssd1322_set_contrast(uint8_t c) { (void)c; }' \
        'void ssd1322_set_display_mode(ssd1322_display_mode_t m) { (void)m; }' \
        'void ssd1322_set_gamma(double g) { (void)g; }' \
        'void ssd1322_set_refresh_rate(uint8_t h) { (void)h; }' \
        'uint8_t *ssd1322_resize_buffer(size_t n) { (void)n; return 0; }' > ssd1322.c; \
    fi

RUN cd "$NORNS_HOME/norns" && \
    sed -i "s/, '-mfpu=neon'\]/]/" matron/wscript && \
    ! grep -q "'-mfpu=neon'" matron/wscript && \
    ./waf configure && ./waf build && \
    chown -R we:we "$NORNS_HOME"

ARG AWAKE_URL=https://github.com/tehn/awake
ARG AWAKE_SHA=600fc7a65f145664d1f8a4dc6dd98f46c4195b57
COPY matronrc.lua norns-run.sh /tmp/ref/
RUN git_at "$AWAKE_URL" "$AWAKE_SHA" "$NORNS_HOME/dust/code/awake" && \
    mkdir -p "$NORNS_HOME/dust/data" "$NORNS_HOME/dust/audio/tape" \
      "$NORNS_HOME/.local/share/SuperCollider/Extensions" "$NORNS_HOME/.config/SuperCollider" && \
    cp "$NORNS_HOME/norns/sc/norns-config.sc" "$NORNS_HOME/.local/share/SuperCollider/Extensions/" && \
    printf 'includePaths:\n  - %s/norns/sc/core\n  - %s/norns/sc/engines\n  - %s/dust\nexcludePaths: []\npostInlineWarnings: false\n' \
      "$NORNS_HOME" "$NORNS_HOME" "$NORNS_HOME" > "$NORNS_HOME/.config/SuperCollider/sclang_conf.yaml" && \
    cp /tmp/ref/matronrc.lua "$NORNS_HOME/matronrc.lua" && \
    install -m 755 /tmp/ref/norns-run.sh /usr/local/bin/norns-run && \
    rm -rf /tmp/ref && chown -R we:we "$NORNS_HOME"

USER we
WORKDIR $NORNS_HOME
ENTRYPOINT ["/usr/local/bin/norns-run"]
