#include "Cafe/OS/common/OSCommon.h"
#include "Cafe/OS/libs/snd_user/snd_user.h"
#include "Cafe/OS/libs/snd_user/AXFXEffects.h"
#include "Cafe/OS/libs/snd_core/ax.h"
#include "Cafe/OS/libs/coreinit/coreinit_MEM.h"
#include "Cafe/HW/Espresso/PPCCallback.h"
#include "Cafe/OS/RPL/rpl.h"
#include "Cafe/SaveState/StateStream.h"

using namespace snd_core;

#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
// Cemu-PS5: SoundArticulation.cpp
void PS5SoundArticulation_Map();
void PS5SoundArticulation_Unmap();
#endif

namespace snd_user
{
#define AX_MAX_NUM_DRC (2)
#define AX_MAX_NUM_RMT (4)

#define AX_UPDATE_MODE_8 (0x8)
#define AX_UPDATE_MODE_10000000_INPUT_LEVEL (0x10000000)
#define AX_UPDATE_MODE_20000000 (0x20000000)
#define AX_UPDATE_MODE_40000000_VOLUME (0x40000000)
#define AX_UPDATE_MODE_50000000 (0x50000000)
#define AX_UPDATE_MODE_40000007 (0x40000007)
#define AX_UPDATE_MODE_80000000 (0x80000000)

	struct VolumeData
	{
		uint16 volume; // 0x00
		uint16 volume_target; // 0x02
	};
	static_assert(sizeof(VolumeData) == 0x4, "sizeof(VolumeData)");

	struct MixControl
	{
		sint16be aux[AX_AUX_BUS_COUNT];
		sint16be pan;
		sint16be span;
		sint16be fader;
		sint16be lfe;
	};
	static_assert(sizeof(MixControl) == 0xE, "sizeof(MixControl)");

	using MixMode = uint32_t;

	struct MixChannel
	{
		MEMPTR<AXVPB> voice;

		uint32 update_mode;
		sint16 input_level;
		VolumeData volume;

		MixControl tv_control;
		sint16 tv_channels[AX_TV_CHANNEL_COUNT];
		VolumeData tv_volume[AX_MAX_NUM_BUS][AX_TV_CHANNEL_COUNT];
		MixMode tv_mode;

		MixControl drc_control[AX_MAX_NUM_DRC];
		sint16 drc_channels[AX_MAX_NUM_DRC][AX_DRC_CHANNEL_COUNT];
		VolumeData drc_volume[AX_MAX_NUM_DRC][AX_MAX_NUM_BUS][AX_DRC_CHANNEL_COUNT];
		MixMode drc_mode[AX_MAX_NUM_DRC];

		MixControl rmt_control[AX_MAX_NUM_RMT];
		sint16 rmt_channels[AX_MAX_NUM_RMT][AX_RMT_CHANNEL_COUNT];
		VolumeData rmt_volume[AX_MAX_NUM_RMT][AX_MAX_NUM_BUS][AX_RMT_CHANNEL_COUNT];
		MixMode rmt_mode[AX_MAX_NUM_RMT];

		MixControl& GetMixControl(uint32 device, uint32 deviceIndex)
		{
			if (device == AX_DEV_TV)
			{
				cemu_assert(deviceIndex == 0);
				return tv_control;
			}
			else if (device == AX_DEV_DRC)
			{
				cemu_assert(deviceIndex < AX_MAX_NUM_DRC);
				return drc_control[deviceIndex];
			}
			else if (device == AX_DEV_RMT)
			{
				cemu_assert(deviceIndex < AX_MAX_NUM_RMT);
				return rmt_control[deviceIndex];
			}
			cemuLog_log(LogType::Force, "GetMixControl({}, {}): Invalid device/deviceIndex", device, deviceIndex);
			cemu_assert(false);
			return tv_control;
		}

		MixMode& GetMode(uint32 device, uint32 deviceIndex)
		{
			if (device == AX_DEV_TV)
			{
				cemu_assert(deviceIndex == 0);
				return tv_mode;
			}
			else if (device == AX_DEV_DRC)
			{
				cemu_assert(deviceIndex < AX_MAX_NUM_DRC);
				return drc_mode[deviceIndex];
			}
			else if (device == AX_DEV_RMT)
			{
				cemu_assert(deviceIndex < AX_MAX_NUM_RMT);
				return rmt_mode[deviceIndex];
			}
			cemuLog_log(LogType::Force, "GetMode({}, {}): Invalid device/deviceIndex", device, deviceIndex);
			cemu_assert(false);
			return tv_mode;
		}

		sint16* GetChannels(uint32 device, uint32 deviceIndex)
		{
			if (device == AX_DEV_TV)
			{
				cemu_assert(deviceIndex == 0);
				return tv_channels;
			}
			else if (device == AX_DEV_DRC)
			{
				cemu_assert(deviceIndex < AX_MAX_NUM_DRC);
				return drc_channels[deviceIndex];
			}
			else if (device == AX_DEV_RMT)
			{
				cemu_assert(deviceIndex < AX_MAX_NUM_RMT);
				return rmt_channels[deviceIndex];
			}
			cemuLog_log(LogType::Force, "GetChannels({}, {}): Invalid device/deviceIndex", device, deviceIndex);
			cemu_assert(false);
			return tv_channels;
		}
	};
	static_assert(sizeof(MixChannel) == 0x1D0, "sizeof(MixChannel)");

	struct DeviceInfo
	{
		MixSoundMode tv_sound_mode;
		MixSoundMode drc_sound_mode;
		MixSoundMode rmt_sound_mode;
	};

	struct snd_user_data_t
	{
		bool initialized;

		DeviceInfo device_info;
		sint32 max_voices;

		MixChannel mix_channel[AX_MAX_VOICES];

		const uint16 volume[0x388 + 0x3C + 1] =
		{
			// (uint16)(0x8000 * pow(10.0,(i - 0x388) / 200.0))
			0, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2,
			2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5,
			5, 5, 5, 5, 5, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 9, 9, 9, 9, 9, 9, 9, 9, 9, 0xA, 0xA, 0xA, 0xA, 0xA, 0xA, 0xA, 0xA, 0xA, 0xB, 0xB, 0xB, 0xB, 0xB, 0xB, 0xB, 0xC,
			0xC, 0xC, 0xC, 0xC, 0xC, 0xC, 0xD, 0xD, 0xD, 0xD, 0xD, 0xD, 0xD, 0xE, 0xE, 0xE, 0xE, 0xE, 0xE, 0xF, 0xF, 0xF, 0xF, 0xF, 0x10, 0x10, 0x10, 0x10, 0x10, 0x11, 0x11, 0x11, 0x11, 0x11, 0x12, 0x12, 0x12, 0x12, 0x12, 0x13, 0x13, 0x13,
			0x13, 0x13, 0x14, 0x14, 0x14, 0x14, 0x15, 0x15, 0x15, 0x15, 0x16, 0x16, 0x16, 0x16, 0x17, 0x17, 0x17, 0x18, 0x18, 0x18, 0x18, 0x19, 0x19, 0x19, 0x1A, 0x1A, 0x1A, 0x1A, 0x1B, 0x1B, 0x1B, 0x1C, 0x1C, 0x1C, 0x1D, 0x1D, 0x1D, 0x1E,
			0x1E, 0x1E, 0x1F, 0x1F, 0x20, 0x20, 0x20, 0x21, 0x21, 0x21, 0x22, 0x22, 0x23, 0x23, 0x23, 0x24, 0x24, 0x25, 0x25, 0x26, 0x26, 0x26, 0x27, 0x27, 0x28, 0x28, 0x29, 0x29, 0x2A, 0x2A, 0x2B, 0x2B, 0x2C, 0x2C, 0x2D, 0x2D, 0x2E, 0x2E,
			0x2F, 0x2F, 0x30, 0x31, 0x31, 0x32, 0x32, 0x33, 0x33, 0x34, 0x35, 0x35, 0x36, 0x37, 0x37, 0x38, 0x38, 0x39, 0x3A, 0x3A, 0x3B, 0x3C, 0x3D, 0x3D, 0x3E, 0x3F, 0x3F, 0x40, 0x41, 0x42, 0x42, 0x43, 0x44, 0x45, 0x46, 0x46, 0x47, 0x48,
			 0x49, 0x4A, 0x4B, 0x4B, 0x4C, 0x4D, 0x4E, 0x4F, 0x50, 0x51, 0x52, 0x53, 0x54, 0x55, 0x56, 0x57, 0x58, 0x59, 0x5A, 0x5B, 0x5C, 0x5D, 0x5E, 0x5F, 0x60, 0x61, 0x62, 0x64, 0x65, 0x66, 0x67, 0x68, 0x6A, 0x6B, 0x6C, 0x6D, 0x6F, 0x70,
			0x71, 0x72, 0x74, 0x75, 0x76, 0x78, 0x79, 0x7B, 0x7C, 0x7E, 0x7F, 0x80, 0x82, 0x83, 0x85, 0x87, 0x88, 0x8A, 0x8B, 0x8D, 0x8F, 0x90, 0x92, 0x94, 0x95, 0x97, 0x99, 0x9B, 0x9C, 0x9E, 0xA0, 0xA2, 0xA4, 0xA6, 0xA8, 0xAA, 0xAB, 0xAD,
			0xAF, 0xB2, 0xB4, 0xB6, 0xB8, 0xBA, 0xBC, 0xBE, 0xC0, 0xC3, 0xC5, 0xC7, 0xCA, 0xCC, 0xCE, 0xD1, 0xD3, 0xD6, 0xD8, 0xDB, 0xDD, 0xE0, 0xE2, 0xE5, 0xE7, 0xEA, 0xED, 0xF0, 0xF2, 0xF5, 0xF8, 0xFB, 0xFE, 0x101, 0x104, 0x107, 0x10A, 0x10D,
			0x110, 0x113, 0x116, 0x11A, 0x11D, 0x120, 0x124, 0x127, 0x12A, 0x12E, 0x131, 0x135, 0x138, 0x13C, 0x140, 0x143, 0x147, 0x14B, 0x14F, 0x153, 0x157, 0x15B, 0x15F, 0x163, 0x167, 0x16B, 0x16F, 0x173, 0x178, 0x17C, 0x180, 0x185, 0x189,
			0x18E, 0x193, 0x197, 0x19C, 0x1A1, 0x1A6, 0x1AB, 0x1AF, 0x1B4, 0x1BA, 0x1BF, 0x1C4, 0x1C9, 0x1CE, 0x1D4, 0x1D9, 0x1DF, 0x1E4, 0x1EA, 0x1EF, 0x1F5, 0x1FB, 0x201, 0x207, 0x20D, 0x213, 0x219, 0x21F, 0x226, 0x22C, 0x232, 0x239, 0x240,
			0x246, 0x24D, 0x254, 0x25B, 0x262, 0x269, 0x270, 0x277, 0x27E, 0x286, 0x28D, 0x295, 0x29D, 0x2A4, 0x2AC, 0x2B4, 0x2BC, 0x2C4, 0x2CC, 0x2D5, 0x2DD, 0x2E6, 0x2EE, 0x2F7, 0x300, 0x309, 0x312, 0x31B, 0x324, 0x32D, 0x337, 0x340, 0x34A,
			0x354, 0x35D, 0x367, 0x371, 0x37C, 0x386, 0x390, 0x39B, 0x3A6, 0x3B1, 0x3BB, 0x3C7, 0x3D2, 0x3DD, 0x3E9, 0x3F4, 0x400, 0x40C, 0x418, 0x424, 0x430, 0x43D, 0x449, 0x456, 0x463, 0x470, 0x47D, 0x48A, 0x498, 0x4A5, 0x4B3, 0x4C1, 0x4CF,
			0x4DD, 0x4EC, 0x4FA, 0x509, 0x518, 0x527, 0x536, 0x546, 0x555, 0x565, 0x575, 0x586, 0x596, 0x5A6, 0x5B7, 0x5C8, 0x5D9, 0x5EB, 0x5FC, 0x60E, 0x620, 0x632, 0x644, 0x657, 0x66A, 0x67D, 0x690, 0x6A4, 0x6B7, 0x6CB, 0x6DF, 0x6F4, 0x708,
			0x71D, 0x732, 0x748, 0x75D, 0x773, 0x789, 0x79F, 0x7B6, 0x7CD, 0x7E4, 0x7FB, 0x813, 0x82B, 0x843, 0x85C, 0x874, 0x88E, 0x8A7, 0x8C1, 0x8DA, 0x8F5, 0x90F, 0x92A, 0x945, 0x961, 0x97D, 0x999, 0x9B5, 0x9D2, 0x9EF, 0xA0D, 0xA2A, 0xA48,
			0xA67, 0xA86, 0xAA5, 0xAC5, 0xAE5, 0xB05, 0xB25, 0xB47, 0xB68, 0xB8A, 0xBAC, 0xBCF, 0xBF2, 0xC15, 0xC39, 0xC5D, 0xC82, 0xCA7, 0xCCC, 0xCF2, 0xD19, 0xD3F, 0xD67, 0xD8E, 0xDB7, 0xDDF, 0xE08, 0xE32, 0xE5C, 0xE87, 0xEB2, 0xEDD, 0xF09,
			0xF36, 0xF63, 0xF91, 0xFBF, 0xFEE, 0x101D, 0x104D, 0x107D, 0x10AE, 0x10DF, 0x1111, 0x1144, 0x1177, 0x11AB, 0x11DF, 0x1214, 0x124A, 0x1280, 0x12B7, 0x12EE, 0x1326, 0x135F, 0x1399, 0x13D3, 0x140D, 0x1449, 0x1485, 0x14C2, 0x14FF, 0x153E,
			0x157D, 0x15BC, 0x15FD, 0x163E, 0x1680, 0x16C3, 0x1706, 0x174A, 0x178F, 0x17D5, 0x181C, 0x1863, 0x18AC, 0x18F5, 0x193F, 0x198A, 0x19D5, 0x1A22, 0x1A6F, 0x1ABE, 0x1B0D, 0x1B5D, 0x1BAE, 0x1C00, 0x1C53, 0x1CA7, 0x1CFC, 0x1D52, 0x1DA9,
			0x1E01, 0x1E5A, 0x1EB4, 0x1F0F, 0x1F6B, 0x1FC8, 0x2026, 0x2086, 0x20E6, 0x2148, 0x21AA, 0x220E, 0x2273, 0x22D9, 0x2341, 0x23A9, 0x2413, 0x247E, 0x24EA, 0x2557, 0x25C6, 0x2636, 0x26A7, 0x271A, 0x278E, 0x2803, 0x287A, 0x28F2, 0x296B,
			0x29E6, 0x2A62, 0x2AE0, 0x2B5F, 0x2BDF, 0x2C61, 0x2CE5, 0x2D6A, 0x2DF1, 0x2E79, 0x2F03, 0x2F8E, 0x301B, 0x30AA, 0x313A, 0x31CC, 0x325F, 0x32F5, 0x338C, 0x3425, 0x34BF, 0x355B, 0x35FA, 0x369A, 0x373C, 0x37DF, 0x3885, 0x392C, 0x39D6,
			0x3A81, 0x3B2F, 0x3BDE, 0x3C90, 0x3D43, 0x3DF9, 0x3EB1, 0x3F6A, 0x4026, 0x40E5, 0x41A5, 0x4268, 0x432C, 0x43F4, 0x44BD, 0x4589, 0x4657, 0x4727, 0x47FA, 0x48D0, 0x49A8, 0x4A82, 0x4B5F, 0x4C3E, 0x4D20, 0x4E05, 0x4EEC, 0x4FD6, 0x50C3,
			0x51B2, 0x52A4, 0x5399, 0x5491, 0x558C, 0x5689, 0x578A, 0x588D, 0x5994, 0x5A9D, 0x5BAA, 0x5CBA, 0x5DCD, 0x5EE3, 0x5FFC, 0x6119, 0x6238, 0x635C, 0x6482, 0x65AC, 0x66D9, 0x680A, 0x693F, 0x6A77, 0x6BB2, 0x6CF2, 0x6E35, 0x6F7B, 0x70C6,
			0x7214, 0x7366, 0x74BC, 0x7616, 0x7774, 0x78D6, 0x7A3D, 0x7BA7, 0x7D16, 0x7E88, 0x7FFF, 0x817B, 0x82FB, 0x847F, 0x8608, 0x8795, 0x8927, 0x8ABE, 0x8C59, 0x8DF9, 0x8F9E, 0x9148, 0x92F6, 0x94AA, 0x9663, 0x9820, 0x99E3, 0x9BAB, 0x9D79,
			0x9F4C, 0xA124, 0xA302, 0xA4E5, 0xA6CE, 0xA8BC, 0xAAB0, 0xACAA, 0xAEAA, 0xB0B0, 0xB2BC, 0xB4CE, 0xB6E5, 0xB904, 0xBB28, 0xBD53, 0xBF84, 0xC1BC, 0xC3FA, 0xC63F, 0xC88B, 0xCADD, 0xCD37, 0xCF97, 0xD1FE, 0xD46D, 0xD6E3, 0xD960, 0xDBE4,
			0xDE70, 0xE103, 0xE39E, 0xE641, 0xE8EB, 0xEB9E, 0xEE58, 0xF11B, 0xF3E6, 0xF6B9, 0xF994, 0xFC78, 0xFF64
		};

		const sint16 pan_values[128] =
		{
			// round(100 * log10((127 - index) / 127.0))
			0, 0,
			-1, -1, -1, -2, -2, -2, -3, -3, -4, -4, -4, -5, -5, -5,
			-6, -6, -7, -7, -7, -8, -8, -9, -9, -10, -10, -10, -11, -11,
			-12, -12, -13, -13, -14, -14, -14, -15, -15, -16, -16, -17, -17, -18,
			-18, -19, -20, -20, -21, -21, -22, -22, -23, -23, -24, -25, -25, -26,
			-26, -27, -28, -28, -29, -30, -30, -31, -32, -33, -33, -34, -35, -36,
			-36, -37, -38, -39, -40, -40, -41, -42, -43, -44, -45, -46, -47, -48,
			-49, -50, -51, -52, -54, -55, -56, -57, -59, -60, -61, -63, -64, -66,
			-67, -69, -71, -72, -74, -76, -78, -80, -83, -85, -87, -90, -93, -96,
			-99, -102, -106, -110, -115, -120, -126, -133, -140, -150, -163, -180, -210, -904
		};

		const sint16 pan_values_low[128] =
		{
			// (200.0 * log10(cos((i * M_PI) / 254.0)))
			0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, -1, -1, -1, -1, -1, -2, -2, -2, -2, -3, -3, -3, -4, -4, -4, -5, -5, -6, -6, -6, -7, -7, -8, -8,
		   -9, -9, -10, -11, -11, -12, -12, -13, -14, -14, -15, -16, -17, -17, -18, -19, -20, -21, -21, -22, -23, -24, -25, -26, -27, -28, -29, -30, -31,
		   -32, -34, -35, -36, -37, -38, -40, -41, -42, -44, -45, -47, -48, -50, -52, -53, -55, -57, -58, -60, -62, -64, -66, -68, -70, -73, -75, -77, -80,
		   -82, -85, -88, -90, -93, -96, -100, -103, -106, -110, -114, -118, -122, -126, -131, -136, -141, -146, -152, -159, -166, -173, -181, -190, -201, -212, -225, -241, -261,
		   -286, -321, -381, -960
	   };

		const sint16 pan_values_high[128] =
		{
			// (sint16)(200.0 * log10(sin((M_PI / 4.0) + (((double)i - 63.5) * M_PI / 730.0))))
			-61, -61, -60, -59, -59, -58, -58, -57, -56, -56, -55, -55, -54, -53, -53, -52, -52, -51, -50, -50, -49, -49, -48, -48, -47, -47, -46, -46, -45,
			-45, -44, -44, -43, -43, -42, -42, -41, -41, -40, -40, -39, -39, -38, -38, -38, -37, -37, -36, -36, -35, -35, -35, -34, -34, -33, -33, -32, -32,
			-32, -31, -31, -31, -30, -30, -29, -29, -29, -28, -28, -28, -27, -27, -27, -26, -26, -26, -25, -25, -25, -24, -24, -24, -23, -23, -23, -22, -22,
			-22, -21, -21, -21, -20, -20, -20, -20, -19, -19, -19, -18, -18, -18, -18, -17, -17, -17, -17, -16, -16, -16, -16, -15, -15, -15, -15, -14, -14,
			-14, -14, -13, -13, -13, -13, -13, -12, -12, -12, -12, -11
		};

	} g_snd_user_data{};

	void _MIXChannelResetTV(MixChannel* channel, sint32 index)
	{
		assert(index == 0);

		channel->tv_mode = 0;

		channel->tv_control.pan = 64;
		channel->tv_control.span = 127;
		channel->tv_control.fader = 0;
#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
		channel->rmt_control[0].lfe = -960; // PS5: the library's own slip: not tv_control's, which a voice keeps from its last use
#else
		// channel->tv_control.lfe = -960; seems to accidentally set rmt[0] lfe instead of TV? -> Investigate
#endif

		for (size_t i = 0; i < AX_AUX_BUS_COUNT; ++i)
			channel->tv_control.aux[i] = -960;

		for (size_t i = 0; i < AX_MAX_NUM_BUS; ++i)
		{
			for (size_t j = 0; j < AX_TV_CHANNEL_COUNT; ++j)
			{
				channel->tv_volume[i][j].volume = 0;
				channel->tv_volume[i][j].volume_target = 0;
			}
		}
	}

	void _MIXChannelResetDRC(MixChannel* channel, sint32 index)
	{
		assert(index < AX_MAX_NUM_DRC);
		channel->drc_mode[index] = 0;

		channel->drc_control[index].pan = 0x40;
		channel->drc_control[index].span = 0x7F;
		channel->drc_control[index].fader = 0;
#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
		channel->rmt_control[index].lfe = -960; // PS5: as above

#else
		channel->drc_control[index].lfe = -960;

#endif
		for (size_t i = 0; i < AX_AUX_BUS_COUNT; ++i)
		{
			channel->drc_control[index].aux[i] = -960;
		}

		for (size_t i = 0; i < AX_MAX_NUM_BUS; ++i)
		{
			for (size_t j = 0; j < AX_DRC_CHANNEL_COUNT; ++j)
			{
				channel->drc_volume[index][i][j].volume = 0;
				channel->drc_volume[index][i][j].volume_target = 0;
			}
		}
	}

	void _MIXChannelResetRmt(MixChannel* channel, sint32 index)
	{
		assert(index < AX_MAX_NUM_RMT);
		channel->rmt_mode[index] = 0;

		channel->rmt_control[index].pan = 0x40;
		channel->rmt_control[index].span = 0x7F;
		channel->rmt_control[index].fader = 0;
		channel->rmt_control[index].lfe = -960;

		for (size_t i = 0; i < AX_AUX_BUS_COUNT; ++i)
		{
			channel->rmt_control[index].aux[i] = -960;
		}

		for (size_t i = 0; i < AX_MAX_NUM_BUS; ++i)
		{
			for (size_t j = 0; j < AX_RMT_CHANNEL_COUNT; ++j)
			{
				channel->rmt_volume[index][i][j].volume = 0;
				channel->rmt_volume[index][i][j].volume_target = 0;
			}
		}
	}

	void MIXResetChannelData(MixChannel* channel)
	{
		channel->update_mode = AX_UPDATE_MODE_50000000;
		channel->input_level = 0;
		channel->volume.volume = 0;
		channel->volume.volume_target = 0;

		_MIXChannelResetTV(channel, 0);

		for (int i = 0; i < AX_MAX_NUM_DRC; ++i)
			_MIXChannelResetDRC(channel, i);

		for (int i = 0; i < AX_MAX_NUM_RMT; ++i)
			_MIXChannelResetRmt(channel, i);
	}

#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
	// PS5: every sound mode and the GamePad, too; a pan outside 0..127 (MIXInitChannel and MIXSetDevicePan take any) reads the table's end
	static sint32 PanGain(const sint16 (&table)[128], sint32 index)
	{
		return table[std::clamp(index, 0, 127)];
	}

	void _MIXControl_SetDevicePan(MixControl* control, int device_type, sint16 channels[])
	{
		const auto& linear = g_snd_user_data.pan_values;
		const sint32 pan = control->pan, span = control->span;
		const sint32 right = 127 - pan, rear = 127 - span;

		if (device_type == AX_DEV_TV)
		{
			switch (g_snd_user_data.device_info.tv_sound_mode)
			{
			case MixSoundMode::SurroundDPL2:
			{
				const auto& low = g_snd_user_data.pan_values_low;
				const auto& high = g_snd_user_data.pan_values_high;
				channels[0] = PanGain(low, pan);
				channels[1] = PanGain(low, right);
				channels[2] = PanGain(high, right);
				channels[3] = PanGain(high, pan);
				channels[4] = PanGain(low, rear);
				channels[5] = PanGain(low, span);
				break;
			}
			case MixSoundMode::Surround6CH:
			{
				const sint32 front = PanGain(linear, rear), back = PanGain(linear, span);
				channels[0] = PanGain(linear, pan * 2) + front;
				channels[1] = PanGain(linear, right * 2 >= 126 ? 127 : right * 2) + front;
				channels[2] = back + PanGain(linear, pan);
				channels[3] = back + PanGain(linear, right);
				channels[4] = PanGain(linear, std::abs(pan - 64) * 2) + front; // the centre
				channels[5] = 0;
				break;
			}
			default:
				channels[0] = PanGain(linear, pan);
				channels[1] = PanGain(linear, right);
				channels[2] = 0;
				channels[3] = 0;
				channels[4] = PanGain(linear, rear);
				channels[5] = PanGain(linear, span);
				break;
			}
		}
		else if (device_type == AX_DEV_DRC)
		{
			switch (g_snd_user_data.device_info.drc_sound_mode)
			{
			case MixSoundMode::Mono:
			case MixSoundMode::Stereo:
				channels[0] = PanGain(linear, pan);
				channels[1] = PanGain(linear, right);
				break;
			case MixSoundMode::Surround:
				channels[0] = PanGain(linear, pan) + PanGain(linear, rear);
				channels[1] = PanGain(linear, right) + PanGain(linear, rear);
				channels[2] = PanGain(linear, pan) + PanGain(linear, span);
				channels[3] = PanGain(linear, right) + PanGain(linear, span);
				break;
			default:
				break;
			}
		}
	}

#else
	void _MIXControl_SetDevicePan(MixControl* control, int device_type, sint16 channels[])
	{
		const auto pandiff = 0x7F - control->pan;
		const auto spandiff = 0x7F - control->span;

		if (device_type == AX_DEV_TV)
		{
			const auto soundMode = g_snd_user_data.device_info.tv_sound_mode;
			if (soundMode == MixSoundMode::SurroundDPL2)
			{
				channels[0] = g_snd_user_data.pan_values_low[control->pan];
				channels[1] = g_snd_user_data.pan_values_low[pandiff];
				channels[2] = g_snd_user_data.pan_values_high[pandiff];
				channels[3] = g_snd_user_data.pan_values_high[control->pan];
				channels[4] = g_snd_user_data.pan_values_low[spandiff];
				channels[5] = g_snd_user_data.pan_values_low[control->span];
			}
			else if (soundMode == MixSoundMode::Surround6CH)
			{
				uint32 pan = control->pan * 2;
				pan = std::min<uint32>(pan, 0x7F);

				channels[0] = g_snd_user_data.pan_values[pan] + g_snd_user_data.pan_values[spandiff];

				uint32 span = pandiff * 2;
				if (span >= 0x7E) // 0x7E clamps to 0x7F
					span = 0x7F;
				channels[1] = g_snd_user_data.pan_values[span] + g_snd_user_data.pan_values[spandiff];

				uint32 surroundPan;
				if (control->pan < 64)
					surroundPan = (64 - control->pan) * 2;
				else
					surroundPan = (control->pan - 64) * 2;
				surroundPan = std::min<uint32>(surroundPan, 0x7F);

				channels[2] = g_snd_user_data.pan_values[control->span] + g_snd_user_data.pan_values[control->pan];
				channels[3] = g_snd_user_data.pan_values[control->span] + g_snd_user_data.pan_values[pandiff];
				channels[4] = g_snd_user_data.pan_values[surroundPan] + g_snd_user_data.pan_values[spandiff];
				channels[5] = 0;
			}
			else // stereo fallback
			{
				channels[0] = g_snd_user_data.pan_values[control->pan];
				channels[1] = g_snd_user_data.pan_values[pandiff];
				channels[2] = 0;
				channels[3] = 0;
				channels[4] = g_snd_user_data.pan_values[spandiff];
				channels[5] = g_snd_user_data.pan_values[control->span];
			}
		}
		else if (device_type == AX_DEV_DRC)
		{
			// TODO
		}
	}

#endif
	uint16 __MIXTranslateVolume(sint32 input)
	{
		if (input <= -904)
			return 0;
		if (input >= 0x3C)
			return 0xFF64;
		return g_snd_user_data.volume[input + 904];
	}

	void AXFXInitDefaultHooks();

	static void CheckVoice(AXVPB* voice)
	{
		if (!voice)
		{
			cemuLog_log(LogType::APIErrors, "Voice 0x{:08x} nullptr passed to MIX function", MEMPTR<void>(voice).GetMPTR());
			cemu_assert(false);
		}
		if (voice->index < 0 || voice->index >= AX_MAX_VOICES)
		{
			cemuLog_log(LogType::APIErrors, "Voice 0x{:08x} passed to MIX function has invalid index (0x{:08x})", MEMPTR<void>(voice).GetMPTR(), (uint32)voice->index);
			cemu_assert(false);
		}
	}

	void MIXInit()
	{
		cemuLog_log(LogType::SoundAPI, "MIXInit()");

#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
		if (g_snd_user_data.initialized || !isInitialized())
			return;
#else
		if (g_snd_user_data.initialized)
			return;
#endif

		g_snd_user_data.max_voices = AX_MAX_VOICES; // AXGetMaxVoices();
		for (sint32 i = 0; i < g_snd_user_data.max_voices; ++i)
		{
#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
			g_snd_user_data.mix_channel[i].voice = nullptr; // PS5: MIXQuit, then MIXInit
#endif
			MIXResetChannelData(&g_snd_user_data.mix_channel[i]);
		}

		g_snd_user_data.initialized = true;
		g_snd_user_data.device_info.tv_sound_mode = MixSoundMode::Stereo;
		g_snd_user_data.device_info.drc_sound_mode = MixSoundMode::Stereo;
		g_snd_user_data.device_info.rmt_sound_mode = MixSoundMode::Mono;

		AXFXInitDefaultHooks();
	}

	void MIXSetSoundMode(MixSoundMode soundMode)
	{
		cemuLog_log(LogType::SoundAPI, "MIXSetSoundMode(0x{:x})", (uint32)soundMode);
		if (soundMode == MixSoundMode::Surround || soundMode == MixSoundMode::SurroundDPL2)
			soundMode = MixSoundMode::Stereo;

#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
#else
		if (soundMode != MixSoundMode::Mono && soundMode != MixSoundMode::Stereo)
		{
			cemuLog_log(LogType::APIErrors, "MIXSetSoundMode() invalid sound mode");
			soundMode = MixSoundMode::Stereo;
		}
#endif
		g_snd_user_data.device_info.tv_sound_mode = soundMode;
	}

	MixSoundMode MIXGetSoundMode()
	{
		cemuLog_log(LogType::SoundAPI, "MIXGetSoundMode()");
		return g_snd_user_data.device_info.tv_sound_mode;
	}

	void MIXSetDeviceSoundMode(uint32 device, MixSoundMode mode)
	{
		cemuLog_log(LogType::SoundAPI, "MIXSetDeviceSoundMode(0x{:x}, {:})", device, (uint32)mode);
		cemu_assert_debug(device < AX_DEV_COUNT);
		bool is_tv_device = false;
		bool is_drc_device = false;
		if (device == AX_DEV_TV)
		{
#if !defined(__PROSPERO__) && !defined(CEMU_GUEST_TEST_HOST) // PS5: the library keeps any mode
			if (mode != MixSoundMode::Mono && mode != MixSoundMode::Stereo && mode != MixSoundMode::Surround && mode != MixSoundMode::SurroundDPL2 && mode != MixSoundMode::Surround6CH)
			{
				cemuLog_log(LogType::APIErrors, "MIXSetDeviceSoundMode(): Invalid mode");
				mode = MixSoundMode::Stereo;
			}
#endif
			g_snd_user_data.device_info.tv_sound_mode = mode;
			is_tv_device = true;
		}
		else if (device == AX_DEV_DRC)
		{
#if !defined(__PROSPERO__) && !defined(CEMU_GUEST_TEST_HOST) // PS5: the library keeps any mode
			if (mode != MixSoundMode::Mono && mode != MixSoundMode::Stereo && mode != MixSoundMode::Surround)
			{
				cemuLog_log(LogType::APIErrors, "MIXSetDeviceSoundMode(): Invalid mode");
				mode = MixSoundMode::Stereo;
			}
#endif
			g_snd_user_data.device_info.drc_sound_mode = mode;
			is_drc_device = true;
		}
		else if (device == AX_DEV_RMT)
		{
#if !defined(__PROSPERO__) && !defined(CEMU_GUEST_TEST_HOST)
			if (mode != MixSoundMode::Mono)
			{
				cemuLog_log(LogType::APIErrors, "MIXSetDeviceSoundMode(): Invalid mode");
				mode = MixSoundMode::Mono;
			}
#endif
			g_snd_user_data.device_info.rmt_sound_mode = mode;
		}
		else
		{
			cemuLog_log(LogType::SoundAPI, "ERROR: MIXSetDeviceSoundMode(0x{:x}, 0x{:x}) -> wrong device", device, mode);
		}

		for (sint32 i = 0; i < g_snd_user_data.max_voices; ++i)
		{
			auto& channel = g_snd_user_data.mix_channel[i];
			if (!channel.voice)
				continue;

			const auto voice = channel.voice.GetPtr();
			AXVoiceBegin(voice);

			if (is_tv_device)
			{
				channel.tv_mode |= AX_UPDATE_MODE_40000000_VOLUME;
				_MIXControl_SetDevicePan(&channel.tv_control, AX_DEV_TV, channel.tv_channels);
			}

			if (is_drc_device)
			{
				for (sint32 j = 0; j < AX_MAX_NUM_DRC; ++j)
				{
					channel.drc_mode[j] |= AX_UPDATE_MODE_40000000_VOLUME;
					_MIXControl_SetDevicePan(&channel.drc_control[j], AX_DEV_DRC, channel.drc_channels[j]);
				}
			}

			AXVoiceEnd(voice);
		}
	}

#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
	static bool s_isSndUser2 = false; // which of the two libraries the title has
#endif

	void _MIXUpdateTV(MixChannel* channel)
	{
		bool updated_volume = false;
		if ((channel->tv_mode & AX_UPDATE_MODE_80000000) != 0)
		{
			for (size_t i = 0; i < AX_MAX_NUM_BUS; ++i)
			{
				for (size_t j = 0; j < AX_TV_CHANNEL_COUNT; ++j)
				{
					channel->tv_volume[i][j].volume = channel->tv_volume[i][j].volume_target;
				}
			}

			channel->tv_mode &= ~AX_UPDATE_MODE_80000000;
			updated_volume = true;
		}

		if ((channel->tv_mode & AX_UPDATE_MODE_40000000_VOLUME) == 0)
		{
			if (!updated_volume)
				return;
		}
		else
		{
			if (g_snd_user_data.device_info.tv_sound_mode == MixSoundMode::Mono)
			{
				sint32 chan4 = channel->tv_channels[4];
				if (chan4 < -0x78)
					chan4 = -0x78;

				const sint32 fader = channel->tv_control.fader;

				channel->tv_volume[0][0].volume_target = __MIXTranslateVolume(chan4 + fader);
				channel->tv_volume[0][1].volume_target = __MIXTranslateVolume(chan4 + fader);
				channel->tv_volume[0][2].volume_target = 0;
				channel->tv_volume[0][3].volume_target = 0;
				channel->tv_volume[0][4].volume_target = 0;
				channel->tv_volume[0][5].volume_target = 0;

				for (int i = 0; i < 3; ++i)
				{
					const sint32 aux = channel->tv_control.aux[i];
					if ((channel->tv_mode & (1 << i)) == 0)
					{
						channel->tv_volume[1 + i][0].volume_target = __MIXTranslateVolume(chan4 + fader + aux);
						channel->tv_volume[1 + i][1].volume_target = __MIXTranslateVolume(chan4 + fader + aux);
					}
					else
					{
						channel->tv_volume[1 + i][0].volume_target = __MIXTranslateVolume(chan4 + aux);
						channel->tv_volume[1 + i][1].volume_target = __MIXTranslateVolume(chan4 + aux);
					}

					channel->tv_volume[1 + i][2].volume_target = 0;
					channel->tv_volume[1 + i][3].volume_target = 0;
					channel->tv_volume[1 + i][4].volume_target = 0;
					channel->tv_volume[1 + i][5].volume_target = 0;
				}

				channel->tv_mode &= ~AX_UPDATE_MODE_40000000_VOLUME;
				channel->tv_mode |= AX_UPDATE_MODE_80000000;
			}
			else if (g_snd_user_data.device_info.tv_sound_mode == MixSoundMode::Stereo || g_snd_user_data.device_info.tv_sound_mode == MixSoundMode::Surround)
			{
				sint32 chan4 = channel->tv_channels[4];
				if (chan4 < -0x78)
					chan4 = -0x78;

				const sint32 fader = channel->tv_control.fader;

				const sint32 chan0 = channel->tv_channels[0];
				const sint32 chan1 = channel->tv_channels[1];
				channel->tv_volume[0][0].volume_target = __MIXTranslateVolume(chan4 + chan0 + fader);
				channel->tv_volume[0][1].volume_target = __MIXTranslateVolume(chan4 + chan1 + fader);
				channel->tv_volume[0][2].volume_target = 0;
				channel->tv_volume[0][3].volume_target = 0;
				channel->tv_volume[0][4].volume_target = 0;
				channel->tv_volume[0][5].volume_target = 0;

				for (int i = 0; i < 3; ++i)
				{
					const sint32 aux = channel->tv_control.aux[i];
					if ((channel->tv_mode & (1 << i)) == 0)
					{
						channel->tv_volume[1 + i][0].volume_target = __MIXTranslateVolume(chan4 + chan0 + fader + aux);
						channel->tv_volume[1 + i][1].volume_target = __MIXTranslateVolume(chan4 + chan1 + fader + aux);
					}
					else
					{
						channel->tv_volume[1 + i][0].volume_target = __MIXTranslateVolume(chan4 + chan0 + aux);
						channel->tv_volume[1 + i][1].volume_target = __MIXTranslateVolume(chan4 + chan1 + aux);
					}

					channel->tv_volume[1 + i][2].volume_target = 0;
					channel->tv_volume[1 + i][3].volume_target = 0;
					channel->tv_volume[1 + i][4].volume_target = 0;
					channel->tv_volume[1 + i][5].volume_target = 0;
				}

				channel->tv_mode &= ~AX_UPDATE_MODE_40000000_VOLUME;
				channel->tv_mode |= AX_UPDATE_MODE_80000000;
			}
			else if (g_snd_user_data.device_info.tv_sound_mode == MixSoundMode::SurroundDPL2)
			{
				const sint32 fader = channel->tv_control.fader;
				const sint32 chan0 = channel->tv_channels[0];
				const sint32 chan1 = channel->tv_channels[1];
				const sint32 chan2 = channel->tv_channels[2];
				const sint32 chan3 = channel->tv_channels[3];
				const sint32 chan4 = channel->tv_channels[4];
				const sint32 chan5 = channel->tv_channels[5];

				channel->tv_volume[0][0].volume_target = __MIXTranslateVolume(fader + chan4 + chan0);
				channel->tv_volume[0][1].volume_target = __MIXTranslateVolume(fader + chan4 + chan1);
				channel->tv_volume[0][2].volume_target = __MIXTranslateVolume(fader + chan5);
				channel->tv_volume[0][3].volume_target = __MIXTranslateVolume(fader + chan3 + chan5);
				channel->tv_volume[0][4].volume_target = 0;
				channel->tv_volume[0][0].volume_target = 0;

				for (int i = 0; i < 2; ++i)
				{
					const sint32 aux = channel->tv_control.aux[i];
					const sint32 base = ((channel->tv_mode & (1 << i)) != 0) ? aux : fader + aux;
					channel->tv_volume[1 + i][0].volume_target = __MIXTranslateVolume(base + chan4 + chan0);
					channel->tv_volume[1 + i][1].volume_target = __MIXTranslateVolume(base + chan4 + chan1);
					channel->tv_volume[1 + i][2].volume_target = __MIXTranslateVolume(base + chan5 + chan2);
					channel->tv_volume[1 + i][3].volume_target = __MIXTranslateVolume(base + chan5 + chan3);
					channel->tv_volume[1 + i][0].volume_target = 0;
					channel->tv_volume[1 + i][4].volume_target = 0;
				}

				channel->tv_mode &= ~AX_UPDATE_MODE_40000000_VOLUME;
				channel->tv_mode |= AX_UPDATE_MODE_80000000;
			}
			else if (g_snd_user_data.device_info.tv_sound_mode == MixSoundMode::Surround6CH)
			{
				const sint32 fader = channel->tv_control.fader;
				const sint32 lfe = channel->tv_control.lfe;
				const sint32 chan0 = channel->tv_channels[0];
				const sint32 chan1 = channel->tv_channels[1];
				const sint32 chan2 = channel->tv_channels[2];
				const sint32 chan3 = channel->tv_channels[3];
				const sint32 chan4 = channel->tv_channels[4];

				channel->tv_volume[0][0].volume_target = __MIXTranslateVolume(fader + chan0);
				channel->tv_volume[0][1].volume_target = __MIXTranslateVolume(fader + chan1);
				channel->tv_volume[0][4].volume_target = __MIXTranslateVolume(fader + chan4);
				channel->tv_volume[0][2].volume_target = __MIXTranslateVolume(fader + chan2);
				channel->tv_volume[0][3].volume_target = __MIXTranslateVolume(fader + chan3);
				channel->tv_volume[0][5].volume_target = __MIXTranslateVolume(fader + lfe);

				for (int i = 0; i < 3; ++i)
				{
					const sint32 aux = channel->tv_control.aux[i];
					const sint32 base = ((channel->tv_mode & (1 << i)) != 0) ? aux : fader + aux;
					channel->tv_volume[1 + i][0].volume_target = __MIXTranslateVolume(base + chan0);
					channel->tv_volume[1 + i][1].volume_target = __MIXTranslateVolume(base + chan1);
					channel->tv_volume[1 + i][4].volume_target = __MIXTranslateVolume(base + chan4);
					channel->tv_volume[1 + i][2].volume_target = __MIXTranslateVolume(base + chan2);
					channel->tv_volume[1 + i][3].volume_target = __MIXTranslateVolume(base + chan3);

					channel->tv_volume[0][5].volume_target = __MIXTranslateVolume(base + lfe);
				}

				channel->tv_mode &= ~AX_UPDATE_MODE_40000000_VOLUME;
				channel->tv_mode |= AX_UPDATE_MODE_80000000;
			}
			else
			{
				channel->tv_mode &= ~AX_UPDATE_MODE_40000000_VOLUME;
				channel->tv_mode |= AX_UPDATE_MODE_80000000;
			}
		}

		AXCHMIX2 mix[AX_TV_CHANNEL_COUNT][AX_MAX_NUM_BUS];
		sint32 inputSamples = AXGetInputSamplesPerFrame();
		for (size_t i = 0; i < AX_MAX_NUM_BUS; ++i)
		{
			for (size_t j = 0; j < AX_TV_CHANNEL_COUNT; ++j)
			{
				const uint16 target = channel->tv_volume[i][j].volume_target;
				const uint16 volume = channel->tv_volume[i][j].volume;

				mix[j][i].vol = volume;
#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
				const sint32 difference = sint32(target) - sint32(volume);
				mix[j][i].delta = (s_isSndUser2 ? difference : (sint16)difference) / inputSamples; // PS5: snd_user takes 16 bits of it
#else
				mix[j][i].delta = (sint16)(target - volume) / inputSamples;
#endif
			}
		}
		AXSetVoiceDeviceMix(channel->voice.GetPtr(), AX_DEV_TV, 0, &mix[0][0]);
	}

#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
	// PS5: the GamePad's and the remotes' mix. As on the TV, a new target is reached within one frame: volume and slope now, the target as
	// the volume at the next update
	template<size_t TChannels>
	static bool ArriveAtTargets(MixMode& mode, VolumeData (&volumes)[AX_MAX_NUM_BUS][TChannels])
	{
		if ((mode & AX_UPDATE_MODE_80000000) == 0)
			return false;
		for (auto& bus : volumes)
			for (VolumeData& v : bus)
				v.volume = v.volume_target;
		mode &= ~AX_UPDATE_MODE_80000000;
		return true;
	}

	template<size_t TChannels>
	static void SetVoiceMix(MixChannel* channel, sint32 device, sint32 index, const VolumeData (&volumes)[AX_MAX_NUM_BUS][TChannels])
	{
		AXCHMIX2 mix[TChannels][AX_MAX_NUM_BUS];
		const sint32 samples = AXGetInputSamplesPerFrame();
		for (size_t bus = 0; bus < AX_MAX_NUM_BUS; ++bus)
		{
			for (size_t c = 0; c < TChannels; ++c)
			{
				const VolumeData& v = volumes[bus][c];
				mix[c][bus].vol = v.volume;
				mix[c][bus].delta = (sint16)(v.volume_target - v.volume) / samples; // the library's 16 bits, unlike the TV's
			}
		}
		AXSetVoiceDeviceMix(channel->voice.GetPtr(), device, index, &mix[0][0]);
	}

	void _MIXUpdateDRC(MixChannel* channel, sint32 index)
	{
		MixMode& mode = channel->drc_mode[index];
		auto& volumes = channel->drc_volume[index];
		bool changed = ArriveAtTargets(mode, volumes);
		if ((mode & AX_UPDATE_MODE_40000000_VOLUME) != 0)
		{
			const MixControl& control = channel->drc_control[index];
			const sint32 fader = control.fader;
			const MixSoundMode soundMode = g_snd_user_data.device_info.drc_sound_mode;
			if (soundMode == MixSoundMode::Mono)
			{
				volumes[0][0].volume_target = __MIXTranslateVolume(fader);
				volumes[0][1].volume_target = volumes[0][0].volume_target;
			}
			else if (soundMode <= MixSoundMode::SurroundDPL2)
			{
				const sint32 channels = soundMode == MixSoundMode::Surround ? 4 : 2;
				for (sint32 c = 0; c < channels; ++c)
				{
					const sint32 gain = fader + channel->drc_channels[index][c];
					volumes[0][c].volume_target = __MIXTranslateVolume(gain);
					for (sint32 i = 0; i < AX_AUX_BUS_COUNT; ++i)
						volumes[1 + i][c].volume_target = __MIXTranslateVolume(gain + control.aux[i]);
				}
			}
			mode = (mode & ~AX_UPDATE_MODE_40000000_VOLUME) | AX_UPDATE_MODE_80000000;
			changed = true;
		}
		if (changed)
			SetVoiceMix(channel, AX_DEV_DRC, index, volumes);
	}

	void _MIXUpdateRmt(MixChannel* channel, sint32 index)
	{
		MixMode& mode = channel->rmt_mode[index];
		auto& volumes = channel->rmt_volume[index];
		bool changed = ArriveAtTargets(mode, volumes);
		if ((mode & AX_UPDATE_MODE_40000000_VOLUME) != 0)
		{
			const MixControl& control = channel->rmt_control[index];
			const sint32 fader = control.fader, aux = control.aux[0];
			volumes[0][0].volume_target = __MIXTranslateVolume(fader);
			volumes[1][0].volume_target = __MIXTranslateVolume((mode & 1) != 0 ? aux : aux + fader);
			mode = (mode & ~AX_UPDATE_MODE_40000000_VOLUME) | AX_UPDATE_MODE_80000000;
			changed = true;
		}
		if (changed)
			SetVoiceMix(channel, AX_DEV_RMT, index, volumes);
	}
#else
	void _MIXUpdateDRC(MixChannel* channel, sint32 index)
	{
		// todo
	}

	void _MIXUpdateRmt(MixChannel* channel, sint32 index)
	{
		// todo
	}
#endif

	void MIXInitChannel(AXVPB* voice, uint32 flags, sint16 input, sint16 aux1, sint16 aux2, sint16 aux3, sint16 pan, sint16 span, sint16 fader)
	{
		cemuLog_log(LogType::SoundAPI, "MIXInitChannel(0x{:x}, 0x{:x}, 0x{:x}, 0x{:x}, 0x{:x}, 0x{:x}, 0x{:x}, 0x{:x}, 0x{:x})", MEMPTR(voice).GetMPTR(), flags, input, aux1, aux2, aux3, pan, span, fader);
		CheckVoice(voice);
		AXVoiceBegin(voice);

		MIXAssignChannel(voice);
		MIXInitInputControl(voice, input, flags);

		const uint32 index = voice->index;
		auto& channel = g_snd_user_data.mix_channel[index];

		channel.tv_control.aux[0] = aux1;
		channel.tv_control.aux[1] = aux2;
		channel.tv_control.aux[2] = aux3;

		channel.tv_control.pan = pan;
		channel.tv_control.span = span;
		channel.tv_control.fader = fader;
		// .lfe is not updated

		channel.tv_mode = flags & AX_UPDATE_MODE_40000007;
		_MIXControl_SetDevicePan(&channel.tv_control, AX_DEV_TV, channel.tv_channels);

		channel.tv_mode |= AX_UPDATE_MODE_40000000_VOLUME;
		_MIXUpdateTV(&channel);

		AXVoiceEnd(voice);
	}

	void MIXReleaseChannel(AXVPB* voice)
	{
		CheckVoice(voice);
		AXVoiceBegin(voice);
		MixChannel& channel = g_snd_user_data.mix_channel[voice->index];
		channel.voice = nullptr;
		AXVoiceEnd(voice);
	}

	void MIXAssignChannel(AXVPB* voice)
	{
		cemuLog_log(LogType::SoundAPI, "MIXAssignChannel(0x{:x})", MEMPTR(voice).GetMPTR());
		CheckVoice(voice);
		AXVoiceBegin(voice);
		MixChannel& channel = g_snd_user_data.mix_channel[voice->index];
		MIXResetChannelData(&channel);
		channel.voice = voice;
		AXVoiceEnd(voice);
	}

	void MIXDRCInitChannel(AXVPB* voice, uint32 flags, uint16 aux, uint16 pan, uint16 fader)
	{
		cemuLog_log(LogType::SoundAPI, "MIXDRCInitChannel(0x{:x}, 0x{:x}, 0x{:x}, 0x{:x}, 0x{:x})", MEMPTR(voice).GetMPTR(), flags, aux, pan, fader);
		CheckVoice(voice);
		AXVoiceBegin(voice);
		MixChannel& channel = g_snd_user_data.mix_channel[voice->index];

		_MIXChannelResetDRC(&channel, 0);

		channel.drc_control[0].aux[0] = aux;
		channel.drc_control[0].pan = pan;
		channel.drc_control[0].fader = fader;

		channel.drc_mode[0] = flags & AX_UPDATE_MODE_40000007;
		_MIXControl_SetDevicePan(&channel.drc_control[0], AX_DEV_DRC, &channel.drc_channels[0][0]);

		channel.drc_mode[0] |= AX_UPDATE_MODE_40000000_VOLUME;
		_MIXUpdateDRC(&channel, 0);

		AXVoiceEnd(voice);
	}

	void MIXSetInput(AXVPB* voice, uint16 input)
	{
		cemuLog_log(LogType::SoundAPI, "MIXSetInput(0x{:x}, 0x{:x})", MEMPTR(voice).GetMPTR(), input);
		CheckVoice(voice);
		MixChannel& channel = g_snd_user_data.mix_channel[voice->index];
		channel.input_level = input;
		channel.update_mode |= AX_UPDATE_MODE_10000000_INPUT_LEVEL;
	}

	void MIXUpdateSettings()
	{
		cemuLog_log(LogType::SoundAPI, "MIXUpdateSettings()");

		if (!g_snd_user_data.initialized)
			return;

		if (g_snd_user_data.max_voices <= 0)
			return;

#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
		const sint32 samplesPerFrame = AXGetInputSamplesPerFrame();
#else
		constexpr sint32 samplesPerFrame = 96;
#endif
		for (sint32 i = 0; i < g_snd_user_data.max_voices; ++i)
		{
			auto& channel = g_snd_user_data.mix_channel[i];
			if (!channel.voice)
				continue;

			const auto voice = channel.voice.GetPtr();

			AXVoiceBegin(voice);
			bool volume_updated = false;
			if ((channel.update_mode & AX_UPDATE_MODE_20000000) != 0)
			{
				channel.volume.volume = channel.volume.volume_target;
				channel.update_mode &= ~AX_UPDATE_MODE_20000000;
				volume_updated = true;
			}

			if ((channel.update_mode & AX_UPDATE_MODE_10000000_INPUT_LEVEL) == 0)
			{
				if (volume_updated)
				{
					AXPBVE ve;
					ve.currentVolume = channel.volume.volume;
					ve.currentDelta = (sint32(channel.volume.volume_target) - sint32(channel.volume.volume)) / samplesPerFrame;
					AXSetVoiceVe(voice, &ve);
				}
			}
			else
			{
				uint16 volume = 0;
				if ((channel.update_mode & 8) == 0)
					volume = __MIXTranslateVolume(channel.input_level);

				channel.volume.volume_target = volume;

				channel.update_mode &= ~AX_UPDATE_MODE_10000000_INPUT_LEVEL;
				channel.update_mode |= AX_UPDATE_MODE_20000000;

				AXPBVE ve;
				ve.currentVolume = channel.volume.volume;
				ve.currentDelta = (sint32(channel.volume.volume_target) - sint32(channel.volume.volume)) / samplesPerFrame;
				AXSetVoiceVe(voice, &ve);
			}

			_MIXUpdateTV(&channel);

			for (int i = 0; i < 2; ++i)
				_MIXUpdateDRC(&channel, i);

			for (int j = 0; j < AX_MAX_NUM_RMT; ++j)
				_MIXUpdateRmt(&channel, j);

			AXVoiceEnd(voice);
		}

		// TODO
	}

	void MIXInitDeviceControl(AXVPB* voice, uint32 device, uint32 deviceSubIndex, MixControl* control, uint32 mode)
	{
		// note - lfe is not copied from control
		cemuLog_log(LogType::SoundAPI, "MIXInitDeviceControl(0x{:0x}, 0x{:x}, 0x{:x}, 0x{:x}, 0x{:x} )", MEMPTR(voice).GetMPTR(), device, deviceSubIndex, MEMPTR(control).GetMPTR(), mode);
		CheckVoice(voice);

		cemu_assert_debug(device < AX_DEV_COUNT);
		cemu_assert_debug(control);

		AXVoiceBegin(voice);

		MixChannel& channel = g_snd_user_data.mix_channel[voice->index];
		channel.voice = voice;

		if (device == AX_DEV_TV)
		{
			cemu_assert_debug(deviceSubIndex == 0);
			_MIXChannelResetTV(&channel, deviceSubIndex);
			channel.tv_control.pan = control->pan;
			channel.tv_control.span = control->span;
			channel.tv_control.fader = control->fader;
			for (sint32 i=0; i<AX_AUX_BUS_COUNT; i++)
				channel.tv_control.aux[i] = control->aux[i];
			_MIXControl_SetDevicePan(&channel.tv_control, device, channel.tv_channels);
			channel.tv_mode = (mode & 0xF) | AX_UPDATE_MODE_40000000_VOLUME;
			_MIXUpdateTV(&channel);
		}
		else if (device == AX_DEV_DRC)
		{
			cemu_assert_debug(deviceSubIndex < 2);
			_MIXChannelResetDRC(&channel, deviceSubIndex);

			channel.drc_control[deviceSubIndex].pan = control->pan;
			channel.drc_control[deviceSubIndex].span = control->span;
			channel.drc_control[deviceSubIndex].fader = control->fader;
			for (sint32 i=0; i<AX_AUX_BUS_COUNT; i++)
				channel.drc_control[deviceSubIndex].aux[i] = control->aux[i];
			_MIXControl_SetDevicePan(&channel.drc_control[deviceSubIndex], device, channel.drc_channels[deviceSubIndex]);

			channel.drc_mode[deviceSubIndex] = (mode & 0xF) | AX_UPDATE_MODE_40000000_VOLUME;
			_MIXUpdateDRC(&channel, deviceSubIndex);
		}
		else if (device == AX_DEV_RMT)
		{
			cemu_assert_debug(deviceSubIndex < 4);
			_MIXChannelResetRmt(&channel, deviceSubIndex);

			channel.rmt_control[deviceSubIndex].pan = control->pan;
			channel.rmt_control[deviceSubIndex].span = control->span;
			channel.rmt_control[deviceSubIndex].fader = control->fader;
			for (sint32 i=0; i<AX_AUX_BUS_COUNT; i++)
				channel.rmt_control[deviceSubIndex].aux[i] = control->aux[i];

			_MIXControl_SetDevicePan(&channel.rmt_control[deviceSubIndex], device, channel.rmt_channels[deviceSubIndex]);

			channel.rmt_mode[deviceSubIndex] = (mode & 0xF);
#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
			for (sint32 i = 0; i < AX_MAX_NUM_RMT; ++i) // the library's update always steps all of them
				_MIXUpdateRmt(&channel, i);
#else
			_MIXUpdateRmt(&channel, deviceSubIndex);
#endif
		}

		AXVoiceEnd(voice);
	}


	void MIXInitInputControl(AXVPB* voice, uint16 input, uint32 mode)
	{
		cemuLog_log(LogType::SoundAPI, "MIXInitInputControl(0x{:x}, 0x{:x}, 0x{:x} )", MEMPTR(voice).GetMPTR(), input, mode);
		CheckVoice(voice);

		AXVoiceBegin(voice);
		MixChannel& channel = g_snd_user_data.mix_channel[voice->index];
		channel.update_mode = (mode & AX_UPDATE_MODE_8) | AX_UPDATE_MODE_10000000_INPUT_LEVEL;
		channel.input_level = input;

		AXVoiceEnd(voice);
	}

#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
	// PS5: all of the library's getters, setters and adjusters. A setter changes the control and flags the device; the voice gets it at the
	// next MIXUpdateSettings.
	static MixChannel& ChannelOf(AXVPB* voice)
	{
		CheckVoice(voice);
		return g_snd_user_data.mix_channel[voice->index];
	}

	struct VoiceScope
	{
		explicit VoiceScope(AXVPB* voice) : m_voice(voice) { AXVoiceBegin(voice); }
		~VoiceScope() { AXVoiceEnd(m_voice); }
		VoiceScope(const VoiceScope&) = delete;
		VoiceScope& operator=(const VoiceScope&) = delete;

	private:
		AXVPB* m_voice;
	};

	// one device of a channel: its control, mode, pan gains
	struct MixDevice
	{
		MixControl* control{};
		MixMode* mode{};
		sint16* channels{};
		uint32 type{};

		explicit operator bool() const { return control != nullptr; }
		void Changed() const { *mode |= AX_UPDATE_MODE_40000000_VOLUME; }
		void UpdatePan() const
		{
			_MIXControl_SetDevicePan(control, (int)type, channels);
			Changed();
		}
	};

	static MixDevice TVOf(MixChannel& channel)
	{
		return {&channel.tv_control, &channel.tv_mode, channel.tv_channels, (uint32)AX_DEV_TV};
	}

	static MixDevice DRCOf(MixChannel& channel, uint32 index = 0)
	{
		return {&channel.drc_control[index], &channel.drc_mode[index], channel.drc_channels[index], (uint32)AX_DEV_DRC};
	}

	static MixDevice RmtOf(MixChannel& channel, uint32 index)
	{
		return {&channel.rmt_control[index], &channel.rmt_mode[index], channel.rmt_channels[index], (uint32)AX_DEV_RMT};
	}

	// none for a device that doesn't exist: the call then does nothing (the library reports a wrong device and doesn't look at the index)
	static MixDevice DeviceOf(AXVPB* voice, uint32 device, uint32 index)
	{
		MixChannel& channel = ChannelOf(voice);
		if (device == AX_DEV_TV && index == 0)
			return TVOf(channel);
		if (device == AX_DEV_DRC && index < AX_MAX_NUM_DRC)
			return DRCOf(channel, index);
		if (device == AX_DEV_RMT && index < AX_MAX_NUM_RMT)
			return RmtOf(channel, index);
		cemuLog_log(LogType::APIErrors, "MIX: no device {} with index {}", device, index);
		return {};
	}

	static bool Replace(sint16be& field, sint32 value)
	{
		if ((sint16)field == value)
			return false;
		field = (sint16)value;
		return true;
	}

	static sint32 LimitPan(sint32 pan)
	{
		return std::clamp(pan, 0, 127);
	}

	// adjusted faders and sends stay within -90.6 and 6 dB; the sum is made in 16 bits
	static sint32 LimitLevel(sint32 level)
	{
		return std::clamp<sint32>((sint16)level, -906, 60);
	}

	/* input */
	sint32 MIXGetInput(AXVPB* voice)
	{
		return ChannelOf(voice).input_level;
	}

	void MIXAdjustInput(AXVPB* voice, sint32 delta)
	{
		MixChannel& channel = ChannelOf(voice);
		channel.input_level = (sint16)(channel.input_level + delta);
		channel.update_mode |= AX_UPDATE_MODE_10000000_INPUT_LEVEL;
	}

	void MIXMute(AXVPB* voice)
	{
		ChannelOf(voice).update_mode |= AX_UPDATE_MODE_8 | AX_UPDATE_MODE_10000000_INPUT_LEVEL;
	}

	void MIXUnMute(AXVPB* voice)
	{
		MixChannel& channel = ChannelOf(voice);
		channel.update_mode = (channel.update_mode & ~AX_UPDATE_MODE_8) | AX_UPDATE_MODE_10000000_INPUT_LEVEL;
	}

	uint32 MIXIsMute(AXVPB* voice)
	{
		return (ChannelOf(voice).update_mode & AX_UPDATE_MODE_8) != 0 ? 1 : 0;
	}

	/* TV */
	template<uint32 TBus>
	void MIXSetAux(AXVPB* voice, sint32 aux)
	{
		const MixDevice tv = TVOf(ChannelOf(voice));
		if (Replace(tv.control->aux[TBus], aux))
			tv.Changed();
	}

	template<uint32 TBus>
	sint32 MIXGetAux(AXVPB* voice)
	{
		return (sint16)ChannelOf(voice).tv_control.aux[TBus];
	}

	template<uint32 TBus>
	void MIXAdjustAux(AXVPB* voice, sint32 delta)
	{
		const MixDevice tv = TVOf(ChannelOf(voice));
		tv.control->aux[TBus] = (sint16)(tv.control->aux[TBus] + delta);
		tv.Changed();
	}

	// a pre-fader send doesn't follow the fader
	template<uint32 TBus, bool TPreFader>
	void MIXAuxFader(AXVPB* voice)
	{
		const MixDevice tv = TVOf(ChannelOf(voice));
		*tv.mode = TPreFader ? (*tv.mode | (1u << TBus)) : (*tv.mode & ~(1u << TBus));
		tv.Changed();
	}

	template<uint32 TBus>
	uint32 MIXAuxIsPostFader(AXVPB* voice)
	{
		return (ChannelOf(voice).tv_mode & (1u << TBus)) == 0 ? 1 : 0;
	}

	// The library flags the input and not the TV here: the new fader is heard with the next other change of the TV's mix
	void MIXSetFader(AXVPB* voice, sint32 fader)
	{
		MixChannel& channel = ChannelOf(voice);
		if (Replace(channel.tv_control.fader, fader))
			channel.update_mode |= AX_UPDATE_MODE_40000000_VOLUME;
	}

	sint32 MIXGetFader(AXVPB* voice)
	{
		return (sint16)ChannelOf(voice).tv_control.fader;
	}

	void MIXAdjustFader(AXVPB* voice, sint32 delta)
	{
		MixChannel& channel = ChannelOf(voice);
		channel.tv_control.fader = (sint16)(channel.tv_control.fader + delta);
		channel.update_mode |= AX_UPDATE_MODE_40000000_VOLUME;
	}

	void MIXSetPan(AXVPB* voice, sint32 pan)
	{
		const MixDevice tv = TVOf(ChannelOf(voice));
		if (Replace(tv.control->pan, LimitPan(pan)))
			tv.UpdatePan();
	}

	sint32 MIXGetPan(AXVPB* voice)
	{
		return (sint16)ChannelOf(voice).tv_control.pan;
	}

	void MIXAdjustPan(AXVPB* voice, sint32 delta)
	{
		MIXSetPan(voice, MIXGetPan(voice) + delta);
	}

	void MIXSetSPan(AXVPB* voice, sint32 span)
	{
		const MixDevice tv = TVOf(ChannelOf(voice));
		if (Replace(tv.control->span, LimitPan(span)))
			tv.UpdatePan();
	}

	sint32 MIXGetSPan(AXVPB* voice)
	{
		return (sint16)ChannelOf(voice).tv_control.span;
	}

	void MIXAdjustSPan(AXVPB* voice, sint32 delta)
	{
		MIXSetSPan(voice, MIXGetSPan(voice) + delta);
	}

	/* the first GamePad */
	void MIXDRCSetAux(AXVPB* voice, sint32 aux)
	{
		const MixDevice drc = DRCOf(ChannelOf(voice));
		if (Replace(drc.control->aux[0], aux))
			drc.Changed();
	}

	sint32 MIXDRCGetAux(AXVPB* voice)
	{
		return (sint16)ChannelOf(voice).drc_control[0].aux[0];
	}

	void MIXDRCAdjustAux(AXVPB* voice, sint32 delta)
	{
		const MixDevice drc = DRCOf(ChannelOf(voice));
		drc.control->aux[0] = (sint16)(drc.control->aux[0] + delta);
		drc.Changed();
	}

	void MIXDRCSetFader(AXVPB* voice, sint32 fader)
	{
		MixChannel& channel = ChannelOf(voice);
		if (!Replace(channel.drc_control[0].fader, fader))
			return;
		channel.update_mode |= AX_UPDATE_MODE_40000000_VOLUME;
		channel.drc_mode[0] |= AX_UPDATE_MODE_40000000_VOLUME;
	}

	sint32 MIXDRCGetFader(AXVPB* voice)
	{
		return (sint16)ChannelOf(voice).drc_control[0].fader;
	}

	void MIXDRCAdjustFader(AXVPB* voice, sint32 delta)
	{
		const MixDevice drc = DRCOf(ChannelOf(voice));
		drc.control->fader = (sint16)(drc.control->fader + delta);
		drc.Changed();
	}

	void MIXDRCSetPan(AXVPB* voice, sint32 pan)
	{
		const MixDevice drc = DRCOf(ChannelOf(voice));
		drc.control->pan = (sint16)LimitPan(pan);
		drc.UpdatePan();
	}

	sint32 MIXDRCGetPan(AXVPB* voice)
	{
		return (sint16)ChannelOf(voice).drc_control[0].pan;
	}

	void MIXDRCAdjustPan(AXVPB* voice, sint32 delta)
	{
		MIXDRCSetPan(voice, MIXDRCGetPan(voice) + delta);
	}

	void MIXDRCSetSPan(AXVPB* voice, sint32 span)
	{
		const MixDevice drc = DRCOf(ChannelOf(voice));
		drc.control->span = (sint16)LimitPan(span);
		drc.UpdatePan();
	}

	sint32 MIXDRCGetSPan(AXVPB* voice)
	{
		return (sint16)ChannelOf(voice).drc_control[0].span;
	}

	void MIXDRCAdjustSPan(AXVPB* voice, sint32 delta)
	{
		MIXDRCSetSPan(voice, MIXDRCGetSPan(voice) + delta);
	}

	// the GamePad's send always follows its fader: both only bring the mix up to date
	void MIXDRCAuxPostFader(AXVPB* voice)
	{
		DRCOf(ChannelOf(voice)).Changed();
	}

	void MIXDRCAuxPreFader(AXVPB* voice)
	{
		DRCOf(ChannelOf(voice)).Changed();
	}

	uint32 MIXDRCAuxIsPostFader(AXVPB* voice)
	{
		return 1;
	}

	void MIXDRCInitVoice(AXVPB* voice, uint32 index, uint32 flags, sint32 aux, sint32 pan, sint32 span, sint32 fader)
	{
		const MixDevice drc = DeviceOf(voice, AX_DEV_DRC, index);
		if (!drc)
			return;
		VoiceScope scope(voice);
		MixChannel& channel = ChannelOf(voice);
		_MIXChannelResetDRC(&channel, index);
		drc.control->aux[0] = (sint16)aux;
		drc.control->pan = (sint16)pan;
		drc.control->span = (sint16)span;
		drc.control->fader = (sint16)fader;
		*drc.mode = flags & AX_UPDATE_MODE_40000007;
		drc.UpdatePan();
		_MIXUpdateDRC(&channel, index);
	}

	/* remotes */
	void MIXRmtSetFader(AXVPB* voice, uint32 index, sint32 fader)
	{
		if (const MixDevice rmt = DeviceOf(voice, AX_DEV_RMT, index))
		{
			rmt.control->fader = (sint16)fader;
			rmt.Changed();
		}
	}

	sint32 MIXRmtGetFader(AXVPB* voice, uint32 index)
	{
		const MixDevice rmt = DeviceOf(voice, AX_DEV_RMT, index);
		return rmt ? (sint16)rmt.control->fader : 0;
	}

	void MIXRmtAdjustFader(AXVPB* voice, uint32 index, sint32 delta)
	{
		MIXRmtSetFader(voice, index, MIXRmtGetFader(voice, index) + delta);
	}

	void MIXRmtSetAux(AXVPB* voice, uint32 index, sint32 aux)
	{
		if (const MixDevice rmt = DeviceOf(voice, AX_DEV_RMT, index))
		{
			rmt.control->aux[0] = (sint16)aux;
			rmt.Changed();
		}
	}

	sint32 MIXRmtGetAux(AXVPB* voice, uint32 index)
	{
		const MixDevice rmt = DeviceOf(voice, AX_DEV_RMT, index);
		return rmt ? (sint16)rmt.control->aux[0] : 0;
	}

	void MIXRmtAdjustAux(AXVPB* voice, uint32 index, sint32 delta)
	{
		MIXRmtSetAux(voice, index, MIXRmtGetAux(voice, index) + delta);
	}

	// The library's bit here is the remote's number, not the send's, and both calls clear it
	void MIXRmtAuxPostFader(AXVPB* voice, uint32 index)
	{
		if (const MixDevice rmt = DeviceOf(voice, AX_DEV_RMT, index))
		{
			*rmt.mode &= ~(1u << index);
			rmt.Changed();
		}
	}

	void MIXRmtAuxPreFader(AXVPB* voice, uint32 index)
	{
		MIXRmtAuxPostFader(voice, index);
	}

	uint32 MIXRmtAuxIsPostFader(AXVPB* voice, uint32 index)
	{
		const MixDevice rmt = DeviceOf(voice, AX_DEV_RMT, index);
		return !rmt || (*rmt.mode & (1u << index)) == 0 ? 1 : 0;
	}

	void MIXRmtSetVolumes(AXVPB* voice, uint32 mode, sint32 fader0, sint32 fader1, sint32 fader2, sint32 fader3, sint32 aux0, sint32 aux1, sint32 aux2, sint32 aux3)
	{
		MixChannel& channel = ChannelOf(voice);
		const sint32 faders[AX_MAX_NUM_RMT]{fader0, fader1, fader2, fader3}, sends[AX_MAX_NUM_RMT]{aux0, aux1, aux2, aux3};
		channel.rmt_mode[0] |= mode & 0xF;
		for (uint32 i = 0; i < AX_MAX_NUM_RMT; ++i)
		{
			const MixDevice rmt = RmtOf(channel, i);
			rmt.control->fader = (sint16)faders[i];
			rmt.control->aux[0] = (sint16)sends[i];
			rmt.Changed();
		}
	}

	/* any device */
	MixSoundMode MIXGetDeviceSoundMode(uint32 device)
	{
		const DeviceInfo& info = g_snd_user_data.device_info;
		return device == AX_DEV_TV ? info.tv_sound_mode : device == AX_DEV_DRC ? info.drc_sound_mode : info.rmt_sound_mode;
	}

	void MIXSetDeviceFader(AXVPB* voice, uint32 device, uint32 index, sint32 fader)
	{
		VoiceScope scope(voice);
		const MixDevice d = DeviceOf(voice, device, index);
		if (d && Replace(d.control->fader, fader))
			d.Changed();
	}

	sint32 MIXGetDeviceFader(AXVPB* voice, uint32 device, uint32 index)
	{
		const MixDevice d = DeviceOf(voice, device, index);
		return d ? (sint16)d.control->fader : 0;
	}

	void MIXAdjustDeviceFader(AXVPB* voice, uint32 device, uint32 index, sint32 delta)
	{
		MIXSetDeviceFader(voice, device, index, LimitLevel(MIXGetDeviceFader(voice, device, index) + delta));
	}

	void MIXSetDevicePan(AXVPB* voice, uint32 device, uint32 index, sint32 pan)
	{
		VoiceScope scope(voice);
		const MixDevice d = DeviceOf(voice, device, index);
		if (d && Replace(d.control->pan, pan))
			d.UpdatePan();
	}

	sint32 MIXGetDevicePan(AXVPB* voice, uint32 device, uint32 index)
	{
		const MixDevice d = DeviceOf(voice, device, index);
		return d ? (sint16)d.control->pan : 0;
	}

	void MIXAdjustDevicePan(AXVPB* voice, uint32 device, uint32 index, sint32 delta)
	{
		MIXSetDevicePan(voice, device, index, LimitPan(MIXGetDevicePan(voice, device, index) + delta));
	}

	void MIXSetDeviceSPan(AXVPB* voice, uint32 device, uint32 index, sint32 span)
	{
		VoiceScope scope(voice);
		const MixDevice d = DeviceOf(voice, device, index);
		if (d && Replace(d.control->span, span))
			d.UpdatePan();
	}

	sint32 MIXGetDeviceSPan(AXVPB* voice, uint32 device, uint32 index)
	{
		const MixDevice d = DeviceOf(voice, device, index);
		return d ? (sint16)d.control->span : 0;
	}

	void MIXAdjustDeviceSPan(AXVPB* voice, uint32 device, uint32 index, sint32 delta)
	{
		MIXSetDeviceSPan(voice, device, index, LimitPan(MIXGetDeviceSPan(voice, device, index) + delta));
	}

	// only the TV has a subwoofer
	void MIXSetDeviceLFE(AXVPB* voice, uint32 device, uint32 index, sint32 lfe)
	{
		VoiceScope scope(voice);
		if (device != AX_DEV_TV)
		{
			cemuLog_log(LogType::APIErrors, "MIXSetDeviceLFE(): Device must be TV");
			return;
		}
		const MixDevice tv = DeviceOf(voice, device, index);
		if (tv && Replace(tv.control->lfe, lfe))
			tv.Changed();
	}

	sint32 MIXGetDeviceLFE(AXVPB* voice, uint32 device, uint32 index)
	{
		return device == AX_DEV_TV ? (sint16)ChannelOf(voice).tv_control.lfe : 0;
	}

	void MIXAdjustDeviceLFE(AXVPB* voice, uint32 device, uint32 index, sint32 delta)
	{
		MIXSetDeviceLFE(voice, device, index, LimitLevel(MIXGetDeviceLFE(voice, device, index) + delta));
	}

	void MIXSetDeviceAux(AXVPB* voice, uint32 device, uint32 index, uint32 bus, sint32 aux)
	{
		VoiceScope scope(voice);
		const MixDevice d = DeviceOf(voice, device, index);
		if (d && bus < AX_AUX_BUS_COUNT && Replace(d.control->aux[bus], aux))
			d.Changed();
	}

	sint32 MIXGetDeviceAux(AXVPB* voice, uint32 device, uint32 index, uint32 bus)
	{
		const MixDevice d = DeviceOf(voice, device, index);
		return d && bus < AX_AUX_BUS_COUNT ? (sint16)d.control->aux[bus] : 0;
	}

	void MIXAdjustDeviceAux(AXVPB* voice, uint32 device, uint32 index, uint32 bus, sint32 delta)
	{
		MIXSetDeviceAux(voice, device, index, bus, LimitLevel(MIXGetDeviceAux(voice, device, index, bus) + delta));
	}

	template<bool TPreFader>
	void MIXDeviceAuxFader(AXVPB* voice, uint32 device, uint32 index, uint32 bus)
	{
		VoiceScope scope(voice);
		const MixDevice d = DeviceOf(voice, device, index);
		if (!d)
			return;
		if (bus < AX_AUX_BUS_COUNT)
			*d.mode = TPreFader ? (*d.mode | (1u << bus)) : (*d.mode & ~(1u << bus));
		d.Changed();
	}

	uint32 MIXDeviceAuxIsPostFader(AXVPB* voice, uint32 device, uint32 index, uint32 bus)
	{
		const MixDevice d = DeviceOf(voice, device, index);
		return !d || bus >= AX_AUX_BUS_COUNT || (*d.mode & (1u << bus)) == 0 ? 1 : 0;
	}

	/* reset, end */
	void MIXResetControls(AXVPB* voice)
	{
		MIXResetChannelData(&ChannelOf(voice));
	}

	void MIXResetDeviceControl(AXVPB* voice, uint32 device, uint32 index)
	{
		VoiceScope scope(voice);
		const MixDevice d = DeviceOf(voice, device, index);
		if (!d)
			return;
		MixChannel& channel = ChannelOf(voice);
		const sint16 rmtLfe = channel.rmt_control[index].lfe;
		if (device == AX_DEV_TV)
			_MIXChannelResetTV(&channel, index);
		else if (device == AX_DEV_DRC)
			_MIXChannelResetDRC(&channel, index);
		else
			_MIXChannelResetRmt(&channel, index);
		channel.rmt_control[index].lfe = rmtLfe; // unlike MIXAssignChannel, this one takes the device's own
		d.control->lfe = -960;
		*d.mode = AX_UPDATE_MODE_50000000;
		_MIXControl_SetDevicePan(d.control, (int)device, d.channels);
	}

	void MIXResetAllDeviceControls(AXVPB* voice)
	{
		MIXResetDeviceControl(voice, AX_DEV_TV, 0);
		for (uint32 i = 0; i < AX_MAX_NUM_DRC; ++i)
			MIXResetDeviceControl(voice, AX_DEV_DRC, i);
		for (uint32 i = 0; i < AX_MAX_NUM_RMT; ++i)
			MIXResetDeviceControl(voice, AX_DEV_RMT, i);
	}

	// The caller's memory for the mixer's state isn't used: the state is kept outside the console's memory
	void MIXInitSpecifyMem(void* memory)
	{
		if (memory)
			MIXInit();
	}

	void MIXQuit()
	{
		g_snd_user_data.initialized = false;
	}

#else
	void MIXSetDeviceFader(AXVPB* vpb, uint32 device, uint32 deviceIndex, sint16 newFader)
	{
		CheckVoice(vpb);
		cemu_assert(device < AX_DEV_COUNT);
		MixChannel& mixChannel = g_snd_user_data.mix_channel[vpb->index];

		AXVoiceBegin(vpb);
		MixControl& mixControl = mixChannel.GetMixControl(device, deviceIndex);
		MixMode& mixMode = mixChannel.GetMode(device, deviceIndex);
		if (mixControl.fader == newFader)
		{
			AXVoiceEnd(vpb);
			return;
		}
		mixControl.fader = newFader;
		mixMode |= AX_UPDATE_MODE_40000000_VOLUME;
		AXVoiceEnd(vpb);
	}

	void MIXSetDevicePan(AXVPB* vpb, uint32 device, uint32 deviceIndex, sint16 newPan)
	{
		CheckVoice(vpb);
		cemu_assert(device < AX_DEV_COUNT);
		MixChannel& mixChannel = g_snd_user_data.mix_channel[vpb->index];

		AXVoiceBegin(vpb);
		MixControl& mixControl = mixChannel.GetMixControl(device, deviceIndex);
		MixMode& mixMode = mixChannel.GetMode(device, deviceIndex);
		sint16* deviceChannels = mixChannel.GetChannels(device, deviceIndex);
		if (mixControl.pan == newPan)
		{
			AXVoiceEnd(vpb);
			return;
		}
		mixControl.pan = newPan;
		_MIXControl_SetDevicePan(&mixControl, device, deviceChannels);
		mixMode |= AX_UPDATE_MODE_40000000_VOLUME;
		AXVoiceEnd(vpb);
	}

	void MIXSetDeviceSPan(AXVPB* vpb, uint32 device, uint32 deviceIndex, sint16 newSPan)
	{
		CheckVoice(vpb);
		cemu_assert(device < AX_DEV_COUNT);
		MixChannel& mixChannel = g_snd_user_data.mix_channel[vpb->index];

		AXVoiceBegin(vpb);
		MixControl& mixControl = mixChannel.GetMixControl(device, deviceIndex);
		MixMode& mixMode = mixChannel.GetMode(device, deviceIndex);
		sint16* deviceChannels = mixChannel.GetChannels(device, deviceIndex);
		if (mixControl.span == newSPan)
		{
			AXVoiceEnd(vpb);
			return;
		}
		mixControl.span = newSPan;
		_MIXControl_SetDevicePan(&mixControl, device, deviceChannels);
		mixMode |= AX_UPDATE_MODE_40000000_VOLUME;
		AXVoiceEnd(vpb);
	}

	void MIXSetDeviceLFE(AXVPB* vpb, uint32 device, uint32 deviceIndex, sint16 newLFE)
	{
		CheckVoice(vpb);
		cemu_assert(device < AX_DEV_COUNT);
		MixChannel& mixChannel = g_snd_user_data.mix_channel[vpb->index];
		AXVoiceBegin(vpb);
		if (device != AX_DEV_TV)
		{
			cemuLog_log(LogType::APIErrors, "MIXSetDeviceLFE(): Device must be TV");
			AXVoiceEnd(vpb);
			return;
		}
		cemu_assert(deviceIndex == 0);
		MixControl& mixControl = mixChannel.GetMixControl(device, 0);
		MixMode& mixMode = mixChannel.GetMode(device, 0);
		if (mixControl.lfe == newLFE)
		{
			AXVoiceEnd(vpb);
			return;
		}
		mixControl.lfe = newLFE;
		mixMode |= AX_UPDATE_MODE_40000000_VOLUME;
		AXVoiceEnd(vpb);
	}

	void MIXSetDeviceAux(AXVPB* vpb, uint32 device, uint32 deviceIndex, uint32 aux, sint16 newAux)
	{
		CheckVoice(vpb);
		cemu_assert(device < AX_DEV_COUNT);
		cemu_assert(aux < AX_AUX_BUS_COUNT);

		MixChannel& mixChannel = g_snd_user_data.mix_channel[vpb->index];

		AXVoiceBegin(vpb);
		MixControl& mixControl = mixChannel.GetMixControl(device, deviceIndex);
		MixMode& mixMode = mixChannel.GetMode(device, deviceIndex);

		if (mixControl.aux[aux] == newAux)
		{
			AXVoiceEnd(vpb);
			return;
		}

		mixControl.aux[aux] = newAux;
		mixMode |= AX_UPDATE_MODE_40000000_VOLUME;

		AXVoiceEnd(vpb);
	}

#endif
	struct AXPBADPCM
	{
		uint16be table[8][2]; // 0x00
		uint16be gain;
		uint16be predicator;
		uint16be yn1;
		uint16be yn2;
	};

	struct AXPBADPCMLOOP
	{
		uint16be predicator; // 0x00
		uint16be yn1; // 0x02
		uint16be yn2; // 0x04
	};

	struct SPAdpcmEntry
	{
		AXPBADPCM adpcm;
		AXPBADPCMLOOP adpcmLoop;
	};

	struct SPSoundEntry
	{
		uint32be type; // 0x00
		uint32be sampleRate; // 0x04
		uint32be loopAddress; // 0x08
		uint32be loopEndAddress; // 0x0C
		uint32be endOffset; // 0x10
		uint32be currentOffset; // 0x14
		MEMPTR<SPAdpcmEntry> adpcmEntry; // 0x18
	};
	static_assert(sizeof(SPSoundEntry) == 0x1C);

	struct SPSoundTable
	{
		uint32be count;
		SPSoundEntry entries[1];
	};

#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
	// PS5: the tables' sample memory, which SPPrepareSound looks up by the sound's address, and the ADPCM blocks behind the entries
	struct SoundTableEntry
	{
		SPSoundTable* table;
		uint8* samples;
	};
	static std::array<SoundTableEntry, 128> s_soundTables{};

	static uint8* SamplesOf(const SPSoundEntry* entry)
	{
		for (const SoundTableEntry& t : s_soundTables)
		{
			if (t.table && entry >= t.table->entries && entry < t.table->entries + (uint32)t.table->count)
				return t.samples;
		}
		return nullptr;
	}

	static void RegisterSoundTable(SPSoundTable* table, uint8* samples)
	{
		for (SoundTableEntry& t : s_soundTables)
		{
			if (!t.table || t.table == table)
			{
				t = {table, samples};
				return;
			}
		}
		cemuLog_log(LogType::APIErrors, "SPInitSoundTable: more than {} tables", s_soundTables.size());
	}

	// the format of a sound: even types play once, odd ones loop
	enum : uint32
	{
		SP_ADPCM = 0,
		SP_PCM16 = 2,
		SP_PCM8 = 4,
		SP_TYPES = 6
	};

	void SPInitSoundTable(SPSoundTable* soundTable, uint8* samples, uint32be* endOffsetPtr)
	{
		cemuLog_log(LogType::SoundAPI, "SPInitSoundTable(0x{:x}, 0x{:x}, 0x{:x} )", MEMPTR(soundTable).GetMPTR(), MEMPTR(samples).GetMPTR(), MEMPTR(endOffsetPtr).GetMPTR());
		if (!soundTable || !samples)
			return;
		RegisterSoundTable(soundTable, samples);

		const uint32 count = soundTable->count;
		auto* adpcm = (SPAdpcmEntry*)(soundTable->entries + count);
		uint32 size = 0;
		for (uint32 i = 0; i < count; ++i)
		{
			SPSoundEntry& entry = soundTable->entries[i];
			const uint32 type = entry.type, end = entry.endOffset;
			if (type >= SP_TYPES)
				continue;
			const uint32 format = type & ~1u;
			if (format == SP_ADPCM)
				entry.adpcmEntry = adpcm++;
			if ((type & 1) == 0)
			{
				entry.loopAddress = entry.currentOffset;
				entry.loopEndAddress = 0;
			}
			size = std::max(size, format == SP_ADPCM ? end >> 1 : format == SP_PCM16 ? end << 1 : end);
		}
		if (endOffsetPtr)
			*endOffsetPtr = size;
	}

#else
	void SPInitSoundTable(SPSoundTable* soundTable, uint8* samples, uint32be* endOffsetPtr)
	{
		cemuLog_log(LogType::SoundAPI, "SPInitSoundTable(0x{:x}, 0x{:x}, 0x{:x} )", MEMPTR(soundTable).GetMPTR(), MEMPTR(samples).GetMPTR(), MEMPTR(endOffsetPtr).GetMPTR());
		if (!soundTable)
			return;

		if (!samples)
			return;

		uint32be endOffset = 0;
		for(uint32 i = 0; i < soundTable->count; ++i)
		{
			auto& entryPtr = soundTable->entries[i];
			if(entryPtr.type == 0)
			{
				entryPtr.loopAddress = entryPtr.currentOffset;
				entryPtr.loopEndAddress = 0;
				uint32be tmp = entryPtr.endOffset >> 1;
				if (tmp > endOffset)
					endOffset = tmp;
				/// ???
			}
			else if (entryPtr.type == 1)
			{
				uint32be tmp = entryPtr.endOffset >> 1;
				if (tmp > endOffset)
					endOffset = tmp;
				/// ???
			}
			else if (entryPtr.type == 2)
			{
				entryPtr.loopAddress = entryPtr.currentOffset;
				entryPtr.loopEndAddress = 0;
				uint32be tmp = entryPtr.endOffset << 1;
				if (tmp > endOffset)
					endOffset = tmp;
			}
			else if (entryPtr.type == 3)
			{
				uint32be tmp = entryPtr.endOffset << 1;
				if (tmp > endOffset)
					endOffset = tmp;
			}
			else if (entryPtr.type == 4)
			{
				entryPtr.loopAddress = entryPtr.currentOffset;
				entryPtr.loopEndAddress = 0;

				if (entryPtr.endOffset > endOffset)
					endOffset = entryPtr.endOffset;
			}
			else if (entryPtr.type == 5)
			{
				if (entryPtr.endOffset > endOffset)
					endOffset = entryPtr.endOffset;
			}
		}


		if (endOffsetPtr)
			*endOffsetPtr = endOffset;

	}

#endif
	SPSoundEntry* SPGetSoundEntry(SPSoundTable* soundTable, uint32 index)
	{
		cemuLog_log(LogType::SoundAPI, "SPGetSoundEntry(0x{:x}, {})", MEMPTR(soundTable).GetMPTR(), index);
		if (!soundTable)
			return nullptr;

		if (soundTable->count <= index)
			return nullptr;

		return &soundTable->entries[index];
	}

#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
	// PS5: a voice made ready to play a table's sound at a sample rate
	void SPPrepareSound(SPSoundEntry* entry, AXVPB* voice, uint32 sampleRate)
	{
		if (!entry || !voice)
			return;
		VoiceScope scope(voice);
		const uint32 type = entry->type;
		if (type >= SP_TYPES)
			return;
		const uint32 format = type & ~1u;
		const bool loops = (type & 1) != 0;

		AXPBOFFSET_t offsets{};
		offsets.format = _swapEndianU16(format == SP_ADPCM ? AX_FORMAT_ADPCM : format == SP_PCM16 ? AX_FORMAT_PCM16 : AX_FORMAT_PCM8);
		offsets.loopFlag = _swapEndianU16(loops ? 1 : 0);
		offsets.loopOffset = _swapEndianU32(entry->loopAddress);
		offsets.endOffset = _swapEndianU32(loops ? entry->loopEndAddress : entry->endOffset);
		offsets.currentOffset = _swapEndianU32(entry->currentOffset);
		offsets.samples = _swapEndianU32(MEMPTR(SamplesOf(entry)).GetMPTR());
		AXSetVoiceOffsets(voice, &offsets);

		SPAdpcmEntry* block = format == SP_ADPCM ? entry->adpcmEntry.GetPtr() : nullptr;
		AXPBADPCM_t adpcm{};
		static_assert(sizeof(adpcm) == sizeof(AXPBADPCM));
		if (block)
			memcpy(&adpcm, &block->adpcm, sizeof(adpcm));
		else
			adpcm.gain = _swapEndianU16(format == SP_PCM8 ? 0x100 : 0x800);
		AXSetVoiceAdpcm(voice, &adpcm);

		const float scaled = 65536.0f * ((float)sampleRate / (float)AXGetInputSamplesPerSec());
		const uint32 ratio = scaled >= 4294967296.0f ? 0xFFFFFFFF : (uint32)scaled;
		AXPBSRC_t src{};
		src.ratioHigh = _swapEndianU16((uint16)(ratio >> 16));
		src.ratioLow = _swapEndianU16((uint16)ratio);
		AXSetVoiceSrc(voice, &src);

		if (block && loops)
		{
			AXPBADPCMLOOP_t loop;
			static_assert(sizeof(loop) == sizeof(AXPBADPCMLOOP));
			memcpy(&loop, &block->adpcmLoop, sizeof(loop));
			AXSetVoiceAdpcmLoop(voice, &loop);
		}
	}

	// a looping voice plays on to the sound's end
	void SPPrepareEnd(SPSoundEntry* entry, AXVPB* voice)
	{
		if (!entry || !voice)
			return;
		VoiceScope scope(voice);
		AXSetVoiceLoop(voice, 0);
		AXSetVoiceEndOffset(voice, entry->endOffset);
	}

#endif
	MEMPTR<void> s_fxAlloc = nullptr;
	MEMPTR<void> s_fxFree = nullptr;

	void _AXDefaultHook_alloc(PPCInterpreter_t* hCPU)
	{
		uint32 size = hCPU->gpr[3];
		MEMPTR<void> mem = coreinit::_weak_MEMAllocFromDefaultHeap(size);
		osLib_returnFromFunction(hCPU, mem.GetMPTR());
	}

	void _AXDefaultHook_free(PPCInterpreter_t* hCPU)
	{
		MEMPTR<void> mem{ hCPU->gpr[3] };
		coreinit::_weak_MEMFreeToDefaultHeap(mem.GetPtr());
		osLib_returnFromFunction(hCPU, 0); // PS5: Cemu never went back to the title here
	}

	void AXFXInitDefaultHooks()
	{
		// todo - this should only be applied when the library is loaded? MIXInit() does not affect this?
		if (!s_fxAlloc)
		{
			s_fxAlloc = RPLLoader_MakePPCCallable(_AXDefaultHook_alloc);
			s_fxFree = RPLLoader_MakePPCCallable(_AXDefaultHook_free);
		}
	}

	void AXFXSetHooks(void* allocFunc, void* freeFunc)
	{
		s_fxAlloc = allocFunc;
		s_fxFree = freeFunc;
	}

	void AXFXGetHooks(MEMPTR<void>* allocFuncOut, MEMPTR<void>* freeFuncOut)
	{
		*allocFuncOut = s_fxAlloc;
		*freeFuncOut = s_fxFree;
	}

	void* AXFXInternalAlloc(uint32 size, bool clearToZero)
	{
		if (s_fxAlloc)
		{
			MEMPTR<void> mem{ PPCCoreCallback(s_fxAlloc, size) };
			if (clearToZero)
				memset(mem.GetPtr(), 0, size);
			return mem.GetPtr();
		}
		void* mem = coreinit::_weak_MEMAllocFromDefaultHeapEx(size, 4);
		if (clearToZero)
			memset(mem, 0, size);
		return mem;
	}

	void AXFXInternalFree(void* mem)
	{
		if (s_fxFree)
		{
			PPCCoreCallback(s_fxFree, mem);
			return;
		}
		coreinit::_weak_MEMFreeToDefaultHeap(mem);
	}

	/* AUX callback */

	struct AUXCBSAMPLEDATA
	{
		MEMPTR<sint32be> channelSamples[6];
	};

	/* AXFXDelay, AXFXReverbHi, AXFXReverbStd: a game's structure starts with room for the effect's own state, then come the settings (offsets checked below) */

	template<size_t ROOM>
	struct AXFXRoom
	{
		template<typename T>
		T& Get()
		{
			static_assert(sizeof(T) + sizeof(MEMPTR<void>) + sizeof(uint32) <= ROOM && alignof(T) <= 4);
			return *reinterpret_cast<T*>(state);
		}

		// the lines of the effect, from the allocator the game set. They stay when they are large enough
		bool Reserve(uint32 size)
		{
			if (lines && linesSize >= size)
				return true;
			Release();
			lines = AXFXInternalAlloc(size, false);
			linesSize = lines ? size : 0;
			return lines != nullptr;
		}

		void Release()
		{
			if (lines)
				AXFXInternalFree(lines.GetPtr());
			lines = nullptr;
			linesSize = 0;
		}

		MEMPTR<void> lines;
		uint32be linesSize;
		uint8 state[ROOM - 8];
	};

	struct AXFXBus
	{
		MEMPTR<sint32be> channel[axfx::CHANNELS];
	};

	struct AXFXReverbHiExpData
	{
		using Effect = axfx::Reverb<true>;
		AXFXRoom<0x110> room;
		/* +0x110 */ uint32be earlyMode;
		/* +0x114 */ float32be preDelayMax; // seconds
		/* +0x118 */ float32be preDelay;
		/* +0x11C */ uint32be lateMode;
		/* +0x120 */ float32be lateTime;
		/* +0x124 */ float32be coloration;
		/* +0x128 */ float32be damping;
		/* +0x12C */ float32be crosstalk;
		/* +0x130 */ float32be earlyGain;
		/* +0x134 */ float32be lateGain;
		/* +0x138 */ MEMPTR<AXFXBus> busIn;
		/* +0x13C */ MEMPTR<AXFXBus> busOut;
		/* +0x140 */ float32be outGain;
		/* +0x144 */ float32be sendGain;

		axfx::ReverbParams GetParams() const
		{
			return {earlyMode, preDelayMax, preDelay, lateMode, lateTime, coloration, damping, crosstalk, earlyGain, lateGain, outGain, sendGain};
		}
	};
	static_assert(offsetof(AXFXReverbHiExpData, sendGain) == 0x144);

	struct AXFXReverbHiData : AXFXReverbHiExpData
	{
		/* +0x148 */ float32be simpleColoration;
		/* +0x14C */ float32be mix;
		/* +0x150 */ float32be time;
		/* +0x154 */ float32be simpleDamping;
		/* +0x158 */ float32be simplePreDelay;
		/* +0x15C */ float32be simpleCrosstalk;

		void ApplySimple()
		{
			earlyMode = 0;
			preDelayMax = simplePreDelay;
			preDelay = simplePreDelay;
			lateMode = 0;
			lateTime = time;
			coloration = simpleColoration;
			damping = simpleDamping;
			crosstalk = simpleCrosstalk;
			earlyGain = 0.0f;
			lateGain = 1.0f;
			busIn = nullptr;
			busOut = nullptr;
			outGain = mix;
			sendGain = 0.0f;
		}
	};
	static_assert(sizeof(AXFXReverbHiData) == 0x160);

	struct AXFXReverbStdExpData
	{
		using Effect = axfx::Reverb<false>;
		AXFXRoom<0xB4> room;
		/* +0xB4 */ uint32be earlyMode;
		/* +0xB8 */ float32be preDelayMax;
		/* +0xBC */ float32be preDelay;
		/* +0xC0 */ uint32be lateMode;
		/* +0xC4 */ float32be lateTime;
		/* +0xC8 */ float32be coloration;
		/* +0xCC */ float32be damping;
		/* +0xD0 */ float32be earlyGain;
		/* +0xD4 */ float32be lateGain;
		/* +0xD8 */ MEMPTR<AXFXBus> busIn;
		/* +0xDC */ MEMPTR<AXFXBus> busOut;
		/* +0xE0 */ float32be outGain;
		/* +0xE4 */ float32be sendGain;

		axfx::ReverbParams GetParams() const
		{
			return {earlyMode, preDelayMax, preDelay, lateMode, lateTime, coloration, damping, 0.0f, earlyGain, lateGain, outGain, sendGain};
		}
	};
	static_assert(offsetof(AXFXReverbStdExpData, sendGain) == 0xE4);

	struct AXFXReverbStdData : AXFXReverbStdExpData
	{
		/* +0xE8 */ float32be simpleColoration;
		/* +0xEC */ float32be mix;
		/* +0xF0 */ float32be time;
		/* +0xF4 */ float32be simpleDamping;
		/* +0xF8 */ float32be simplePreDelay;

		void ApplySimple()
		{
			earlyMode = 0;
			preDelayMax = simplePreDelay;
			preDelay = simplePreDelay;
			lateMode = 0;
			lateTime = time;
			coloration = simpleColoration;
			damping = simpleDamping;
			earlyGain = 0.0f;
			lateGain = 1.0f;
			busIn = nullptr;
			busOut = nullptr;
			outGain = mix;
			sendGain = 0.0f;
		}
	};
	static_assert(sizeof(AXFXReverbStdData) == 0xFC);

	struct AXFXDelayExpData
	{
		AXFXRoom<0x38> room;
		/* +0x38 */ float32be delayMax; // milliseconds
		/* +0x3C */ float32be delay;
		/* +0x40 */ float32be feedback;
		/* +0x44 */ float32be lowPass;
		/* +0x48 */ MEMPTR<AXFXBus> busIn;
		/* +0x4C */ MEMPTR<AXFXBus> busOut;
		/* +0x50 */ float32be outGain;
		/* +0x54 */ float32be sendGain;
	};
	static_assert(sizeof(AXFXDelayExpData) == 0x58);

	struct AXFXDelayData
	{
		AXFXRoom<0x40> room;
		/* +0x40 */ uint32be delay[axfx::CHANNELS];	   // milliseconds
		/* +0x4C */ uint32be feedback[axfx::CHANNELS]; // percent
		/* +0x58 */ uint32be outGain[axfx::CHANNELS];  // percent
	};
	static_assert(sizeof(AXFXDelayData) == 0x64);

	// a block of the mixer (3 ms) in host byte order
	constexpr sint32 AXFX_MAX_SAMPLES = 144;

	struct AXFXHostBlock : axfx::Block
	{
		AXFXHostBlock()
		{
			samples = std::min<sint32>(snd_core::AXGetInputSamplesPerFrame(), AXFX_MAX_SAMPLES);
			for (sint32 c = 0; c < axfx::CHANNELS; c++)
				channel[c] = data[c];
		}

		void Load(const MEMPTR<sint32be>* guest)
		{
			for (sint32 c = 0; c < axfx::CHANNELS; c++)
				for (sint32 i = 0; i < samples; i++)
					data[c][i] = guest[c] ? (sint32)guest[c][i] : 0;
		}

		void Store(const MEMPTR<sint32be>* guest) const
		{
			for (sint32 c = 0; c < axfx::CHANNELS; c++)
				for (sint32 i = 0; guest[c] && i < samples; i++)
					guest[c][i] = data[c][i];
		}

		sint32 data[axfx::CHANNELS][AXFX_MAX_SAMPLES];
	};

	template<typename TRun>
	void AXFXProcess(AUXCBSAMPLEDATA* auxSamples, AXFXBus* busIn, AXFXBus* busOut, TRun run)
	{
		AXFXHostBlock block, in, out;
		block.Load(auxSamples->channelSamples);
		if (busIn)
			in.Load(busIn->channel);
		if (busOut)
			out.Load(busOut->channel);
		run(block, busIn ? &in : nullptr, busOut ? &out : nullptr);
		block.Store(auxSamples->channelSamples);
		if (busOut)
			out.Store(busOut->channel);
	}

	template<typename TData>
	uint32 AXFXReverbMemSize(TData* data)
	{
		return TData::Effect::MemSize(data->preDelayMax, snd_core::AXGetInputSamplesPerSec());
	}

	template<typename TData>
	uint32 AXFXReverbSetup(TData* data)
	{
		auto& effect = data->room.template Get<typename TData::Effect>();
		effect.Stop();
		const axfx::ReverbParams params = data->GetParams();
		if (!TData::Effect::AreValid(params))
		{
			cemuLog_log(LogType::APIErrors, "AXFXReverb: a setting is out of range");
			return 0;
		}
		if (!data->room.Reserve(AXFXReverbMemSize(data)))
			return 0;
		effect.Init(params, snd_core::AXGetInputSamplesPerSec());
		return 1;
	}

	template<typename TData>
	uint32 AXFXReverbInit(TData* data)
	{
		data->room.lines = nullptr; // a structure from the stack holds anything
		data->room.linesSize = 0;
		return AXFXReverbSetup(data);
	}

	template<typename TData>
	void AXFXReverbShutdown(TData* data)
	{
		data->room.template Get<typename TData::Effect>().Stop();
		data->room.Release();
	}

	template<typename TData>
	void AXFXReverbProcess(AUXCBSAMPLEDATA* auxSamples, TData* data)
	{
		AXFXProcess(auxSamples, data->busIn.GetPtr(), data->busOut.GetPtr(), [&](axfx::Block& block, axfx::Block* in, axfx::Block* out) {
			data->room.template Get<typename TData::Effect>().Process((float*)data->room.lines.GetPtr(), block, in, out);
		});
	}

	uint32 AXFXReverbHiExpGetMemSize(AXFXReverbHiExpData* data) { return AXFXReverbMemSize(data); }
	uint32 AXFXReverbHiExpInit(AXFXReverbHiExpData* data) { return AXFXReverbInit(data); }
	uint32 AXFXReverbHiExpSettings(AXFXReverbHiExpData* data) { return AXFXReverbSetup(data); }
	uint32 AXFXReverbHiExpSettingsUpdate(AXFXReverbHiExpData* data) { return AXFXReverbSetup(data); }
	void AXFXReverbHiExpShutdown(AXFXReverbHiExpData* data) { AXFXReverbShutdown(data); }
	void AXFXReverbHiExpCallback(AUXCBSAMPLEDATA* auxSamples, AXFXReverbHiExpData* data) { AXFXReverbProcess(auxSamples, data); }

	uint32 AXFXReverbHiGetMemSize(AXFXReverbHiData* data)
	{
		return AXFXReverbHiExpData::Effect::MemSize(data->simplePreDelay, snd_core::AXGetInputSamplesPerSec());
	}
	uint32 AXFXReverbHiInit(AXFXReverbHiData* data)
	{
		data->ApplySimple();
		return AXFXReverbHiExpInit(data);
	}
	uint32 AXFXReverbHiSettings(AXFXReverbHiData* data)
	{
		data->ApplySimple();
		return AXFXReverbHiExpSettings(data);
	}
	void AXFXReverbHiShutdown(AXFXReverbHiData* data) { AXFXReverbShutdown<AXFXReverbHiExpData>(data); }
	void AXFXReverbHiCallback(AUXCBSAMPLEDATA* auxSamples, AXFXReverbHiData* data) { AXFXReverbProcess<AXFXReverbHiExpData>(auxSamples, data); }

	uint32 AXFXReverbStdExpGetMemSize(AXFXReverbStdExpData* data) { return AXFXReverbMemSize(data); }
	uint32 AXFXReverbStdExpInit(AXFXReverbStdExpData* data) { return AXFXReverbInit(data); }
	uint32 AXFXReverbStdExpSettings(AXFXReverbStdExpData* data) { return AXFXReverbSetup(data); }
	uint32 AXFXReverbStdExpSettingsUpdate(AXFXReverbStdExpData* data) { return AXFXReverbSetup(data); }
	void AXFXReverbStdExpShutdown(AXFXReverbStdExpData* data) { AXFXReverbShutdown(data); }
	void AXFXReverbStdExpCallback(AUXCBSAMPLEDATA* auxSamples, AXFXReverbStdExpData* data) { AXFXReverbProcess(auxSamples, data); }

	uint32 AXFXReverbStdGetMemSize(AXFXReverbStdData* data)
	{
		return AXFXReverbStdExpData::Effect::MemSize(data->simplePreDelay, snd_core::AXGetInputSamplesPerSec());
	}
	uint32 AXFXReverbStdInit(AXFXReverbStdData* data)
	{
		data->ApplySimple();
		return AXFXReverbStdExpInit(data);
	}
	uint32 AXFXReverbStdSettings(AXFXReverbStdData* data)
	{
		data->ApplySimple();
		return AXFXReverbStdExpSettings(data);
	}
	void AXFXReverbStdShutdown(AXFXReverbStdData* data) { AXFXReverbShutdown<AXFXReverbStdExpData>(data); }
	void AXFXReverbStdCallback(AUXCBSAMPLEDATA* auxSamples, AXFXReverbStdData* data) { AXFXReverbProcess<AXFXReverbStdExpData>(auxSamples, data); }

	uint32 AXFXDelayExpSamples(float milliseconds)
	{
		return (uint32)(milliseconds * (float)(snd_core::AXGetInputSamplesPerSec() / 1000));
	}

	uint32 AXFXDelayExpGetMemSize(AXFXDelayExpData* data)
	{
		return AXFXDelayExpSamples(data->delayMax) * sizeof(sint32) * axfx::CHANNELS;
	}
	uint32 AXFXDelayExpSettings(AXFXDelayExpData* data)
	{
		auto& effect = data->room.Get<axfx::Delay>();
		effect.Stop();
		const float feedback = data->feedback, lowPass = data->lowPass, outGain = data->outGain, sendGain = data->sendGain;
		if (!((float)data->delayMax > 0.0f) || !((float)data->delay >= 0.0f) || !((float)data->delay <= (float)data->delayMax) || !(feedback >= 0.0f && feedback < 1.0f) ||
			!(lowPass >= 0.0f && lowPass <= 1.0f) || !(outGain >= 0.0f && outGain <= 1.0f) || !(sendGain >= 0.0f && sendGain <= 1.0f))
		{
			cemuLog_log(LogType::APIErrors, "AXFXDelayExp: a setting is out of range");
			return 0;
		}
		const uint32 size = AXFXDelayExpGetMemSize(data);
		if (size == 0 || !data->room.Reserve(size))
			return 0;
		const uint32 length = std::max<uint32>(AXFXDelayExpSamples(data->delay), 1);
		const sint32 f = (sint32)(feedback * 128.0f), g = (sint32)(outGain * 128.0f);
		effect.Init({length, length, length}, {f, f, f}, {g, g, g}, (sint32)(std::min(1.0f - lowPass, 0.95f) * 128.0f), (sint32)(sendGain * 128.0f));
		return 1;
	}
	uint32 AXFXDelayExpSettingsUpdate(AXFXDelayExpData* data) { return AXFXDelayExpSettings(data); }
	uint32 AXFXDelayExpInit(AXFXDelayExpData* data)
	{
		data->room.lines = nullptr;
		data->room.linesSize = 0;
		return AXFXDelayExpSettings(data);
	}
	void AXFXDelayExpShutdown(AXFXDelayExpData* data)
	{
		data->room.Get<axfx::Delay>().Stop();
		data->room.Release();
	}
	void AXFXDelayExpCallback(AUXCBSAMPLEDATA* auxSamples, AXFXDelayExpData* data)
	{
		AXFXProcess(auxSamples, data->busIn.GetPtr(), data->busOut.GetPtr(), [&](axfx::Block& block, axfx::Block* in, axfx::Block* out) {
			data->room.Get<axfx::Delay>().Process((sint32*)data->room.lines.GetPtr(), AXFXDelayExpSamples(data->delayMax), block, in, out);
		});
	}

	uint32 AXFXDelayGetMemSize(AXFXDelayData* data)
	{
		const uint32 perMillisecond = snd_core::AXGetInputSamplesPerSec() / 1000;
		return ((uint32)data->delay[0] + (uint32)data->delay[1] + (uint32)data->delay[2]) * perMillisecond * sizeof(sint32);
	}
	uint32 AXFXDelaySettings(AXFXDelayData* data)
	{
		auto& effect = data->room.Get<axfx::Delay>();
		effect.Stop();
		const uint32 perMillisecond = snd_core::AXGetInputSamplesPerSec() / 1000;
		uint32 length[axfx::CHANNELS];
		sint32 feedback[axfx::CHANNELS], outGain[axfx::CHANNELS];
		for (sint32 c = 0; c < axfx::CHANNELS; c++)
		{
			if (data->delay[c] == 0 || data->feedback[c] >= 100 || data->outGain[c] > 100)
			{
				cemuLog_log(LogType::APIErrors, "AXFXDelay: a setting is out of range");
				return 0;
			}
			length[c] = data->delay[c] * perMillisecond;
			feedback[c] = data->feedback[c] * 128 / 100;
			outGain[c] = data->outGain[c] * 128 / 100;
		}
		if (!data->room.Reserve(AXFXDelayGetMemSize(data)))
			return 0;
		effect.Init(length, feedback, outGain, 0, 0);
		return 1;
	}
	uint32 AXFXDelayInit(AXFXDelayData* data)
	{
		data->room.lines = nullptr;
		data->room.linesSize = 0;
		return AXFXDelaySettings(data);
	}
	void AXFXDelayShutdown(AXFXDelayData* data)
	{
		data->room.Get<axfx::Delay>().Stop();
		data->room.Release();
	}
	void AXFXDelayCallback(AUXCBSAMPLEDATA* auxSamples, AXFXDelayData* data)
	{
		AXFXProcess(auxSamples, nullptr, nullptr, [&](axfx::Block& block, axfx::Block* in, axfx::Block* out) {
			data->room.Get<axfx::Delay>().Process((sint32*)data->room.lines.GetPtr(), 0, block, in, out);
		});
	}

	template<bool SNDUSER2>
	void RegisterEffects()
	{
#define AXFX_EXPORT(name) cafeExportRegisterFunc(name, SNDUSER2 ? "snduser2" : "snd_user", #name, LogType::SoundAPI)
#define AXFX_EXPORT_EFFECT(name) \
	AXFX_EXPORT(name##GetMemSize); \
	AXFX_EXPORT(name##Init); \
	AXFX_EXPORT(name##Settings); \
	AXFX_EXPORT(name##Shutdown); \
	AXFX_EXPORT(name##Callback)
		AXFX_EXPORT_EFFECT(AXFXDelay);
		AXFX_EXPORT_EFFECT(AXFXDelayExp);
		AXFX_EXPORT_EFFECT(AXFXReverbHi);
		AXFX_EXPORT_EFFECT(AXFXReverbHiExp);
		AXFX_EXPORT_EFFECT(AXFXReverbStd);
		AXFX_EXPORT_EFFECT(AXFXReverbStdExp);
		AXFX_EXPORT(AXFXDelayExpSettingsUpdate);
		AXFX_EXPORT(AXFXReverbHiExpSettingsUpdate);
		AXFX_EXPORT(AXFXReverbStdExpSettingsUpdate);
#undef AXFX_EXPORT_EFFECT
#undef AXFX_EXPORT
	}

#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
	// PS5: the library's other mixer and sound table functions
	template<bool SNDUSER2>
	void RegisterMixer()
	{
		s_isSndUser2 = SNDUSER2;
#define MIX_EXPORT_AS(func, name) cafeExportRegisterFunc(func, SNDUSER2 ? "snduser2" : "snd_user", name, LogType::SoundAPI)
#define MIX_EXPORT(name) MIX_EXPORT_AS(name, #name)
#define MIX_EXPORT_AUX(letter, bus) \
	MIX_EXPORT_AS(MIXSetAux<bus>, "MIXSetAux" letter); \
	MIX_EXPORT_AS(MIXGetAux<bus>, "MIXGetAux" letter); \
	MIX_EXPORT_AS(MIXAdjustAux<bus>, "MIXAdjustAux" letter); \
	MIX_EXPORT_AS((MIXAuxFader<bus, false>), "MIXAux" letter "PostFader"); \
	MIX_EXPORT_AS((MIXAuxFader<bus, true>), "MIXAux" letter "PreFader"); \
	MIX_EXPORT_AS(MIXAuxIsPostFader<bus>, "MIXAux" letter "IsPostFader")
		MIX_EXPORT_AUX("A", 0);
		MIX_EXPORT_AUX("B", 1);
		MIX_EXPORT_AUX("C", 2);
#undef MIX_EXPORT_AUX
		MIX_EXPORT(MIXGetInput);
		MIX_EXPORT(MIXAdjustInput);
		MIX_EXPORT(MIXMute);
		MIX_EXPORT(MIXUnMute);
		MIX_EXPORT(MIXIsMute);
		MIX_EXPORT(MIXSetFader);
		MIX_EXPORT(MIXGetFader);
		MIX_EXPORT(MIXAdjustFader);
		MIX_EXPORT(MIXSetPan);
		MIX_EXPORT(MIXGetPan);
		MIX_EXPORT(MIXAdjustPan);
		MIX_EXPORT(MIXSetSPan);
		MIX_EXPORT(MIXGetSPan);
		MIX_EXPORT(MIXAdjustSPan);

		MIX_EXPORT(MIXDRCSetAux);
		MIX_EXPORT(MIXDRCGetAux);
		MIX_EXPORT(MIXDRCAdjustAux);
		MIX_EXPORT(MIXDRCSetFader);
		MIX_EXPORT(MIXDRCGetFader);
		MIX_EXPORT(MIXDRCAdjustFader);
		MIX_EXPORT(MIXDRCSetPan);
		MIX_EXPORT(MIXDRCGetPan);
		MIX_EXPORT(MIXDRCAdjustPan);
		MIX_EXPORT(MIXDRCAuxPostFader);
		MIX_EXPORT(MIXDRCAuxPreFader);
		MIX_EXPORT(MIXDRCAuxIsPostFader);
		if constexpr (SNDUSER2)
		{
			MIX_EXPORT(MIXDRCSetSPan);
			MIX_EXPORT(MIXDRCGetSPan);
			MIX_EXPORT(MIXDRCAdjustSPan);
			MIX_EXPORT(MIXDRCInitVoice);
		}

		MIX_EXPORT(MIXRmtSetFader);
		MIX_EXPORT(MIXRmtGetFader);
		MIX_EXPORT(MIXRmtAdjustFader);
		MIX_EXPORT(MIXRmtSetAux);
		MIX_EXPORT(MIXRmtGetAux);
		MIX_EXPORT(MIXRmtAdjustAux);
		MIX_EXPORT(MIXRmtAuxPostFader);
		MIX_EXPORT(MIXRmtAuxPreFader);
		MIX_EXPORT(MIXRmtAuxIsPostFader);
		MIX_EXPORT(MIXRmtSetVolumes);

		MIX_EXPORT(MIXGetDeviceSoundMode);
		MIX_EXPORT(MIXGetDeviceFader);
		MIX_EXPORT(MIXAdjustDeviceFader);
		MIX_EXPORT(MIXGetDevicePan);
		MIX_EXPORT(MIXAdjustDevicePan);
		MIX_EXPORT(MIXGetDeviceSPan);
		MIX_EXPORT(MIXAdjustDeviceSPan);
		MIX_EXPORT(MIXGetDeviceLFE);
		MIX_EXPORT(MIXAdjustDeviceLFE);
		MIX_EXPORT(MIXGetDeviceAux);
		MIX_EXPORT(MIXAdjustDeviceAux);
		MIX_EXPORT_AS(MIXDeviceAuxFader<false>, "MIXDeviceAuxPostFader");
		MIX_EXPORT_AS(MIXDeviceAuxFader<true>, "MIXDeviceAuxPreFader");
		MIX_EXPORT(MIXDeviceAuxIsPostFader);

		MIX_EXPORT(MIXResetControls);
		MIX_EXPORT(MIXResetDeviceControl);
		MIX_EXPORT(MIXResetAllDeviceControls);
		MIX_EXPORT(MIXInitSpecifyMem);
		MIX_EXPORT(MIXQuit);

		MIX_EXPORT(SPInitSoundTable);
		MIX_EXPORT(SPGetSoundEntry);
		MIX_EXPORT(SPPrepareSound);
		MIX_EXPORT(SPPrepareEnd);
#undef MIX_EXPORT
#undef MIX_EXPORT_AS
	}
#endif

	void ResetToDefaultState()
	{
#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
		s_soundTables = {};
#endif
		g_snd_user_data.initialized = false;
		g_snd_user_data.max_voices = 0;
		g_snd_user_data.device_info = {};
		for (auto& channel : g_snd_user_data.mix_channel)
			channel = {};
		s_fxAlloc = nullptr;
		s_fxFree = nullptr;
	}

	class : public COSModule
	{
		public:
		std::string_view GetName() override
		{
			return "snd_user";
		}

		void RPLMapped() override
		{
			ResetToDefaultState();
			/* snd_user */
			cafeExportRegister("snd_user", MIXInit, LogType::SoundAPI);
			cafeExportRegister("snd_user", MIXSetSoundMode, LogType::SoundAPI);
			cafeExportRegister("snd_user", MIXGetSoundMode, LogType::SoundAPI);
			cafeExportRegister("snd_user", MIXInitChannel, LogType::SoundAPI);
			cafeExportRegister("snd_user", MIXReleaseChannel, LogType::SoundAPI);
			cafeExportRegister("snd_user", MIXAssignChannel, LogType::SoundAPI);
			cafeExportRegister("snd_user", MIXDRCInitChannel, LogType::SoundAPI);
			cafeExportRegister("snd_user", MIXSetInput, LogType::SoundAPI);
			cafeExportRegister("snd_user", MIXUpdateSettings, LogType::SoundAPI);
			cafeExportRegister("snd_user", MIXSetDeviceSoundMode, LogType::SoundAPI);
			cafeExportRegister("snd_user", MIXSetDeviceFader, LogType::SoundAPI);
			cafeExportRegister("snd_user", MIXSetDevicePan, LogType::SoundAPI);
			cafeExportRegister("snd_user", MIXSetDeviceSPan, LogType::SoundAPI);
			cafeExportRegister("snd_user", MIXSetDeviceLFE, LogType::SoundAPI);
			cafeExportRegister("snd_user", MIXSetDeviceAux, LogType::SoundAPI);
			cafeExportRegister("snd_user", MIXInitDeviceControl, LogType::SoundAPI);
			cafeExportRegister("snd_user", MIXInitInputControl, LogType::SoundAPI);

			cafeExportRegister("snd_user", SPInitSoundTable, LogType::SoundAPI);
			cafeExportRegister("snd_user", SPGetSoundEntry, LogType::SoundAPI);
			//cafeExportRegister("snd_user", SPPrepareSound);
			cafeExportRegister("snd_user", AXFXSetHooks, LogType::SoundAPI);
			cafeExportRegister("snd_user", AXFXGetHooks, LogType::SoundAPI);
			RegisterEffects<false>();


#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
			RegisterMixer<false>();
			PS5SoundArticulation_Map();
#endif
		};

#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
		void RPLUnmapped() override
		{
			PS5SoundArticulation_Unmap();
		}
#endif

	}s_COSsnduser1Module;

	class : public COSModule
	{
		public:
		std::string_view GetName() override
		{
			return "snduser2";
		}

		void RPLMapped() override
		{
			ResetToDefaultState();
			/* snduser2 */
			cafeExportRegister("snduser2", MIXInit, LogType::SoundAPI);
			cafeExportRegister("snduser2", MIXSetSoundMode, LogType::SoundAPI);
			cafeExportRegister("snduser2", MIXGetSoundMode, LogType::SoundAPI);
			cafeExportRegister("snduser2", MIXInitChannel, LogType::SoundAPI);
			cafeExportRegister("snduser2", MIXReleaseChannel, LogType::SoundAPI);
			cafeExportRegister("snduser2", MIXAssignChannel, LogType::SoundAPI);
			cafeExportRegister("snduser2", MIXDRCInitChannel, LogType::SoundAPI);
			cafeExportRegister("snduser2", MIXSetInput, LogType::SoundAPI);
			cafeExportRegister("snduser2", MIXUpdateSettings, LogType::SoundAPI);
			cafeExportRegister("snduser2", MIXSetDeviceSoundMode, LogType::SoundAPI);
			cafeExportRegister("snduser2", MIXSetDeviceFader, LogType::SoundAPI);
			cafeExportRegister("snduser2", MIXSetDevicePan, LogType::SoundAPI);
			cafeExportRegister("snduser2", MIXSetDeviceSPan, LogType::SoundAPI);
			cafeExportRegister("snduser2", MIXSetDeviceLFE, LogType::SoundAPI);
			cafeExportRegister("snduser2", MIXSetDeviceAux, LogType::SoundAPI);
			cafeExportRegister("snduser2", MIXInitDeviceControl, LogType::SoundAPI);
			cafeExportRegister("snduser2", MIXInitInputControl, LogType::SoundAPI);

			cafeExportRegister("snduser2", AXFXSetHooks, LogType::Placeholder);
			cafeExportRegister("snduser2", AXFXGetHooks, LogType::Placeholder);
			RegisterEffects<true>();


#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
			RegisterMixer<true>();
			PS5SoundArticulation_Map();
#endif
		};

#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
		void RPLUnmapped() override
		{
			PS5SoundArticulation_Unmap();
		}
#endif

	}s_COSsnduser2Module;

	COSModule* GetModuleSndUser1()
	{
		return &s_COSsnduser1Module;
	}

	COSModule* GetModuleSndUser2()
	{
		return &s_COSsnduser2Module;
	}
}

#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
void PS5MidiSynth_State(PS5StateStream& s);
void PS5SoundArticulation_State(PS5StateStream& s);
void PS5SoundEffectsMore_State(PS5StateStream& s);

// PS5: save states (ps5/docs/research/08-save-states.md): what of the sound effects library is no guest memory
void snd_user::PS5State(PS5StateStream& s)
{
	s.Pod(g_snd_user_data.initialized);
	s.Pod(g_snd_user_data.device_info);
	s.Pod(g_snd_user_data.max_voices);
	s.Pod(g_snd_user_data.mix_channel);
	s.Pod(s_isSndUser2);
	for (SoundTableEntry& entry : s_soundTables)
	{
		s.Pointer(entry.table);
		s.Pointer(entry.samples);
	}
	s.Pod(s_fxAlloc);
	s.Pod(s_fxFree);
	PS5MidiSynth_State(s);
	PS5SoundArticulation_State(s);
	PS5SoundEffectsMore_State(s);
}
#endif
