#!/bin/bash
# Build mp3-nx.nro (Max Payne 3) with devkitPro's toolchain on a Mac (Apple Silicon or Intel); on Linux the same steps with
# your distribution's packages instead of Homebrew (not tested).
#
# Once:
#   1. devkitPro: install the pkg from https://github.com/devkitPro/pacman/releases (or
#      https://devkitpro.org/wiki/Getting_Started), then:  sudo dkp-pacman -S switch-dev deko3d
#   2. Homebrew tools:  brew install cmake ninja python git
#   3. The Vulkan SDK (https://vulkan.lunarg.com/, for dxc and spirv-val: the shaders)
#
# Then, from the repository root, with the game/ folder tools/stage_sd.py made (the extracted disc with Title Update 6's
# default.xexp beside default.xex):
#   mp3/tools/build_mac.sh <game folder>
# It generates the code (tools/codegen.sh), the shaders (tools/shaders.sh, once) and the NRO:
#   mp3/out/sw/mp3.nro                   -> sdmc:/switch/mp3-nx/mp3-nx.nro
#   mp3/out/shaders/mp3_shaders.dslib    -> beside it
#   mp3/out/shaders/shadercache_dksh.bin  -> beside it
# SD=<folder> also copies those three there when they changed (for example SD=for_sd/switch/mp3-nx).
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
[ $# -eq 1 ] || { sed -n '2,18p' "$0" | sed 's/^# \{0,1\}//'; exit 1; }
GAME="$1"
export DEVKITPRO="${DEVKITPRO:-/opt/devkitpro}"
export PATH="$DEVKITPRO/tools/bin:$PATH"
JOBS="${JOBS:-$(getconf _NPROCESSORS_ONLN)}"

[ -x "$DEVKITPRO/devkitA64/bin/aarch64-none-elf-g++" ] || { echo "devkitA64 not found in $DEVKITPRO (step 1)"; exit 1; }
[ -f "$DEVKITPRO/libnx/lib/libdeko3d.a" ] || { echo "deko3d not installed: sudo dkp-pacman -S deko3d"; exit 1; }

cd "$ROOT"
if [ ! -f sdk/CMakeLists.txt ]; then
  echo "== sdk submodule"
  git submodule update --init sdk
fi
if [ ! -f sdk/thirdparty/uam/uam_api.h ]; then
  echo "== Switch third-party sources"
  (cd sdk && python3 tools/switch_setup.py)
fi

# Fixes to the SDK that the game needs and that are not upstream yet (mp3/sdk-patches/), in order. Several touch the
# same files, so a patch already applied cannot always be recognised by reverse-applying it alone once a later one is
# on top: what was applied is recorded in mp3/out/sdk-patches.applied (name and hash). A patch not recorded is
# applied, or recorded if it is already there (reverse-applies).
APPLIED="$ROOT/mp3/out/sdk-patches.applied"
mkdir -p "$ROOT/mp3/out"
touch "$APPLIED"
# The pinned SDK includes the historical patches through 0348. Later edits to
# the same lines make the old patches fail both forward and reverse checks.
sdk_has_0348=false
if git -C sdk merge-base --is-ancestor 937d63a29356d90cd960b2a274eec4af64d5b6ab HEAD 2>/dev/null; then
  sdk_has_0348=true
fi
for p in "$ROOT"/mp3/sdk-patches/*.patch; do
  [ -f "$p" ] || continue
  patch_name=${p##*/}
  if [[ $sdk_has_0348 == true && ${patch_name:0:4} < 0349 ]]; then continue; fi
  entry="$(basename "$p") $(shasum -a 256 "$p" | cut -d' ' -f1)"
  grep -qxF "$entry" "$APPLIED" && continue
  if git -C sdk apply --check "$p" 2>/dev/null; then
    echo "== sdk patch: $(basename "$p")"
    git -C sdk apply "$p"
  elif git -C sdk apply --reverse --check "$p" 2>/dev/null; then
    echo "== sdk patch already applied: $(basename "$p")"
  else
    echo "sdk patch $(basename "$p") does not apply to sdk/ (changed by hand, or an older version of it applied?)"
    exit 1
  fi
  echo "$entry" >> "$APPLIED"
done

"$ROOT/mp3/tools/codegen.sh" "$GAME"
if [ ! -f mp3/out/shaders/shadercache_dksh.bin ] || [ "${SHADERS:-0}" = 1 ]; then
  # No shader library yet (tools/shaders.sh: the RPF extractor is still to come): the NRO is built anyway, and the
  # console dumps the shaders it meets (shaders_dump/) for the next library.
  "$ROOT/mp3/tools/shaders.sh" "$GAME" || echo "warning: no shader library built (tools/shaders.sh)"
fi

# Configure only the first time (or with RECONFIGURE=1): afterwards Ninja re-runs CMake by itself when a CMake file
# changes.
if [ ! -f mp3/out/sw/build.ninja ] || [ "${RECONFIGURE:-0}" = 1 ]; then
  echo "== configure"
  # ccache (brew install ccache), when there: a unit compiled once is not compiled again in another build folder or
  # after a change that is undone; the PCH needs the sloppiness below.
  LAUNCHER=()
  if command -v ccache > /dev/null; then
    LAUNCHER=(-DCMAKE_C_COMPILER_LAUNCHER=ccache -DCMAKE_CXX_COMPILER_LAUNCHER=ccache)
  fi
  cmake -S mp3 -B mp3/out/sw -G Ninja -DCMAKE_BUILD_TYPE=Release "${LAUNCHER[@]}" \
    -DCMAKE_TOOLCHAIN_FILE="$ROOT/tools/switch/cmake/switch-devkitA64.cmake" \
    -DREXSDK_DIR="$ROOT/sdk" -DMP3_CODEGEN_DIR="$ROOT/mp3/out/codegen" -DREXGLUE_SWITCH_DEKO3D=ON
fi

export CCACHE_SLOPPINESS="${CCACHE_SLOPPINESS:-pch_defines,time_macros,include_file_mtime,include_file_ctime}"
export CCACHE_MAXSIZE="${CCACHE_MAXSIZE:-15G}"
echo "== build ($JOBS jobs)"
cmake --build mp3/out/sw -j "$JOBS"
ls -la mp3/out/sw/mp3.nro mp3/out/shaders/mp3_shaders.dslib mp3/out/shaders/shadercache_dksh.bin 2>/dev/null || true
# Every NRO's ELF is kept, named by the NRO's SHA-256 (first 16 digits): the console's rex_perfil.log and rex_crash.log
# give image offsets, and only the ELF of the very NRO that ran turns them into names (mp3/out/elf/README).
mkdir -p mp3/out/elf
cp mp3/out/sw/mp3 "mp3/out/elf/$(shasum -a 256 mp3/out/sw/mp3.nro | cut -c1-16).elf"
if [ -n "${SD:-}" ]; then
  mkdir -p "$SD"
  for f in sw/mp3.nro:mp3-nx.nro shaders/mp3_shaders.dslib:mp3_shaders.dslib \
           shaders/shadercache_dksh.bin:shadercache_dksh.bin; do
    [ -f "mp3/out/${f%%:*}" ] || continue
    cmp -s "mp3/out/${f%%:*}" "$SD/${f##*:}" || { cp "mp3/out/${f%%:*}" "$SD/${f##*:}"; echo "== copied ${f##*:} to $SD"; }
  done
fi
