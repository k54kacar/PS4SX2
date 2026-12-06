#!/usr/bin/env bash
# (AI-assisted) Build only PS4SX2, using its own source staging and build tree.
set -euo pipefail
repo="$(cd "$(dirname "$0")/../.." && pwd)"
stage="${VM_SOURCE_STAGE:-/root/ps4sx2-src}"
build="${VM_BUILD_DIR:-/root/ps4sx2-build}"
jobs="${1:-4}"
mkdir -p "$stage" "$repo/ps4/vm/build"
cd "$repo"
rsync -aR --exclude=.git --exclude=build --exclude='*.log' \
  common pcsx2 3rdparty bin/resources ps4/core ps4/compat ps4/vm \
  ps4/toolchain ps4/runtime ps4/deps/prefix "$stage/"
export OPENORBIS="${OPENORBIS:-/opt/pacbrew/ps4/openorbis}"
export PS4_SYSROOT="${PS4_SYSROOT:-/root/dolphinps4-build/sysroot}"
mesa="${PS4_MESA_BUILD:-/root/dolphinps4-build/build/mesa}"
# (AI-assisted) Optional paraLLEl-GS renderer (Arntzen-Software/parallel-gs, LGPL-3.0+): fetch the pinned
# commit with its Granite submodules, build the static libraries with the same toolchain, and pass
# their flags on to the emulator's CMake. PCSX2_VM_PGS=ON turns it on. Needs proper testing on the console.
pgs_args=()
if [ "${PCSX2_VM_PGS:-OFF}" = "ON" ]; then
  pgs_commit=cc6184af7e0c03da603045ca371ffa5dae9b0655
  pgs_src="${PGS_SRC:-${build}-pgs-src}"
  pgs_build="${PGS_BUILD:-${build}-pgs}"
  if [ "$(git -C "$pgs_src" rev-parse HEAD 2>/dev/null || true)" != "$pgs_commit" ]; then
    rm -rf -- "${pgs_src:?}"
    git init -q "$pgs_src"
    git -C "$pgs_src" fetch -q --depth 1 https://github.com/Arntzen-Software/parallel-gs "$pgs_commit"
    git -C "$pgs_src" checkout -q FETCH_HEAD
    git -C "$pgs_src" submodule update -q --init --recursive --depth 1
  fi
  # PS4 hooks for the shader precompilation threads (ps4/vm/pgs-ps4.patch); reapplied on a clean tree.
  git -C "$pgs_src" checkout -q -- .
  git -C "$pgs_src" apply "$stage/ps4/vm/pgs-ps4.patch"
  cmake -S "$pgs_src" -B "$pgs_build" -G Ninja \
    -DCMAKE_TOOLCHAIN_FILE="$stage/ps4/toolchain/ps4-love-modern.cmake" \
    -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_C_FLAGS_RELEASE="-O2 -DNDEBUG -march=btver2" \
    -DCMAKE_CXX_FLAGS_RELEASE="-O2 -DNDEBUG -march=btver2 -fexceptions" \
    -DPARALLEL_GS_STANDALONE=ON -DGRANITE_RENDERDOC_CAPTURE=OFF -DGRANITE_TOOLS=OFF \
    -DGRANITE_INSTALL_TARGETS=OFF -DGRANITE_VULKAN_DXGI_INTEROP=OFF
  cmake --build "$pgs_build" --target parallel-gs --parallel "$jobs"
  python3 "$stage/ps4/vm/pgs-flags.py" "$pgs_build" > "$pgs_build/pgs-flags.cmake"
  pgs_args=(-DPCSX2_VM_PGS=ON -DPGS_BUILD="$pgs_build")
fi
cmake -S "$stage/ps4/vm" -B "$build" -G Ninja \
  -DCMAKE_TOOLCHAIN_FILE="$stage/ps4/toolchain/ps4-love-modern.cmake" \
  -DCMAKE_BUILD_TYPE=Release -DPS4_MALLOC_REPLACE=ON -DPS4_PAID=0x3800000000000011 \
  -DPS4_MESA_BUILD="$mesa" \
  -DPCSX2_VM_JIT="${PCSX2_VM_JIT:-ON}" \
  -DPCSX2_VM_FASTMEM="${PCSX2_VM_FASTMEM:-ON}" \
  -DPCSX2_VM_MTVU="${PCSX2_VM_MTVU:-ON}" \
  "${pgs_args[@]}"
cmake --build "$build" --parallel "$jobs"
cp "$build/vm_boot" "$repo/ps4/vm/build/vm_boot"
cp "$build/vm_boot_eboot/eboot.bin" "$repo/ps4/vm/build/eboot.bin"
cp "$build/vm_boot_eboot/vm_boot.oelf" "$repo/ps4/vm/build/vm_boot.oelf"
