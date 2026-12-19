# (AI-assisted) LLVM's profile runtime (compiler-rt/lib/profile) for a PlayTuned record build
# (PCSX2_VM_PGO=record), compiled with the same clang and PS4 flags as the app. It must come from
# the same LLVM release as the compiler (the raw counts format changes between releases), so CI
# fetches compiler-rt at the tag of the installed clang-21 and passes it as PCSX2_VM_PGO_RT_SRC.
# Based on PS5SX2's ps5/playtuned/build_profile_rt.sh (Swordpdf/PS5SX2, GPL-3.0-or-later).
#
# Two of LLVM's files are copied into the build tree and changed for the PS4 (LLVM's own files stay
# as they are):
#  - InstrProfilingUtil.c: no procctl (FreeBSD's PROC_PDEATHSIG calls before every write). The
#    OpenOrbis headers have no sys/procctl.h, and a PS4 app has no parent process that could kill it.
#  - InstrProfilingPlatformLinux.c: no binary IDs, which are read from the ELF header in memory
#    (__ehdr_start); the PS4 loader need not map it. The runtime's fallback writes none.

set(_rt_src "${PCSX2_VM_PGO_RT_SRC}/compiler-rt")
set(_rt_lib "${_rt_src}/lib/profile")
if(NOT EXISTS "${_rt_lib}/InstrProfiling.c" OR NOT EXISTS "${_rt_src}/include/profile/InstrProfData.inc")
  message(FATAL_ERROR "PCSX2_VM_PGO=record needs LLVM's compiler-rt sources in PCSX2_VM_PGO_RT_SRC "
    "(compiler-rt/lib/profile and compiler-rt/include/profile); got '${PCSX2_VM_PGO_RT_SRC}'")
endif()
set(_rt_patched "${CMAKE_BINARY_DIR}/playtuned-rt")
file(MAKE_DIRECTORY "${_rt_patched}")

file(READ "${_rt_lib}/InstrProfilingUtil.c" _util)
string(REGEX MATCHALL "defined\\(__FreeBSD__\\)" _freebsd "${_util}")
list(LENGTH _freebsd _freebsd_count)
if(NOT _freebsd_count EQUAL 3)
  message(FATAL_ERROR "InstrProfilingUtil.c changed: expected 3 FreeBSD branches, found ${_freebsd_count}")
endif()
string(REPLACE "defined(__FreeBSD__)" "(defined(__FreeBSD__) && !defined(PS4SX2_PROFILE_RT))" _util "${_util}")
file(WRITE "${_rt_patched}/InstrProfilingUtil.c" "${_util}")

file(READ "${_rt_lib}/InstrProfilingPlatformLinux.c" _platform)
string(FIND "${_platform}" "\n#ifdef NT_GNU_BUILD_ID\n" _build_id_pos)
if(_build_id_pos EQUAL -1)
  message(FATAL_ERROR "InstrProfilingPlatformLinux.c changed: no '#ifdef NT_GNU_BUILD_ID' line")
endif()
string(REPLACE "\n#ifdef NT_GNU_BUILD_ID\n" "\n#if defined(NT_GNU_BUILD_ID) && !defined(PS4SX2_PROFILE_RT)\n" _platform "${_platform}")
file(WRITE "${_rt_patched}/InstrProfilingPlatformLinux.c" "${_platform}")

add_library(ps4_profile_rt STATIC
  "${_rt_lib}/InstrProfiling.c"
  "${_rt_lib}/InstrProfilingBuffer.c"
  "${_rt_lib}/InstrProfilingFile.c"
  "${_rt_lib}/InstrProfilingInternal.c"
  "${_rt_lib}/InstrProfilingMerge.c"
  "${_rt_lib}/InstrProfilingMergeFile.c"
  "${_rt_lib}/InstrProfilingNameVar.c"
  "${_rt_lib}/InstrProfilingValue.c"
  "${_rt_lib}/InstrProfilingVersionVar.c"
  "${_rt_lib}/InstrProfilingWriter.c"
  "${_rt_lib}/InstrProfilingRuntime.cpp"
  "${_rt_patched}/InstrProfilingUtil.c"
  "${_rt_patched}/InstrProfilingPlatformLinux.c"
  "${CMAKE_CURRENT_LIST_DIR}/standins.c")
target_include_directories(ps4_profile_rt PRIVATE "${_rt_lib}" "${_rt_src}/include")
# No COMPILER_RT_HAS_FCNTL_LCK / UNAME: file locking is only for the merge-on-write mode (%m) and
# the host name only for %h, neither of which PS4SX2 uses (standins.c gives the host name).
# __ORBIS__ is undefined for these files: in LLVM it means Sony's own PS4 toolchain, for which the
# runtime replaces getenv/setenv/fork with empty static functions; OpenOrbis' libc has the real ones.
target_compile_definitions(ps4_profile_rt PRIVATE COMPILER_RT_HAS_ATOMICS=1 PS4SX2_PROFILE_RT=1)
target_compile_options(ps4_profile_rt PRIVATE -U__ORBIS__ -O2 -fno-profile-instr-generate -ffunction-sections -fdata-sections
  -Wno-unused-parameter "$<$<COMPILE_LANGUAGE:C>:-std=gnu11>"
  "$<$<COMPILE_LANGUAGE:CXX>:-fno-exceptions>" "$<$<COMPILE_LANGUAGE:CXX>:-fno-rtti>")
