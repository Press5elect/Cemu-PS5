add_library(CemuCommon 
  betype.h
  CafeStaticVar.cpp
  CafeStaticVar.h
  cpu_features.cpp
  cpu_features.h
  enumFlags.h
  ExceptionHandler/ExceptionHandler.cpp
  ExceptionHandler/ExceptionHandler.h
  FileStream.h
  GLInclude/glext.h
  GLInclude/glFunctions.h
  GLInclude/GLInclude.h
  GLInclude/glxext.h
  GLInclude/khrplatform.h
  GLInclude/wglext.h
  MemPtr.h
  platform.h
  precompiled.cpp
  precompiled.h
  socket.h
  StackAllocator.h
  SysAllocator.cpp
  SysAllocator.h
  CafeString.h
  version.h
)

set_property(TARGET CemuCommon PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

if(WIN32)
	target_sources(CemuCommon PRIVATE
		windows/platform.cpp
		windows/platform.h
		windows/FileStream_win32.cpp
		ExceptionHandler/ExceptionHandler_win32.cpp
	)
else()
target_sources(CemuCommon
PRIVATE
    unix/date.h
    unix/fast_float.h
    unix/platform.cpp
    unix/platform.h
    unix/FileStream_unix.cpp
    unix/FileStream_unix.h
)
if(NOT CEMU_PS5) # PS5: ExceptionHandler_Init is src/platform/ps5/diag/crash.cpp
	target_sources(CemuCommon PRIVATE ExceptionHandler/ExceptionHandler_posix.cpp)
endif()
endif()

if(LINUX)
	target_sources(CemuCommon PRIVATE
		ExceptionHandler/ELFSymbolTable.cpp
		ExceptionHandler/ELFSymbolTable.h
	)
endif()

# CemuCommon always builts the precompiled header
target_precompile_headers(CemuCommon PRIVATE precompiled.h)
target_include_directories(CemuCommon PUBLIC "../")

target_link_libraries(CemuCommon PRIVATE
	glm::glm
)

if (UNIX AND NOT APPLE AND NOT CEMU_PS5) # PS5: no X11
	target_link_libraries(CemuCommon PRIVATE X11::X11 X11::Xrender X11::Xutil)
endif()

# PUBLIC because:
# - boost/nowide/convert.hpp is included in precompiled.h
# - boost/predef/os.h is included in platform.h
# - fmt/core.h is included in precompiled.h
target_link_libraries(CemuCommon PUBLIC
	Threads::Threads # necessary because some targets may need -pthreads
	Boost::nowide
	Boost::headers
	fmt::fmt
)

if(CEMU_PS5 OR CEMU_GUEST_TEST_HOST)
	# PS5: the virtual file layer (network shares) FileStream reads through (src/platform/ps5/vfs)
	add_subdirectory("${CMAKE_SOURCE_DIR}/src/platform/ps5/vfs" "${CMAKE_BINARY_DIR}/ps5-vfs")
	target_link_libraries(CemuCommon PUBLIC CemuPS5Vfs)
endif()
