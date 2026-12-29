#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-or-later
# PS5Steam - build the prospero-win title (PPSA99995 eboot.bin) from v0.2.0
# plus our fork patches, and the Lapy one-shot helper for PPSA99587, inside
# docker/runtime/Dockerfile.title (scripts/runtime_build.py title|lapy).
#
#   build-title.sh title   fork eboot.bin -> /out/title/
#   build-title.sh control unpatched v0.2.0 eboot.bin -> /out/control/ (compared
#                          with the release's eboot.bin: is this environment
#                          faithful to upstream's?)
#   build-title.sh lapy    lapy.elf for PPSA99587 (+ PPSA99995 control build,
#                          compared with the release's lapy.elf) -> /out/lapy/
#
# Mounts: /downloads (read-only: SDK v0.42 zip, zlib tarball), /patches
# (read-only: third_party/prospero-win/patches), /out. Work tree: /work.
# Inputs (environment): PW_REPOSITORY PW_COMMIT FOUNDATION_REPOSITORY
# FOUNDATION_COMMIT SDK_ZIP SDK_SHA256 ZLIB_TARBALL LAPY_REPOSITORY LAPY_COMMIT
# LAPY_TITLE.
set -euo pipefail

fail() { echo "build-title: $*" >&2; exit 1; }
log() { printf '%s %s\n' "$(date -u +%Y-%m-%dT%H:%M:%SZ)" "$*" | tee -a /out/progress.log; }
: "${PW_REPOSITORY:?}" "${PW_COMMIT:?}" "${FOUNDATION_REPOSITORY:?}" "${FOUNDATION_COMMIT:?}"
: "${SDK_ZIP:?}" "${SDK_SHA256:?}" "${ZLIB_TARBALL:?}"
mode=${1:?usage: build-title.sh title|intitle|control|lapy}
# intitle (docs/research/RUNTIME_PRIVATE.md): the fork's host for /app0/pw.bin of the launcher's title PPSA99587
# (PW_IN_TITLE=1 in tools/build_native.sh) -> /out/intitle/eboot.bin (the packager ships it as pw.bin).
in_title=0; [[ $mode == intitle ]] && in_title=1
mkdir -p /out /work

fetch() { # fetch DIR REPOSITORY COMMIT: a clean checkout of exactly COMMIT
    local dir=$1 repo=$2 commit=$3
    # The last title build leaves HEAD on the final patch, with the base still cached.
    if ! git -C "$dir" cat-file -e "$commit^{commit}" 2>/dev/null; then
        rm -rf "$dir"; git init -q "$dir"
        git -C "$dir" fetch -q --depth 1 "$repo" "$commit" || fail "cannot fetch $commit from $repo"
        git -C "$dir" checkout -q --detach FETCH_HEAD
    fi
    git -C "$dir" checkout -q --force --detach "$commit"
    git -C "$dir" clean -q -fdx
    [[ $(git -C "$dir" rev-parse HEAD) == "$commit" ]] || fail "$repo: checkout is not $commit"
}

# The SDK the foundation pins (v0.42), from the local
# download checked against the pin, never fetched by the build itself.
sdk_ready() {
    local sdk=/work/sdk/ps5-payload-sdk
    if [[ ! -x $sdk/bin/prospero-lld ]]; then
        echo "$SDK_SHA256  /downloads/$SDK_ZIP" | sha256sum --check --strict --quiet || fail "SDK zip hash"
        rm -rf /work/sdk; mkdir -p /work/sdk; unzip -q "/downloads/$SDK_ZIP" -d /work/sdk
    fi
    [[ -x $sdk/bin/prospero-lld ]] || fail "SDK incomplete"
    echo "$sdk"
}

# The SDK of what elfldr starts (lapy.elf, pw_child.elf): its crt knows the kernels to 14.42, v0.42's stops at 13.60
# and such a payload ends before main() on a newer console. From source at the pinned commit, never a zip.
payload_sdk_ready() {
    local sdk=/work/payload-sdk/$PAYLOAD_SDK_COMMIT
    if [[ ! -f $sdk/.ready ]]; then
        fetch /work/payload-sdk-source "$PAYLOAD_SDK_REPOSITORY" "$PAYLOAD_SDK_COMMIT"
        rm -rf "$sdk"; mkdir -p "$sdk"
        CC=clang-18 make -C /work/payload-sdk-source DESTDIR="$sdk" install > /out/payload-sdk.log 2>&1 || fail "payload SDK"
        [[ -x $sdk/bin/prospero-clang && -f $sdk/target/lib/crt1.o ]] || fail "payload SDK incomplete"
        touch "$sdk/.ready"
    fi
    echo "$sdk"
}

# The fork's own command for pw_child.elf (tools/build_native.sh), run again with the payload SDK. The title stays as built.
child_loader() { # child_loader TREE DIST
    local root=$1 dist=$2 sdk command
    sdk=$(payload_sdk_ready)
    command=$(sed -n '/^"$sdk\/bin\/prospero-clang" /,/pw_child\.elf"$/p' "$root/tools/build_native.sh")
    [[ $command == *pw_child.c* && $command == *'-o "$dist/pw_child.elf"' ]] || fail "pw_child.elf: command not found in build_native.sh"
    (cd "$root" && eval "$command") || fail "pw_child.elf with the payload SDK"
}

foundation_ready() {
    local f=/work/foundation sdk
    sdk=$(sdk_ready)
    fetch "$f" "$FOUNDATION_REPOSITORY" "$FOUNDATION_COMMIT"
    mkdir -p "$f/.deps/native/zlib"
    ln -sfn "$sdk" "$f/.deps/native/ps5-payload-sdk"
    cp "/downloads/$ZLIB_TARBALL" "$f/.deps/native/zlib/$ZLIB_TARBALL"
    bash "$f/tools/setup-native-dependencies.sh" --skip-sdk > /out/foundation-deps.log 2>&1 || fail "foundation deps"
    bash "$f/tools/rebuild-libc.sh" > /out/foundation-libc.log 2>&1 || fail "foundation libc.prx"
}

record_imports() { # linked ELF, report prefix, provider stubs
    local elf=$1 report=$2 stub
    shift 2
    (( $# )) || fail "no provider stubs for $elf"
    llvm-nm-18 -D -j --undefined-only "$elf" | LC_ALL=C sort -u > "${report}_DYNAMIC_IMPORTS.txt"
    for stub in "$@"; do
        llvm-nm-18 -D -g -j --defined-only "$stub" | awk -v lib="${stub##*/}" 'NF { print lib, $1 }'
    done > "${report}_EXPORTS.txt"
}

build_title() { # build_title OUTDIR [patches...]
    local out=$1; shift
    local tree=/work/prospero-win
    fetch "$tree" "$PW_REPOSITORY" "$PW_COMMIT"
    for patch in "$@"; do
        # Fixed identities and dates: the same patches give the same commit
        # ids, so the title's PW_BUILD_ID is reproducible.
        GIT_COMMITTER_NAME=sysophelper GIT_COMMITTER_EMAIL=sysophelper@gmail.com \
            git -C "$tree" am -q --committer-date-is-author-date "$patch" || fail "patch does not apply: $patch"
    done
    rm -rf "$out"; mkdir -p "$out"
    local dist="$tree/dist/PPSA99995" binary=eboot.bin
    [[ $in_title == 1 ]] && { dist="$tree/dist/PPSA99587"; binary=pw.bin; rm -rf "$dist"; }
    (cd "$tree" && PW_FOUNDATION_READY=1 PS5_NATIVE_FOUNDATION=/work/foundation PS5_CLANG=clang-18 PW_IN_TITLE=$in_title \
        bash tools/build_native.sh) > "$out/build_native.log" 2>&1 || { tail -30 "$out/build_native.log" >&2; fail "title build failed"; }
    cp "$dist/$binary" "$out/eboot.bin"
    # PEERS C39 (children, fork patches with Wine 1160-1162): the loader of programs a game starts, beside the eboot
    if [[ -f $dist/pw_child.elf ]]; then child_loader "$tree" "$dist"; cp "$dist/pw_child.elf" "$out/pw_child.elf"; fi
    # Inspect the exact PIE and SDK used by this title, including the two
    # local AGC stubs. The payload CRT has a separate provider set.
    local sdk
    sdk=$(sdk_ready)
    record_imports "$tree/build/native/llvm-pie.elf" "$out/PW" \
        "$sdk"/target/lib/*.so "$tree"/build/native/import-stubs/*.so
    if [[ -f $out/pw_child.elf ]]; then
        local payload soname
        local -a providers=()
        payload=$(payload_sdk_ready)
        llvm-readelf-18 -d "$out/pw_child.elf" | awk -F '[][]' '/\(NEEDED\)/ { print $2 }' > "$out/PW_CHILD_NEEDED.txt"
        while read -r soname; do
            [[ $soname =~ ^lib[A-Za-z0-9_]+\.sprx$ ]] || fail "unknown payload SONAME: $soname"
            providers+=("$payload/target/lib/${soname%.sprx}.so")
        done < "$out/PW_CHILD_NEEDED.txt"
        record_imports "$out/pw_child.elf" "$out/PW_CHILD" "${providers[@]}"
    fi
    git -C "$tree" log --format='%H %s' "$PW_COMMIT..HEAD" > "$out/patches.txt"
    git -C "$tree" rev-parse HEAD > "$out/build_id.txt"
    (cd "$out" && sha256sum eboot.bin > SHA256SUMS && if [[ -f pw_child.elf ]]; then sha256sum pw_child.elf > pw_child.elf.sha256; fi)
    # The fork's own host tests for what the patches touch (Linux: getdents).
    if [[ $# -gt 0 ]]; then
        make -C "$tree" -s CC=clang-18 build/host/test_pw_wine_launch build/host/test_pw_title_return \
            build/host/test_pw_profile_catalog build/host/test_pw_wine_library build/host/test_pw_game_profile \
            build/host/test_pw_wine_display build/host/test_pw_pad_ps5 build/host/test_pw_dualsense build/host/test_pw_stall \
            build/host/test_pw_game_ini build/host/test_pw_wine_sink build/host/test_pw_title_sandbox build/host/test_pw_audio_mix \
            build/host/test_pw_audio_ps5 build/host/test_pw_memory_guard build/host/test_pw_session_state \
            build/host/test_pw_overlay build/host/test_pw_base_layers build/host/test_pw_url build/host/test_pw_videoout_status build/host/test_pw_perf_hud \
            build/host/test_pw_videoout_quiesce build/host/test_pw_pad_switch \
            build/host/test_pw_children_run build/host/test_pw_children_wire build/host/test_pw_children_budget build/host/test_pw_children_dmem build/host/test_pw_children_log build/host/test_pw_log_redact build/host/test_pw_children_helper \
            build/host/test_pw_children_fault build/host/test_pw_wine_start build/host/test_pw_prx_elf \
            build/host/test_pw_wine_d3d_config build/host/test_pw_hid_ps5 build/host/test_pw_netctl build/host/test_pw_netctl_ps5 \
            > "$out/host_tests.log" 2>&1 || fail "fork host tests did not build"
        for test in test_pw_wine_launch test_pw_title_return test_pw_profile_catalog test_pw_wine_library \
                    test_pw_game_profile test_pw_wine_display test_pw_pad_ps5 test_pw_dualsense test_pw_stall \
                    test_pw_game_ini test_pw_wine_sink test_pw_title_sandbox test_pw_audio_mix \
                    test_pw_audio_ps5 test_pw_memory_guard test_pw_session_state test_pw_overlay test_pw_base_layers test_pw_url test_pw_videoout_status test_pw_perf_hud \
                    test_pw_videoout_quiesce test_pw_pad_switch test_pw_children_run test_pw_children_wire test_pw_children_budget test_pw_children_dmem test_pw_children_log test_pw_log_redact test_pw_children_helper \
                    test_pw_children_fault test_pw_wine_start test_pw_prx_elf \
                    test_pw_wine_d3d_config test_pw_hid_ps5 test_pw_netctl test_pw_netctl_ps5; do
            "$tree/build/host/$test" >> "$out/host_tests.log" 2>&1 || fail "fork host test failed: $test"
        done
        "$tree/build/host/test_pw_children_run" --cef >> "$out/host_tests.log" 2>&1 || fail "CEF helper lifecycle"
        if [[ -f $tree/tests/test_pw_child_refusal.c ]]; then
            make -C "$tree" -s CC=clang-18 build/host/test_pw_child_refusal >> "$out/host_tests.log" 2>&1 ||
                fail "helper memory refusal test did not build"
            "$tree/build/host/test_pw_child_refusal" >> "$out/host_tests.log" 2>&1 || fail "helper memory refusal"
        fi
        python3 "$tree/tests/test_native_contract.py" >> "$out/host_tests.log" 2>&1 || fail "native contract"
        python3 "$tree/tests/test_title_identity.py" >> "$out/host_tests.log" 2>&1 || fail "title identity"
        # Fork 0060 (upstream #698): every way out drains VideoOut's flips first.
        python3 "$tree/tests/test_display_quiesce_wiring.py" >> "$out/host_tests.log" 2>&1 || fail "display quiesce wiring"
    fi
    {
        echo "prospero-win: $PW_REPOSITORY $PW_COMMIT + $# patch(es)"
        echo "foundation: $FOUNDATION_REPOSITORY $FOUNDATION_COMMIT"
        echo "sdk: $SDK_ZIP $SDK_SHA256"
        echo "clang: $(clang-18 --version | head -1)"
        echo "pw_child.elf sdk: $PAYLOAD_SDK_REPOSITORY $PAYLOAD_SDK_COMMIT"
        echo "build_id: $(cat "$out/build_id.txt")"
    } > "$out/PROVENANCE.txt"
}

case $mode in
title)
    log "title: foundation"; foundation_ready
    log "title: fork build"
    shopt -s nullglob; patches=(/patches/*.patch); shopt -u nullglob
    [[ ${#patches[@]} -gt 0 ]] || fail "no patches in /patches"
    build_title /out/title "${patches[@]}"
    log "title: $(cut -c1-64 /out/title/SHA256SUMS)"
    ;;
intitle)
    log "intitle: foundation"; foundation_ready
    log "intitle: fork build (PW_IN_TITLE=1, PPSA99587)"
    shopt -s nullglob; patches=(/patches/*.patch); shopt -u nullglob
    [[ ${#patches[@]} -gt 0 ]] || fail "no patches in /patches"
    build_title /out/intitle "${patches[@]}"
    log "intitle: $(cut -c1-64 /out/intitle/SHA256SUMS)"
    ;;
control)
    log "control: foundation"; foundation_ready
    log "control: unpatched v0.2.0 build"
    build_title /out/control
    log "control: $(cut -c1-64 /out/control/SHA256SUMS)"
    ;;
lapy)
    : "${LAPY_REPOSITORY:?}" "${LAPY_COMMIT:?}" "${LAPY_TITLE:?}"
    sdk=$(payload_sdk_ready)
    fetch /work/prospero-win "$PW_REPOSITORY" "$PW_COMMIT"   # ps5log client (native/ps5log)
    fetch /work/lapy "$LAPY_REPOSITORY" "$LAPY_COMMIT"
    rm -rf /out/lapy; mkdir -p /out/lapy
    for title in "$LAPY_TITLE" PPSA99995; do
        log "lapy: helper for $title"
        (cd /work/lapy && PS5_PAYLOAD_SDK="$sdk" python3 tools/build_owned_daemon.py --sdk "$sdk" \
            --logging-client /work/prospero-win/native/ps5log --elf-helper --title "$title") \
            > "/out/lapy/build-$title.log" 2>&1 || { tail -20 "/out/lapy/build-$title.log" >&2; fail "lapy build $title"; }
        mkdir -p "/out/lapy/$title"
        cp "/work/lapy/build/owned_root_helper-$title/"{lapy.elf,lapy-manifest.json,manifest.json} "/out/lapy/$title/"
    done
    (cd /out/lapy && sha256sum */lapy.elf > SHA256SUMS)
    {
        echo "lapy: $LAPY_REPOSITORY $LAPY_COMMIT"
        echo "logging client: $PW_REPOSITORY $PW_COMMIT native/ps5log"
        echo "sdk: $PAYLOAD_SDK_REPOSITORY $PAYLOAD_SDK_COMMIT"
        echo "clang: $(clang-18 --version | head -1)"
    } > /out/lapy/PROVENANCE.txt
    log "lapy: $(tr '\n' ' ' < /out/lapy/SHA256SUMS)"
    ;;
*) fail "unknown mode $mode" ;;
esac
