# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Press5elect
# Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
#
# Cemu-PS5 - the libraries of the console build, in place of the root CMakeLists.txt's find_package
# block (included from it when CEMU_PS5 is on). The static archives are ps5/tools/build-deps.sh's,
# in .deps/ps5 (CEMU_PS5_DEPS, set by ps5/cmake/ps5-toolchain.cmake). The targets carry the names
# upstream's lists link; the title itself is linked by ps5/tools/link-title.sh, which takes every
# archive in .deps/ps5/lib inside one group (Crux2's cmake/SearchForStuffPS5.cmake pattern).
# Not needed on the console and not built: RapidJSON and libzip (wxWidgets UI only), SDL3, cubeb,
# X11/GTK/Wayland, Boost.filesystem.

if(NOT CEMU_PS5_DEPS)
	get_filename_component(CEMU_PS5_DEPS "${CMAKE_CURRENT_LIST_DIR}/../../.deps/ps5" ABSOLUTE)
endif()
set(_d "${CEMU_PS5_DEPS}")
foreach(_need lib/libz.a lib/libzstd.a lib/libpng.a lib/libturbojpeg.a lib/libpugixml.a lib/libfmt.a lib/libglslang.a
		lib/libboost_nowide.a lib/libboost_program_options.a lib/libcrypto.a lib/libssl.a lib/libcurl.a
		include/glm/glm.hpp include/boost/version.hpp)
	if(NOT EXISTS "${_d}/${_need}")
		message(FATAL_ERROR "${_d}/${_need} is missing: run ps5/tools/build-deps.sh")
	endif()
endforeach()

function(cemu_ps5_lib name archive)
	add_library(${name} STATIC IMPORTED GLOBAL)
	set_target_properties(${name} PROPERTIES
		IMPORTED_LOCATION "${_d}/lib/${archive}"
		INTERFACE_INCLUDE_DIRECTORIES "${_d}/include")
endfunction()
function(cemu_ps5_headers name)
	add_library(${name} INTERFACE IMPORTED GLOBAL)
	set_target_properties(${name} PROPERTIES INTERFACE_INCLUDE_DIRECTORIES "${_d}/include")
endfunction()

# pthreads are libc's on the console (the link recipe wraps create/join/detach)
add_library(Threads::Threads INTERFACE IMPORTED GLOBAL)
set(Threads_FOUND TRUE)

cemu_ps5_lib(ZLIB::ZLIB libz.a)
cemu_ps5_lib(zstd::zstd libzstd.a)
cemu_ps5_lib(PNG::PNG libpng.a)
set_property(TARGET PNG::PNG PROPERTY INTERFACE_LINK_LIBRARIES ZLIB::ZLIB)
cemu_ps5_lib(TurboJPEG::turbojpeg libturbojpeg.a)
cemu_ps5_lib(pugixml::pugixml libpugixml.a)
cemu_ps5_lib(fmt::fmt libfmt.a)
cemu_ps5_headers(glm::glm)
cemu_ps5_lib(glslang::glslang libglslang.a)
add_library(glslang::SPIRV ALIAS glslang::glslang)
set(glslang_VERSION 16.7.0) # ps5/deps.lock GLSLANG_TAG; Cafe/CMakeLists.txt picks the target by it
cemu_ps5_headers(Boost::headers)
cemu_ps5_lib(Boost::nowide libboost_nowide.a)
cemu_ps5_lib(Boost::program_options libboost_program_options.a)
cemu_ps5_lib(OpenSSL::Crypto libcrypto.a)
cemu_ps5_lib(OpenSSL::SSL libssl.a)
set_property(TARGET OpenSSL::SSL PROPERTY INTERFACE_LINK_LIBRARIES OpenSSL::Crypto)
cemu_ps5_lib(CURL::libcurl libcurl.a)
set_target_properties(CURL::libcurl PROPERTIES
	INTERFACE_COMPILE_DEFINITIONS CURL_STATICLIB
	INTERFACE_LINK_LIBRARIES "OpenSSL::SSL;ZLIB::ZLIB;zstd::zstd")
