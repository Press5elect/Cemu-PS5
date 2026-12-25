# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Press5elect
# Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
#
# Cemu-PS5 - the virtual file layer (network shares as paths, from Crux2) and Cemu's use of it (CemuVfs.h):
# CemuPS5Vfs, linked into CemuCommon for the console build and the PC guest-test host (src/Common/CMakeLists.txt).
# No Cemu headers and no precompiled header: the host tests (ps5/tests/vfs) build the same files.
# libsmb2 and libnfs: the console's from .deps/ps5 (ps5/tools/build-deps.sh); on a PC from
# CEMU_PS5_HOST_NET (ps5/tests/vfs/build-host-net.sh, default .deps/host-net), else the layer is built
# without its network backends (the memory backend and the tests of the layer above still work).
#
# The backends call libsmb2/libnfs and libsmb2/libnfs call back into ps5_vfs_net.cpp (the socket-buffer
# hook, renamed setsockopt): the two refer to each other, so the backend sources and the two archives
# go in one rescanned link group (on the console ps5/tools/link-title.sh already links in one group).

add_library(CemuPS5Vfs STATIC
	CemuVfs.cpp
	CemuVfs.h
	ps5_vfs.cpp
	ps5_vfs.h
	ps5_vfs_internal.h
	ps5_shares.cpp
	ps5_shares.h
	ps5_share_problem.h
	ps5_socket.h
)
target_include_directories(CemuPS5Vfs PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(CemuPS5Vfs PUBLIC ZArchive::zarchive)

set(_have_net OFF)
set(_net_includes "")
set(_net_archives "")
if(CEMU_PS5)
	set(_have_net ON)
	set(_net_includes "${CEMU_PS5_DEPS}/include")
	# the console links every archive in .deps/ps5/lib in one group (link-title.sh); nothing to add here
else()
	set(CEMU_PS5_HOST_NET "${CMAKE_SOURCE_DIR}/.deps/host-net" CACHE PATH "libsmb2 and libnfs for the PC (ps5/tests/vfs/build-host-net.sh)")
	if(EXISTS "${CEMU_PS5_HOST_NET}/lib/libsmb2.a" AND EXISTS "${CEMU_PS5_HOST_NET}/lib/libnfs.a")
		set(_have_net ON)
		set(_net_includes "${CEMU_PS5_HOST_NET}/include")
		add_library(ps5vfs_smb2 STATIC IMPORTED)
		set_target_properties(ps5vfs_smb2 PROPERTIES IMPORTED_LOCATION "${CEMU_PS5_HOST_NET}/lib/libsmb2.a")
		add_library(ps5vfs_nfs STATIC IMPORTED)
		set_target_properties(ps5vfs_nfs PROPERTIES IMPORTED_LOCATION "${CEMU_PS5_HOST_NET}/lib/libnfs.a")
		set(_net_archives ps5vfs_smb2 ps5vfs_nfs)
		message(STATUS "Cemu-PS5: network shares with ${CEMU_PS5_HOST_NET}")
	else()
		message(STATUS "Cemu-PS5: network shares without libsmb2/libnfs (ps5/tests/vfs/build-host-net.sh builds them)")
	endif()
endif()

if(_have_net)
	add_library(CemuPS5VfsNet STATIC ps5_vfs_smb.cpp ps5_vfs_nfs.cpp ps5_vfs_net.cpp)
	target_include_directories(CemuPS5VfsNet PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}" "${_net_includes}")
	target_compile_definitions(CemuPS5Vfs PRIVATE PS5VFS_HAVE_NETWORK)
	if(CEMU_PS5)
		# the title's link resolves libsmb2/libnfs from the one group; here only the backend objects
		target_link_libraries(CemuPS5Vfs PUBLIC CemuPS5VfsNet)
	else()
		# the backend objects and the two archives refer to each other: rescan them as a group
		target_link_libraries(CemuPS5Vfs PUBLIC "$<LINK_GROUP:RESCAN,CemuPS5VfsNet,${_net_archives}>")
	endif()
else()
	target_sources(CemuPS5Vfs PRIVATE ps5_vfs_nonet.cpp)
endif()
