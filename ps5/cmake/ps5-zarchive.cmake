# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Press5elect
# Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
#
# Cemu-PS5 - ZArchive with ps5/patches/ZArchive applied (included from the root CMakeLists.txt for the
# console build and the PC guest-test host). The submodule stays as upstream has it: it is copied into
# the build folder and patched there, again whenever the submodule's files or the patches change.
# The patch gives ZArchiveReader::OpenFromCallback, through which a .wua on a network share is read.

set(_za_src "${CMAKE_SOURCE_DIR}/dependencies/ZArchive")
set(_za_dst "${CMAKE_BINARY_DIR}/zarchive-ps5")
file(GLOB _za_patches "${CMAKE_SOURCE_DIR}/ps5/patches/ZArchive/*.patch")
list(SORT _za_patches)
file(GLOB_RECURSE _za_files "${_za_src}/CMakeLists.txt" "${_za_src}/cmake/*" "${_za_src}/include/*" "${_za_src}/src/*")
set(_za_key "")
foreach(_f ${_za_files} ${_za_patches})
	file(SHA256 "${_f}" _h)
	string(APPEND _za_key "${_f} ${_h}\n")
endforeach()
string(SHA256 _za_key "${_za_key}")
set(_za_stamp "${_za_dst}/.ps5-patched")
set(_za_have "")
if(EXISTS "${_za_stamp}")
	file(READ "${_za_stamp}" _za_have)
endif()
if(NOT _za_have STREQUAL _za_key)
	file(REMOVE_RECURSE "${_za_dst}")
	file(COPY "${_za_src}/" DESTINATION "${_za_dst}" PATTERN ".git" EXCLUDE)
	# patch, not git apply: inside the repository's build folder git apply would take the paths as the
	# repository's and skip them without a word
	find_program(CEMU_PS5_PATCH patch REQUIRED)
	foreach(_p ${_za_patches})
		execute_process(COMMAND "${CEMU_PS5_PATCH}" -p1 --forward --batch --quiet -i "${_p}"
			WORKING_DIRECTORY "${_za_dst}" RESULT_VARIABLE _r ERROR_VARIABLE _e)
		if(NOT _r EQUAL 0)
			message(FATAL_ERROR "ps5/patches/ZArchive: ${_p} does not apply: ${_e}")
		endif()
	endforeach()
	file(WRITE "${_za_stamp}" "${_za_key}")
endif()
add_subdirectory("${_za_dst}" "${CMAKE_BINARY_DIR}/dependencies/ZArchive" EXCLUDE_FROM_ALL)
