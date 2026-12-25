# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Press5elect
# Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
#
# Cemu-PS5 - CMake toolchain for the console (x86_64-sie-ps5).
#
#   cmake --preset ps5-release            (CMakePresets.json names this file)
#
# The compilers are the payload SDK fork's wrappers (<sdk>/bin/prospero-clang, prospero-clang++),
# included through the SDK's own toolchain file (<sdk>/toolchain/prospero.cmake), as the
# ps5-homebrew toolchain reference's CMake example does. They add exactly what PS5_Vulkan's
# tooling/prospero-clang18 adds (target x86_64-sie-ps5, the SDK as sysroot, libc++ headers, and the
# four mandatory flags -femulated-tls -fno-plt -fno-stack-protector -fdenormal-fp-math=ieee);
# link-title.sh uses prospero-clang18 for PS5_Vulkan's CRT, as PS5_VulkanTemplate does.
#
# CMAKE_SYSTEM_NAME is FreeBSD (the SDK's choice): CMake then sets UNIX and BSD ("FreeBSD"), not
# LINUX or APPLE. Cemu's CMake files test CEMU_PS5 before UNIX/BSD wherever the two differ. The
# compiler defines both __PROSPERO__ and __FreeBSD__, so C++ guards test __PROSPERO__ first.

# The SDK: PS5_PAYLOAD_SDK if set (ps5/tools/build.sh exports the pinned one), else the one
# ps5/tools/setup-sdk.sh installs. Either way it must be the revision ps5/deps.lock pins
# (PS5_PAYLOAD_SDK), which the SDK records in .ps5-sdk-revision: another SDK in the environment
# would otherwise build the title silently.
if(DEFINED ENV{PS5_PAYLOAD_SDK} AND NOT "$ENV{PS5_PAYLOAD_SDK}" STREQUAL "")
	set(_cemu_ps5_sdk "$ENV{PS5_PAYLOAD_SDK}")
else()
	get_filename_component(_cemu_ps5_sdk "${CMAKE_CURRENT_LIST_DIR}/../../.deps/native/ps5-payload-sdk" ABSOLUTE)
endif()
if(NOT EXISTS "${_cemu_ps5_sdk}/toolchain/prospero.cmake")
	message(FATAL_ERROR "No PS5 payload SDK at ${_cemu_ps5_sdk}: run ps5/tools/setup-sdk.sh (or ps5/tools/bootstrap.sh)")
endif()
file(STRINGS "${CMAKE_CURRENT_LIST_DIR}/../deps.lock" _cemu_ps5_sdk_pin REGEX "^PS5_PAYLOAD_SDK=[0-9a-f]+")
string(REGEX REPLACE "^PS5_PAYLOAD_SDK=([0-9a-f]+).*" "\\1" _cemu_ps5_sdk_pin "${_cemu_ps5_sdk_pin}")
set(_cemu_ps5_sdk_revision "")
if(EXISTS "${_cemu_ps5_sdk}/.ps5-sdk-revision")
	file(STRINGS "${_cemu_ps5_sdk}/.ps5-sdk-revision" _cemu_ps5_sdk_revision LIMIT_COUNT 1)
	string(STRIP "${_cemu_ps5_sdk_revision}" _cemu_ps5_sdk_revision)
	string(REGEX REPLACE "\\+.*" "" _cemu_ps5_sdk_revision "${_cemu_ps5_sdk_revision}") # "+<digest of ps5/patches/PS5_PayloadSDK>"
endif()
if(NOT _cemu_ps5_sdk_revision STREQUAL _cemu_ps5_sdk_pin)
	message(FATAL_ERROR "The PS5 payload SDK at ${_cemu_ps5_sdk} is revision '${_cemu_ps5_sdk_revision}', "
		"ps5/deps.lock pins '${_cemu_ps5_sdk_pin}': run ps5/tools/setup-sdk.sh, or unset PS5_PAYLOAD_SDK")
endif()
include("${_cemu_ps5_sdk}/toolchain/prospero.cmake")

# The prospero toolchain turns verbose makefiles on; keep build logs readable.
set(CMAKE_VERBOSE_MAKEFILE OFF CACHE BOOL "" FORCE)

set(CEMU_PS5 ON CACHE BOOL "Build the PlayStation 5 title (set by ps5/cmake/ps5-toolchain.cmake)" FORCE)

# The cross-built libraries (ps5/tools/build-deps.sh) are found here.
get_filename_component(CEMU_PS5_DEPS "${CMAKE_CURRENT_LIST_DIR}/../../.deps/ps5" ABSOLUTE)
set(CEMU_PS5_DEPS "${CEMU_PS5_DEPS}" CACHE PATH "Prefix of the cross-built PS5 libraries")
list(APPEND CMAKE_FIND_ROOT_PATH "${CEMU_PS5_DEPS}")
list(APPEND CMAKE_PREFIX_PATH "${CEMU_PS5_DEPS}")

# Project flags on top of the wrappers' mandatory ones (ps5-homebrew toolchain reference):
#   -fno-omit-frame-pointer   console backtraces are frame-pointer walks (crash reporter)
#   -ffunction-sections/-fdata-sections   a large link; keeps it smaller
#   -march=znver2             the console's CPU is Zen 2
#   -ffp-contract=off         a*b+c stays two roundings, as in PC Cemu (built without FMA) and as the
#                             recompiler emits it; Zen 2 has FMA, and clang would fuse it in the interpreter
set(_cemu_ps5_flags "-fno-omit-frame-pointer -ffunction-sections -fdata-sections -march=znver2 -ffp-contract=off")
set(CMAKE_C_FLAGS_INIT "${_cemu_ps5_flags}")
set(CMAKE_CXX_FLAGS_INIT "${_cemu_ps5_flags}")
set(CMAKE_ASM_FLAGS_INIT "-fno-omit-frame-pointer")
