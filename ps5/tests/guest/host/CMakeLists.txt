# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Press5elect
# Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
#
# Cemu-PS5 - the PC's headless driver for the CPU test program and the Title Mount Test (main.cpp). Added by src/CMakeLists.txt
# when CEMU_GUEST_TEST_HOST is on (the pc-core and pc-ps5abi presets). It runs the console's own
# frontend/GuestRun.cpp, HeadlessRenderer.cpp, GuestTestReport.cpp, TitleTest.cpp and diag/GuestCrash.cpp on Cemu's
# core libraries.

set(_ps5 "${CMAKE_SOURCE_DIR}/src/platform/ps5")
# libjpeg-turbo for Phone GamePad, as deps.lock pins it
set(CEMU_PS5_HOST_JPEG "${CMAKE_SOURCE_DIR}/.deps/host-jpeg" CACHE PATH "libjpeg-turbo for the PC (ps5/tests/phone/build-host-jpeg.sh)")
if(NOT EXISTS "${CEMU_PS5_HOST_JPEG}/lib/libturbojpeg.a")
	message(FATAL_ERROR "${CEMU_PS5_HOST_JPEG}/lib/libturbojpeg.a is missing: run ps5/tests/phone/build-host-jpeg.sh")
endif()
find_package(OpenSSL REQUIRED)
# the interface, all but the console's pad hub: the loading screen is drawn with it
file(GLOB _ps5Ui CONFIGURE_DEPENDS "${_ps5}/ui/*.cpp")
list(REMOVE_ITEM _ps5Ui "${_ps5}/ui/PadHubPS5.cpp")
add_executable(cemu-guest-host
	main.cpp
	HostWindowSystem.cpp
	live_settings.cpp
	play.cpp
	play.h
	play_script.cpp # frontend/StateSlots.cpp
	play_script.h
	"${_ps5}/frontend/GuestRun.cpp"
	"${_ps5}/frontend/HttpFetch.cpp"
	"${_ps5}/gfxpack/MiniJson.cpp"
	"${_ps5}/gfxpack/MiniZip.cpp"
	"${_ps5}/gfxpack/PackInstall.cpp"
	"${_ps5}/frontend/GuestTestReport.cpp"
	"${_ps5}/frontend/HeadlessRenderer.cpp"
	"${_ps5}/frontend/TitleTest.cpp"
	"${_ps5}/diag/GuestCrash.cpp"
	"${_ps5}/diag/StuckCore.cpp"
	"${_ps5}/vulkan/DrawCapture.cpp"
	"${_ps5}/vulkan/FrameCapture.cpp"
	"${_ps5}/vulkan/PadCapture.cpp"
	"${_ps5}/phone/PhoneGamePad.cpp"
	"${_ps5}/phone/PhoneServer.cpp"
	"${_ps5}/frontend/RealGamePad.cpp"
	"${_ps5}/gamepad/RadioFirmware.cpp"
	"${_ps5}/gamepad/Host.cpp"
	"${_ps5}/gamepad/Link.cpp"
	"${_ps5}/gamepad/LinkCrypto.cpp"
	"${_ps5}/gamepad/LinkKeys.cpp"
	"${_ps5}/gamepad/LinkNet.cpp"
	"${_ps5}/gamepad/PadEncoder.cpp"
	"${_ps5}/gamepad/PadInput.cpp"
	"${_ps5}/gamepad/PadPicture.cpp"
	"${_ps5}/gamepad/Rtl8821au.cpp"
	"${_ps5}/gamepad/Session.cpp"
	"${_ps5}/usb/UsbBus.cpp"
	launcher_game.cpp # frontend/GameSettingsServices.cpp, frontend/GraphicPackServices.cpp
	launcher_services.cpp # frontend/InputSetup.cpp, frontend/GameSettingsFile.cpp, frontend/AccountServices.cpp
	launcher_settings.cpp # frontend/LauncherConfig.cpp
	"${_ps5}/storage/CacheFile.cpp" # under Cemu's FileCache
	"${_ps5}/storage/SaveFile.cpp"
	"${_ps5}/storage/WriteHelper.cpp"
	launcher_mods.cpp # frontend/ModServices.cpp
	launcher_covers.cpp # frontend/CemuLibrary.cpp
	"${_ps5}/frontend/CoverCache.cpp"
	"${_ps5}/frontend/SystemFileCopy.cpp"
	launcher_saves.cpp # frontend/SaveServices.cpp
	launcher_online.cpp # frontend/OnlineFiles.cpp, frontend/OnlineSignIn.cpp
	launcher_states.cpp # frontend/StateFolder.cpp, frontend/NfcTags.cpp, storage/StateMove.cpp
	launcher_updates.cpp # frontend/UpdateServices.cpp
	"${_ps5}/updates/Package.cpp"
	"${_ps5}/saves/SaveWatch.cpp"
	"${_ps5}/saves/Saves.cpp"
	"${_ps5}/saves/ZipWriter.cpp"
	"${_ps5}/mods/Files.cpp"
	"${_ps5}/mods/Mods.cpp"
	"${_ps5}/mods/ZipFile.cpp"
	"${_ps5}/storage/DataFolder.cpp"
	launcher_loading.cpp # frontend/LoadingScreen.cpp
	${_ps5Ui}
	"${CMAKE_SOURCE_DIR}/ps5/third_party/qrcodegen/qrcodegen.cpp"
)
cemu_use_precompiled_header(cemu-guest-host)
set_source_files_properties(${_ps5Ui} "${CMAKE_SOURCE_DIR}/ps5/third_party/qrcodegen/qrcodegen.cpp" "${_ps5}/phone/PhoneServer.cpp"
	"${_ps5}/gamepad/Host.cpp" "${_ps5}/gamepad/Link.cpp" "${_ps5}/gamepad/LinkCrypto.cpp" "${_ps5}/gamepad/LinkKeys.cpp" "${_ps5}/gamepad/LinkNet.cpp" "${_ps5}/gamepad/PadEncoder.cpp" "${_ps5}/gamepad/PadInput.cpp" "${_ps5}/gamepad/PadPicture.cpp" "${_ps5}/gamepad/Rtl8821au.cpp" "${_ps5}/gamepad/Session.cpp" "${_ps5}/usb/UsbBus.cpp" PROPERTIES SKIP_PRECOMPILE_HEADERS ON)
set_source_files_properties("${_ps5}/gamepad/PadEncoder.cpp" "${_ps5}/gamepad/PadPicture.cpp" PROPERTIES COMPILE_OPTIONS -march=x86-64-v3) # the console's CPU
set_source_files_properties("${_ps5}/storage/SaveFile.cpp" PROPERTIES SKIP_PRECOMPILE_HEADERS ON COMPILE_DEFINITIONS CEMU_PS5_HOST_TEST)
target_include_directories(cemu-guest-host PRIVATE "${_ps5}" "${CMAKE_SOURCE_DIR}/dependencies/imgui" "${CMAKE_SOURCE_DIR}/ps5/third_party/qrcodegen" "${CEMU_PS5_HOST_JPEG}/include")
target_link_libraries(cemu-guest-host PRIVATE
	CemuAudio
	CemuCafe
	CemuCommon
	CemuComponents
	CemuConfig
	CemuGui
	CemuInput
	CemuResource
	CemuUtil
	imguiImpl
	ZLIB::ZLIB
	OpenSSL::Crypto
	"${CEMU_PS5_HOST_JPEG}/lib/libturbojpeg.a"
	PNG::PNG # --loading-out
)
if(UNIX AND NOT APPLE)
	target_link_options(cemu-guest-host PRIVATE -z noexecstack)
endif()
set_target_properties(cemu-guest-host PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/guest-test-host")
