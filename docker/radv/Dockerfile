# SPDX-License-Identifier: GPL-3.0-or-later
# PS5Steam - pinned Linux build environment for the RADV (Mesa) archive that
# the --gpu flavour of the native title links (docs/GPU_RENDERER.md).
#
# The image contains tools only. Sources are fetched at pinned commits and
# built by build-radv.sh when the container runs (scripts/radv_build.py), so
# rebuilding the image never changes what is compiled.
#
# Base: ubuntu:24.04 multi-arch index digest (pulled 2026-10-24). On an arm64
# Mac the native linux/arm64 variant is used: prospero-clang is the host clang
# with -target x86_64-sie-ps5, so the PS5 objects are identical whatever the
# container architecture; mesa_clc/vtn_bindgen2 are build-machine tools.
FROM ubuntu:24.04@sha256:68ee22004a9109b44973313b02ff7b1de250f1de0f5ecb628d73f579aaff33ac

ENV DEBIAN_FRONTEND=noninteractive LANG=C.UTF-8 LC_ALL=C.UTF-8

# LLVM/Clang 18 matches the toolchain lock (18.1.x) used for our own objects;
# libclc-18, the SPIR-V LLVM translator 18 and SPIRV-Tools feed Mesa's host
# mesa_clc; glslang-tools regenerates the UI shaders (src/shaders); lavapipe
# (mesa-vulkan-drivers) and the Vulkan loader run the optional draw_vk host
# check. Exact package versions are written to PROVENANCE by build-radv.sh.
RUN apt-get update && apt-get install -y --no-install-recommends \
        ca-certificates git wget curl unzip xz-utils zstd rsync make util-linux file \
        python3 python3-pip python3-venv python3-mako python3-yaml python3-packaging \
        ninja-build pkg-config bison flex \
        clang-18 lld-18 llvm-18 llvm-18-dev llvm-18-tools libclang-18-dev libclang-cpp18-dev \
        libclc-18 libclc-18-dev llvm-spirv-18 libllvmspirvlib-18-dev spirv-tools \
        libpolly-18-dev libzstd-dev zlib1g-dev libedit-dev libffi-dev libxml2-dev \
        glslang-tools libvulkan-dev mesa-vulkan-drivers vulkan-tools \
    && rm -rf /var/lib/apt/lists/*

# Mesa 26.2 requires meson >= 1.4.0; noble ships 1.3.2. Pinned from PyPI.
RUN python3 -m venv /opt/meson && /opt/meson/bin/pip install --no-cache-dir meson==1.6.1 \
    && ln -s /opt/meson/bin/meson /usr/local/bin/meson

ENV PATH=/usr/lib/llvm-18/bin:$PATH \
    LLVM_CONFIG=/usr/lib/llvm-18/bin/llvm-config

COPY build-radv.sh /usr/local/bin/build-radv.sh
RUN chmod 0755 /usr/local/bin/build-radv.sh
WORKDIR /work
