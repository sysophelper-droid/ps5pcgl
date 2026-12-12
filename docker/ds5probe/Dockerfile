# SPDX-License-Identifier: GPL-3.0-or-later
# PS5 PC Game Launcher - ds5probe.exe (docs/research/DS5PROBE.md): MinGW-w64 for Windows x86-64 and
# Pillow for its embedded glyphs (scripts/ds5probe/make_font.py), nothing else. Native architecture (the cross compiler builds the same PE on arm64 and amd64).
# Base: ubuntu:24.04 multi-arch index digest (the same pin as docker/runtime/Dockerfile.wine);
# scripts/ds5probe/build.py builds it as ps5steam-ds5probe:1 and mounts the sources read-only.
FROM ubuntu:24.04@sha256:68ee22004a9109b44973313b02ff7b1de250f1de0f5ecb628d73f579aaff33ac
ENV DEBIAN_FRONTEND=noninteractive LANG=C.UTF-8 LC_ALL=C.UTF-8
RUN apt-get update && apt-get install -y --no-install-recommends \
        gcc-mingw-w64-x86-64 binutils-mingw-w64-x86-64 mingw-w64-x86-64-dev python3 python3-pil \
    && rm -rf /var/lib/apt/lists/*
WORKDIR /work
