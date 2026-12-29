add_library(CemuInput
	InputManager.cpp
	InputManager.h
	ControllerFactory.cpp
	ControllerFactory.h
	api/ControllerState.h
	api/Controller.cpp
	api/Controller.h
	api/ControllerState.cpp
	api/InputAPI.h
	api/ControllerProvider.h
	api/DSU/DSUController.h
	api/DSU/DSUControllerProvider.cpp
	api/DSU/DSUController.cpp
	api/DSU/DSUControllerProvider.h
	api/DSU/DSUMessages.h
	api/DSU/DSUMessages.cpp
	api/Keyboard/KeyboardControllerProvider.h
	api/Keyboard/KeyboardControllerProvider.cpp
	api/Keyboard/KeyboardController.cpp
	api/Keyboard/KeyboardController.h
	emulated/ProController.cpp
	emulated/EmulatedController.h
	emulated/EmulatedController.cpp
	emulated/ProController.h
	emulated/WPADController.cpp
	emulated/WPADController.h
	emulated/WiimoteController.h
	emulated/VPADController.cpp
	emulated/WiimoteController.cpp
	emulated/VPADController.h
	emulated/ClassicController.cpp
	emulated/ClassicController.h
)

set_property(TARGET CemuInput PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

cemu_use_precompiled_header(CemuInput)

if (ENABLE_LIBUSB)
	target_sources(CemuInput PRIVATE
		api/GameCube/GameCubeController.cpp
		api/GameCube/GameCubeControllerProvider.h
		api/GameCube/GameCubeControllerProvider.cpp
		api/GameCube/GameCubeController.h
	)
endif()

if(WIN32)
	# XInput
	target_sources(CemuInput PRIVATE
		api/XInput/XInputControllerProvider.cpp
		api/XInput/XInputControllerProvider.h
		api/XInput/XInputController.cpp
		api/XInput/XInputController.h
	)

	# DirectInput
	target_sources(CemuInput PRIVATE
		api/DirectInput/DirectInputControllerProvider.cpp
		api/DirectInput/DirectInputController.h
		api/DirectInput/DirectInputControllerProvider.h
		api/DirectInput/DirectInputController.cpp
	)
endif()

if (HAS_WIIMOTE)
	target_sources(CemuInput PRIVATE
			api/Wiimote/WiimoteControllerProvider.h
			api/Wiimote/WiimoteControllerProvider.cpp
			api/Wiimote/WiimoteMessages.h
			api/Wiimote/NativeWiimoteController.h
			api/Wiimote/NativeWiimoteController.cpp
			api/Wiimote/WiimoteDevice.h
	)
	if (ENABLE_HIDAPI)
		target_sources(CemuInput PRIVATE
				api/Wiimote/hidapi/HidapiWiimote.cpp
				api/Wiimote/hidapi/HidapiWiimote.h)
	endif ()

	if (ENABLE_BLUEZ)
		target_sources(CemuInput PRIVATE
				api/Wiimote/l2cap/L2CapWiimote.cpp
				api/Wiimote/l2cap/L2CapWiimote.h)
	endif()
endif ()


if(ENABLE_SDL)
	target_sources(CemuInput PRIVATE
		api/SDL/SDLController.cpp
		api/SDL/SDLControllerProvider.cpp
		api/SDL/SDLController.h
		api/SDL/SDLControllerProvider.h
	)
	target_link_libraries(CemuInput PRIVATE	SDL3::SDL3)
endif()

if(CEMU_PS5 OR CEMU_GUEST_TEST_HOST)
	# PS5: the console's DualSense controllers (InputAPI::PS5Pad), and the port's pad maths and pad
	# source they read (host-tested; the console's pad hub is ui/PadHubPS5.cpp)
	target_sources(CemuInput PRIVATE
		api/PS5Pad/PS5PadController.cpp
		api/PS5Pad/PS5PadController.h
		api/PS5Pad/PS5PadControllerProvider.cpp
		api/PS5Pad/PS5PadControllerProvider.h
		../platform/ps5/input/PadMath.cpp
		../platform/ps5/input/PadMath.h
		../platform/ps5/input/PadSource.cpp
		../platform/ps5/input/PadSource.h
		# real Wii Remotes: Cemu's Wiimote code above on the port's own Bluetooth host
		api/Wiimote/ps5/PS5Wiimote.h
		../platform/ps5/input/WiiMotionPlus.h
		../platform/ps5/input/WiiRemoteRadio.cpp
		../platform/ps5/input/WiiRemoteBar.cpp
		../platform/ps5/input/WiiRemotes.cpp
		../platform/ps5/input/WiiRemotes.h
		../platform/ps5/input/WiiRemotesInternal.h
		../platform/ps5/input/bluetooth/Realtek.cpp
		../platform/ps5/input/bluetooth/Realtek.h
		../platform/ps5/input/bluetooth/RemoteHost.cpp
		../platform/ps5/input/bluetooth/RemoteHost.h
		../platform/ps5/usb/UsbBus.cpp
		../platform/ps5/usb/UsbBus.h
	)
endif()
if(CEMU_PS5)
	target_sources(CemuInput PRIVATE ../platform/ps5/usb/UgenBus.cpp)
	# the SDK's kernel headers and FreeBSD's names in them, without Cemu's types
	set_source_files_properties(../platform/ps5/usb/UgenBus.cpp PROPERTIES SKIP_PRECOMPILE_HEADERS ON)
endif()

target_include_directories(CemuInput PUBLIC "../")

target_link_libraries(CemuInput PRIVATE
	CemuCommon
	CemuGui
)

if (ENABLE_BLUEZ)
	target_link_libraries(CemuInput PRIVATE bluez::bluez)
endif ()
