# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Press5elect
# Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
#
# Cemu-PS5 - the title's own code (CemuPS5), built when CEMU_PS5 is on (src/CMakeLists.txt adds this
# directory in place of CemuBin). The title is not linked by CMake: the console's link is PS5_Vulkan's
# recipe (RADV whole, the heap and thread wraps, the libc names bound to the platform layer), run by
# ps5/tools/link-title.sh on the archives listed in ${CMAKE_BINARY_DIR}/ps5-link-inputs.txt.
# FiberPS5, FiberContext, MemMapperPS5, GuestMapper and SystemInfoPS5 go into CemuUtil (src/util/CMakeLists.txt);
# the recompiler's host-call thunks (cpu/AbiThunks.cpp) into CemuCafe (src/Cafe/CMakeLists.txt).

# The build identity: ps5/tools/build.sh writes the real header before each build; a configure
# without it gets a placeholder that says so.
set(CEMU_PS5_GENERATED "${CMAKE_BINARY_DIR}/ps5-generated")
if(NOT EXISTS "${CEMU_PS5_GENERATED}/cemu_ps5_identity.h")
	file(WRITE "${CEMU_PS5_GENERATED}/cemu_ps5_identity.h"
		"// placeholder: ps5/tools/build.sh writes the build identity\n"
		"#define CEMU_PS5_VERSION \"0.0.0\"\n"
		"#define CEMU_PS5_BUILD_IDENTITY \"unidentified (not built by ps5/tools/build.sh)\"\n"
		"#define CEMU_PS5_SOURCE_REVISION \"unknown\"\n"
		"#define CEMU_PS5_SOURCE_DIRTY 1\n"
		"#define CEMU_PS5_IS_RELEASE 0\n"
		"#define CEMU_PS5_BUILD_DATE \"unknown\"\n"
		"#define CEMU_PS5_CEMU_REVISION \"unknown\"\n"
		"#define CEMU_PS5_PIN_SDK \"unknown\"\n"
		"#define CEMU_PS5_PIN_VULKAN \"unknown\"\n"
		"#define CEMU_PS5_PIN_MESA \"unknown\"\n"
		"#define CEMU_PS5_RADV_SHA256 \"unknown\"\n")
endif()

# The launcher (ui/, ps5/docs/FRONTEND.md): no Cemu headers, no precompiled header (the PC preview,
# ps5/tests/ui-preview, builds the same files without Cemu).
add_library(CemuPS5Ui STATIC
	ui/AccountPage.cpp
	ui/ArtworkLoader.cpp
	ui/Controllers.cpp
	ui/DrawKit.cpp
	ui/DataFolderPage.cpp
	ui/Folders.cpp
	ui/Fonts.cpp
	ui/GameSettings.cpp
	ui/GameSettingsPage.cpp
	ui/GraphicPacks.cpp
	ui/PhonePad.cpp
	ui/ShaderCaches.cpp
	ui/ModsPage.cpp
	ui/SavesPage.cpp
	ui/StatesPage.cpp
	ui/UpdatePage.cpp
	ui/SystemUpdates.cpp
	"${CMAKE_SOURCE_DIR}/ps5/third_party/qrcodegen/qrcodegen.cpp"
	ui/Icons.cpp
	ui/Image.cpp
	ui/InGameMenu.cpp
	ui/QuickLayout.h
	ui/Input.cpp
	ui/Pointer.cpp
	ui/Launcher.cpp
	ui/Library.cpp
	ui/OnScreenKeyboard.cpp
	ui/PadHubPS5.cpp
	ui/Screens.cpp
	ui/Settings.cpp
	ui/TextEntry.cpp
	ui/Theme.cpp
	ui/Widgets.cpp
	ui/WiiUHome.cpp
	ui/WiiUIcons.cpp
	ui/WiiUInGame.cpp
	ui/ControllerArt.cpp
)
target_include_directories(CemuPS5Ui PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_include_directories(CemuPS5Ui PRIVATE "${CMAKE_SOURCE_DIR}/dependencies/imgui")
target_include_directories(CemuPS5Ui PRIVATE "${CMAKE_SOURCE_DIR}/ps5/third_party/qrcodegen")
# Dear ImGui is built with ImTextureID=void* (src/imgui/CMakeLists.txt): the launcher sees the same
# definition, or the two would disagree on ImDrawCmd's layout.
target_compile_definitions(CemuPS5Ui PUBLIC "ImTextureID=void*")
target_link_libraries(CemuPS5Ui PRIVATE PNG::PNG)

add_library(CemuPS5 STATIC
	sys/clock.c
	sys/libc_wraps.c
	sys/netdb.cpp
	sys/clock.h
	sys/crt.cpp
	sys/compat.cpp
	sys/crt.h
	sys/threads.cpp
	sys/threads.h
	sys/SystemModules.cpp
	sys/SystemModules.h
	sys/Sandbox.cpp
	sys/Sandbox.h
	"${CMAKE_SOURCE_DIR}/ps5/elevation/elevation.cpp"
	cpu/fp_env.cpp
	cpu/fp_env.h
	cpu/ThreadLayout.cpp
	cpu/ThreadLayout.h
	cpu/JitState.cpp
	cpu/JitState.h
	diag/bootlog.cpp
	diag/bootlog.h
	diag/cemu_log.cpp
	diag/crash.cpp
	diag/crash.h
	diag/GuestCrash.cpp
	diag/GuestCrash.h
	diag/Profiler.cpp
	diag/Profiler.h
	diag/ProfileFold.h
	diag/StuckCore.cpp
	diag/StuckCore.h
	diag/selftest.cpp
	diag/selftest.h
	frontend/App.cpp
	frontend/AccountServices.cpp
	frontend/AccountServices.h
	frontend/CemuLibrary.cpp
	frontend/CemuLibrary.h
	frontend/CoverCache.cpp
	frontend/CoverCache.h
	frontend/CpuTest.cpp
	frontend/CpuTest.h
	frontend/DataFolderServices.cpp
	frontend/DataFolderServices.h
	frontend/FolderServices.cpp
	frontend/FolderServices.h
	frontend/FolderJobs.h
	frontend/GameSession.cpp
	frontend/GraphicPackServices.cpp
	frontend/InGameServices.cpp
	frontend/InGameServices.h
	frontend/NfcTags.cpp
	frontend/NfcTags.h
	frontend/StateFolder.cpp
	frontend/StateFolder.h
	frontend/StateSlots.cpp
	frontend/StateSlots.h
	frontend/GraphicPackServices.h
	frontend/HttpFetch.cpp
	frontend/HttpFetch.h
	frontend/PhoneServices.cpp
	frontend/PhoneServices.h
	frontend/ShaderCacheServices.cpp
	frontend/ShaderCacheServices.h
	gfxpack/MiniJson.cpp
	gfxpack/MiniZip.cpp
	gfxpack/PackInstall.cpp
	shadercache/CacheInstall.cpp
	shadercache/CacheInstall.h
	frontend/ModServices.cpp
	frontend/ModServices.h
	frontend/SaveServices.cpp
	frontend/SaveServices.h
	frontend/UpdateServices.cpp
	frontend/UpdateServices.h
	frontend/TitleUpdateServices.cpp
	frontend/TitleUpdateServices.h
	updates/ChangeLog.cpp
	updates/ChangeLog.h
	updates/Package.cpp
	updates/Package.h
	updates/TitleUpdate.cpp
	updates/TitleUpdate.h
	saves/SaveWatch.cpp
	saves/SaveWatch.h
	saves/Saves.cpp
	saves/Saves.h
	saves/ZipWriter.cpp
	saves/ZipWriter.h
	mods/Files.cpp
	mods/Files.h
	mods/Mods.cpp
	mods/Mods.h
	mods/ZipFile.cpp
	mods/ZipFile.h
	frontend/GameSession.h
	frontend/GameSettingsFile.cpp
	frontend/GameSettingsFile.h
	frontend/GameSettingsServices.cpp
	frontend/GameSettingsServices.h
	frontend/RendererLifetime.h
	frontend/KeysText.h
	frontend/OnlineFiles.cpp
	frontend/OnlineSignIn.cpp
	frontend/SystemFileCopy.cpp
	frontend/SystemFileCopy.h
	frontend/Globals.cpp
	frontend/GuestRun.cpp
	frontend/GuestRun.h
	frontend/GuestTestReport.cpp
	frontend/GuestTestReport.h
	frontend/HeadlessRenderer.cpp
	frontend/HeadlessRenderer.h
	frontend/Init.cpp
	frontend/Init.h
	frontend/InputSetup.cpp
	frontend/InputSetup.h
	frontend/BluetoothFirmware.cpp
	frontend/BluetoothFirmware.h
	frontend/RealRemotes.cpp
	frontend/RemotePads.cpp
	frontend/RemotePads.h
	frontend/RealRemotes.h
	frontend/LauncherConfig.cpp
	frontend/LauncherConfig.h
	frontend/TestRequest.cpp
	frontend/TestRequest.h
	frontend/TitleTest.cpp
	frontend/TitleTest.h
	storage/CacheFile.cpp
	storage/CacheFile.h
	storage/DataFolder.cpp
	storage/DataFolder.h
	storage/SaveFile.cpp
	storage/StateMove.cpp
	storage/StateMove.h
	storage/SaveFile.h
	storage/WriteHelper.cpp
	storage/WriteHelper.h
	storage/WritePolicy.cpp
	storage/WritePolicy.h
	storage/WriteWraps.cpp
	frontend/LauncherDisplay.cpp
	frontend/LauncherDisplay.h
	frontend/LoadingScreen.cpp
	frontend/LoadingScreen.h
	frontend/WindowSystemPS5.cpp
	frontend/WindowSystemPS5.h
	vulkan/CapabilityDump.cpp
	vulkan/CapabilityDump.h
	vulkan/Display.cpp
	vulkan/Display.h
	vulkan/RadvEnv.cpp
	vulkan/RadvEnv.h
	vulkan/Refresh.cpp
	vulkan/Refresh.h
	vulkan/DrawCapture.cpp
	vulkan/DrawCapture.h
	vulkan/FrameCapture.cpp
	vulkan/PadCapture.cpp
	vulkan/PadCapture.h
	vulkan/PadPictureHook.h
	frontend/RealGamePad.cpp
	frontend/RealGamePad.h
	gamepad/Host.cpp
	gamepad/Host.h
	gamepad/Link.cpp
	gamepad/Link.h
	gamepad/LinkCrypto.cpp
	gamepad/LinkCrypto.h
	gamepad/LinkKeys.cpp
	gamepad/LinkKeys.h
	gamepad/LinkNet.cpp
	gamepad/LinkNet.h
	gamepad/PadCabac.h
	gamepad/RadioFirmware.cpp
	gamepad/RadioFirmware.h
	gamepad/Rtl8821au.cpp
	gamepad/Rtl8821au.h
	gamepad/Rtl8821auTables.h
	gamepad/PadEncoder.cpp
	gamepad/PadEncoder.h
	gamepad/PadInput.cpp
	gamepad/PadInput.h
	gamepad/PadPicture.cpp
	gamepad/Session.cpp
	gamepad/Session.h
	phone/PhoneGamePad.cpp
	phone/PhoneGamePad.h
	phone/PhonePage.h
	phone/PhoneServer.cpp
	phone/PhoneServer.h
	phone/PhoneTouch.h
	vulkan/RendererAccess.cpp
	vulkan/RendererAccess.h
	vulkan/ScreenLayout.h
)
cemu_use_precompiled_header(CemuPS5)
# The clock is C (Crux2's, unchanged in its arithmetic): Cemu's precompiled header is C++.
set_source_files_properties(sys/clock.c sys/libc_wraps.c phone/PhoneServer.cpp gamepad/Host.cpp gamepad/Link.cpp
	gamepad/LinkCrypto.cpp gamepad/LinkKeys.cpp gamepad/LinkNet.cpp gamepad/PadEncoder.cpp
	gamepad/PadInput.cpp gamepad/PadPicture.cpp gamepad/Rtl8821au.cpp gamepad/Session.cpp PROPERTIES SKIP_PRECOMPILE_HEADERS ON)
target_include_directories(CemuPS5 PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}" "${CEMU_PS5_GENERATED}")
# For the core's headers only: the archives are linked by link-title.sh.
target_link_libraries(CemuPS5 PRIVATE
	CemuPS5Ui
	imguiImpl
	CemuAudio
	CemuCafe
	CemuCommon
	CemuComponents
	CemuConfig
	CemuGui
	CemuInput
	CemuUtil
	OpenSSL::Crypto
	TurboJPEG::turbojpeg
)

# Everything the title is linked from, in one list for ps5/tools/link-title.sh (one archive a line;
# CemuPS5 first, linked whole). The third-party archives are .deps/ps5/lib's. CemuPS5VfsNet holds the SMB
# and NFS backends (it calls libsmb2/libnfs, which call back into it): it is in the link group here, and
# the two archives come from .deps/ps5/lib; on the console it always exists (the vfs CMake builds it for
# CEMU_PS5).
set(_cemu_ps5_archives CemuPS5 CemuPS5Ui CemuCafe CemuAudio CemuInput CemuConfig CemuComponents CemuResource imguiImpl
	CemuUtil CemuCommon CemuPS5Vfs zarchive ih264d)
# The SMB/NFS backends are a separate archive when the layer has them (always on the console); without
# them (a build with no libsmb2/libnfs) the layer carries the stubs in CemuPS5Vfs and there is nothing to add.
if(TARGET CemuPS5VfsNet)
	list(INSERT _cemu_ps5_archives 12 CemuPS5VfsNet) # after CemuPS5Vfs, inside the link group
endif()
set(_cemu_ps5_lines "")
foreach(_t ${_cemu_ps5_archives})
	string(APPEND _cemu_ps5_lines "$<TARGET_FILE:${_t}>\n")
endforeach()
file(GENERATE OUTPUT "${CMAKE_BINARY_DIR}/ps5-link-inputs.txt" CONTENT "${_cemu_ps5_lines}")

# `cmake --build` builds every archive the link needs.
add_custom_target(CemuPS5Archives ALL DEPENDS ${_cemu_ps5_archives})
