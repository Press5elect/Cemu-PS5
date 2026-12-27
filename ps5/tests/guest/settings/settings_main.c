// Cemu-PS5 settings test - a Wii U program in which every setting of a game can be seen, heard or counted.
// SPDX-FileCopyrightText: 2026 Press5elect
// SPDX-License-Identifier: GPL-3.0-or-later
//
// ps5/tests/guest/run-settings-live.py runs it as an installed title and changes one setting in the middle of the
// run. The picture stands still, so any difference is the setting's:
//   - the 2d scene's checkered texture (the upscale filter, the screen layout, the overlay);
//   - a square drawn with a pixel shader made at the start, and one with a pixel shader made anew every 15 frames:
//     red is 0 x infinity + 0.5, half red where a shader multiplies as the Wii U does (0) and none where it follows
//     IEEE (not a number). A new shader every 15 frames is also a new pipeline to compile;
//   - a green field on the GamePad's screen.
// The sound is a 1 kHz square wave: the left side at full, the right at half, the centre at full, and the GamePad's
// speakers. Two threads of one priority take turns on core 2, so what one does between two turns is the thread quantum
// and how fast they count is the CPU mode. Every half second one line says those, what settings_patch_target returns
// (a community patch changes it) and whether settingslib.rpl was found at the start (it lies in cafeLibs).
// "synced" says whether the pixels the program had copied to its memory were there when GX2DrawDone came back.
// This program is a test tool: it is never part of a release.

#pragma GCC diagnostic ignored "-Wunused-function"
#define main gfx_main
#include "../gfx/gfx_main.c"
#undef main

#include <mic/mic.h>
#include <coreinit/dynload.h>
#include <coreinit/thread.h>
#include <coreinit/time.h>
#include <sndcore2/core.h>
#include <sndcore2/voice.h>

__attribute__((noipa, used)) uint32_t settings_patch_target(void)
{
	return 1;
}

// ---------------------------------------------------------------- the two threads

static volatile uint32_t s_last, s_turns;
static volatile uint32_t s_count[2];
static OSThread s_threads[2] __attribute__((aligned(16)));

static int spin(int id, void* argv)
{
	for (;;)
	{
		if (s_last != (uint32_t)id)
		{
			s_last = (uint32_t)id;
			s_turns++;
		}
		s_count[id]++;
	}
	return 0;
}

static void start_threads(void)
{
	for (int i = 0; i < 2; ++i)
	{
		uint8_t* stack = (uint8_t*)memalign(16, 0x4000);
		OSCreateThread(&s_threads[i], spin, i, NULL, stack + 0x4000, 0x4000, 20, OS_THREAD_ATTRIB_AFFINITY_CPU2);
		OSResumeThread(&s_threads[i]);
	}
}

// ---------------------------------------------------------------- the sound

static float* s_quads;

static void make_quads(void)
{
	s_quads = (float*)galloc(GX2_VERTEX_BUFFER_ALIGNMENT, 12 * 4 * sizeof(float));
	memcpy(s_quads, s_quad, 6 * 4 * sizeof(float));
	memcpy(s_quads + 24, s_quad, 6 * 4 * sizeof(float));
	to_gpu(s_quads, 12 * 4 * sizeof(float), GX2_INVALIDATE_MODE_CPU_ATTRIBUTE_BUFFER);
}

static void start_sound(void)
{
	AXInitParams params;
	memset(&params, 0, sizeof(params));
	params.renderer = AX_INIT_RENDERER_48KHZ;
	AXInitWithParams(&params);
	enum { SAMPLES = 4800 };
	int16_t* wave = (int16_t*)memalign(64, SAMPLES * 2);
	for (int i = 0; i < SAMPLES; ++i)
		wave[i] = i % 48 < 24 ? 8000 : -8000;
	DCFlushRange(wave, SAMPLES * 2);
	AXVoice* voice = AXAcquireVoice(31, NULL, NULL);
	AXVoiceBegin(voice);
	AXSetVoiceType(voice, 0);
	AXVoiceVeData ve = {0x8000, 0};
	AXSetVoiceVe(voice, &ve);
	AXVoiceDeviceMixData tv[6], pad[4];
	memset(tv, 0, sizeof(tv));
	memset(pad, 0, sizeof(pad));
	tv[0].bus[0].volume = 0x8000;
	tv[1].bus[0].volume = 0x4000;
	tv[4].bus[0].volume = 0x8000;
	pad[0].bus[0].volume = 0x8000;
	pad[1].bus[0].volume = 0x8000;
	AXSetVoiceDeviceMix(voice, AX_DEVICE_TYPE_TV, 0, tv);
	AXSetVoiceDeviceMix(voice, AX_DEVICE_TYPE_DRC, 0, pad);
	AXSetVoiceSrcType(voice, AX_VOICE_SRC_TYPE_NONE);
	AXSetVoiceSrcRatio(voice, 1.f);
	AXVoiceOffsets o = {AX_VOICE_FORMAT_LPCM16, AX_VOICE_LOOP_ENABLED, 0, SAMPLES - 1, 0, wave};
	AXSetVoiceOffsets(voice, &o);
	AXSetVoiceState(voice, AX_VOICE_STATE_PLAYING);
	AXVoiceEnd(voice);
}

// ---------------------------------------------------------------- the pixel shader

// Pixel: R1 = tint (its z is 0). R2.x = 1 / z; R3.x = z * R2.x; colour = (R3.x + 0.5, green, 0, 1).
static void make_zero_program(Program* pr, const Program* sprites, float green)
{
	*pr = *sprites;
	LaProgram p = {program_words(16), 0};
	la_cf_alu(&p, 0, 2, 7);
	la_cf_export(&p, 1, 1, 1, LA_EXP_PIXEL, 0, 4);
	uint32_t s = 2;
	la_op2(&p, s++, LA_OP2_RECIP_IEEE, 2, LA_X, 1, la_src(LA_GPR(1), LA_Z), la_src(LA_ZERO, LA_X), 1);
	la_op2(&p, s++, LA_OP2_MUL, 3, LA_X, 1, la_src(LA_GPR(1), LA_Z), la_src(LA_GPR(2), LA_X), 1);
	la_op2(&p, s++, LA_OP2_ADD, 4, LA_X, 1, la_src(LA_GPR(3), LA_X), la_src(LA_HALF, LA_X), 0);
	la_op2(&p, s++, LA_OP2_MOV, 4, LA_Y, 1, la_src(LA_LITERAL, LA_X), la_src(LA_ZERO, LA_X), 0);
	la_op2(&p, s++, LA_OP2_MOV, 4, LA_Z, 1, la_src(LA_ZERO, LA_X), la_src(LA_ZERO, LA_X), 0);
	la_op2(&p, s++, LA_OP2_MOV, 4, LA_W, 1, la_src(LA_ONE, LA_X), la_src(LA_ZERO, LA_X), 1);
	la_literal(&p, s++, green, 0.f);
	finish_ps(&pr->ps, &p, 5, 2);
}

// Twelve points (the quad twice): a draw of six or fewer waits for its pipeline whatever the setting says.
static void square(const Program* pr, float x)
{
	static const float tint[4] = {1.f, 1.f, 0.f, 1.f};
	use_program(pr);
	GX2SetAttribBuffer(0, 12 * 4 * sizeof(float), 4 * sizeof(float), s_quads);
	float c[12] = {x / (TV_W / 2.f) - 1.f, 1.f - 100.f / (TV_H / 2.f), 160.f / (TV_W / 2.f), -160.f / (TV_H / 2.f)}; // as sprite()
	memcpy(c + 4, tint, sizeof(tint));
	memcpy(c + 8, kWhiteTexel, sizeof(kWhiteTexel));
	uniforms(0, c, 3);
	GX2DrawEx(GX2_PRIMITIVE_MODE_TRIANGLES, 12, 0, 1);
}

static void target(GX2ColorBuffer* colour, uint32_t w, uint32_t h)
{
	memset(colour, 0, sizeof(*colour));
	colour->surface.dim = GX2_SURFACE_DIM_TEXTURE_2D;
	colour->surface.width = w;
	colour->surface.height = h;
	colour->surface.depth = 1;
	colour->surface.mipLevels = 1;
	colour->surface.format = GX2_SURFACE_FORMAT_UNORM_R8_G8_B8_A8;
	colour->surface.aa = GX2_AA_MODE1X;
	colour->surface.use = GX2_SURFACE_USE_TEXTURE_COLOR_BUFFER_TV;
	colour->surface.tileMode = GX2_TILE_MODE_DEFAULT;
	colour->viewNumSlices = 1;
	GX2CalcSurfaceSizeAndAlignment(&colour->surface);
	GX2InitColorBufferRegs(colour);
	colour->surface.image = galloc(colour->surface.alignment, colour->surface.imageSize);
}

static void begin(GX2ContextState* context, GX2ColorBuffer* colour, uint32_t w, uint32_t h, float r, float g, float b)
{
	GX2ClearColor(colour, r, g, b, 1.f);
	GX2SetContextState(context);
	GX2SetColorBuffer(colour, GX2_RENDER_TARGET_0);
	GX2SetViewport(0.f, 0.f, (float)w, (float)h, 0.f, 1.f);
	GX2SetScissor(0, 0, w, h);
	GX2SetShaderModeEx(GX2_SHADER_MODE_UNIFORM_REGISTER, 48, 64, 0, 0, 200, 192);
	GX2SetPixelTexture(&s_texture, 0);
	GX2SetPixelSampler(&s_sampler, 0);
	GX2SetDepthOnlyControl(FALSE, FALSE, GX2_COMPARE_FUNC_ALWAYS);
	GX2SetCullOnlyControl(GX2_FRONT_FACE_CCW, FALSE, FALSE);
	blend(FALSE);
}

// An 8x8 surface cleared to a new colour and copied to memory Cemu reads back to the CPU: 1 when GX2DrawDone waited for it
static uint32_t drawdone_synced(GX2ContextState* context)
{
	static GX2ColorBuffer source;
	static GX2Surface copy;
	static uint32_t shade;
	if (!copy.image)
	{
		target(&source, 8, 8);
		copy = source.surface;
		copy.use = GX2_SURFACE_USE_TEXTURE;
		copy.tileMode = GX2_TILE_MODE_TILED_1D_THIN1;
		GX2CalcSurfaceSizeAndAlignment(&copy);
		copy.image = galloc(copy.alignment, copy.imageSize);
		to_gpu(copy.image, copy.imageSize, GX2_INVALIDATE_MODE_CPU_TEXTURE);
	}
	shade = shade % 5 + 1;
	GX2ClearColor(&source, 0.2f * (float)shade, 0.f, 0.f, 1.f);
	GX2SetContextState(context);
	GX2CopySurface(&source.surface, 0, 0, &copy, 0, 0);
	GX2DrawDone();
	DCInvalidateRange(copy.image, copy.imageSize);
	return *(const volatile uint8_t*)copy.image == 51 * shade;
}

// The GamePad's microphone, open all the time: the loudest sample since the last call
#define MIC_SAMPLES 0x4000
static int16_t s_micRing[MIC_SAMPLES] __attribute__((aligned(0x40)));
static MICHandle s_mic = -1;

static void start_microphone(void)
{
	static MICWorkMemory memory = {MIC_SAMPLES, s_micRing};
	MICError error = MIC_ERROR_OK;
	s_mic = MICInit(MIC_INSTANCE_0, 0, &memory, &error);
	if (s_mic >= 0 && MICOpen(s_mic) != MIC_ERROR_OK)
		s_mic = -1;
}

static int microphone_loudest(void)
{
	MICStatus status;
	if (s_mic < 0 || MICGetStatus(s_mic, &status) != MIC_ERROR_OK)
		return -1;
	int loudest = 0;
	for (int i = 0; i < status.availableData; ++i)
	{
		const int v = s_micRing[(status.bufferPos + i) % MIC_SAMPLES];
		loudest = v > loudest ? v : loudest;
	}
	MICSetDataConsumed(s_mic, status.availableData);
	return loudest;
}

int main(int argc, char** argv)
{
	OSReport("settings: begin\n");
	GX2Init(NULL);
	GX2ContextState* context = (GX2ContextState*)galloc(GX2_CONTEXT_STATE_ALIGNMENT, sizeof(GX2ContextState));
	GX2SetupContextStateEx(context, TRUE);
	GX2SetContextState(context);
	uint32_t size = 0, unused = 0;
	GX2CalcTVSize(GX2_TV_RENDER_MODE_WIDE_720P, GX2_SURFACE_FORMAT_UNORM_R8_G8_B8_A8, GX2_BUFFERING_MODE_DOUBLE, &size, &unused);
	GX2SetTVBuffer(galloc(GX2_SCAN_BUFFER_ALIGNMENT, size), size, GX2_TV_RENDER_MODE_WIDE_720P, GX2_SURFACE_FORMAT_UNORM_R8_G8_B8_A8, GX2_BUFFERING_MODE_DOUBLE);
	GX2CalcDRCSize(GX2_DRC_RENDER_MODE_SINGLE, GX2_SURFACE_FORMAT_UNORM_R8_G8_B8_A8, GX2_BUFFERING_MODE_DOUBLE, &size, &unused);
	GX2SetDRCBuffer(galloc(GX2_SCAN_BUFFER_ALIGNMENT, size), size, GX2_DRC_RENDER_MODE_SINGLE, GX2_SURFACE_FORMAT_UNORM_R8_G8_B8_A8, GX2_BUFFERING_MODE_DOUBLE);
	GX2SetSwapInterval(1);
	GX2ColorBuffer tv, drc;
	target(&tv, TV_W, TV_H);
	target(&drc, DRC_W, DRC_H);
	Program sprites, early, fresh;
	make_sprite_program(&sprites);
	make_zero_program(&early, &sprites, 0.25f);
	fresh = early;
	make_quad();
	make_quads();
	make_texture();
	start_sound();
	start_threads();
	start_microphone();
	OSDynLoad_Module library = NULL; // once, at the start, as games load theirs
	const int found = OSDynLoad_Acquire("settingslib.rpl", &library) == OS_DYNLOAD_OK && library;

	OSTime told = OSGetTime();
	uint32_t turns = s_turns, count = s_count[0] + s_count[1], shaders = 0;
	for (uint32_t frame = 0;; ++frame)
	{
		if (frame % 15 == 0)
			make_zero_program(&fresh, &sprites, 0.5f + 0.0001f * (float)++shaders); // the same colour, another shader
		begin(context, &tv, TV_W, TV_H, 0.08f, 0.10f, 0.16f);
		static const float white[4] = {1.f, 1.f, 1.f, 1.f}, panel[4] = {1.f, 1.f, 0.f, 0.f};
		use_program(&sprites);
		GX2SetAttribBuffer(0, 6 * 4 * sizeof(float), 4 * sizeof(float), s_quad);
		sprite(100.f, 100.f, 500.f, 500.f, white, panel);
		square(&early, 700.f);
		square(&fresh, 900.f);
		GX2CopyColorBufferToScanBuffer(&tv, GX2_SCAN_TARGET_TV);
		s_viewW = DRC_W;
		s_viewH = DRC_H;
		begin(context, &drc, DRC_W, DRC_H, 0.04f, 0.60f, 0.16f);
		use_program(&sprites);
		GX2SetAttribBuffer(0, 6 * 4 * sizeof(float), 4 * sizeof(float), s_quad);
		sprite(40.f, 40.f, 100.f, 100.f, white, panel);
		s_viewW = TV_W;
		s_viewH = TV_H;
		GX2CopyColorBufferToScanBuffer(&drc, GX2_SCAN_TARGET_DRC);
		GX2SwapScanBuffers();
		GX2Flush();
		GX2WaitForVsync();

		const OSTime now = OSGetTime();
		if (now - told >= (OSTime)OSMillisecondsToTicks(500))
		{
			const uint32_t t = s_turns, c = s_count[0] + s_count[1];
			OSReport("settings: turn %u rate %u patch %u library %d synced %u heard %d\n", (unsigned)(t != turns ? (c - count) / (t - turns) : 0),
					 (unsigned)((uint64_t)(c - count) * 1000 / OSTicksToMilliseconds(now - told)), (unsigned)settings_patch_target(), found, (unsigned)drawdone_synced(context), microphone_loudest());
			turns = t;
			count = c;
			told = now;
		}
	}
	return 0;
}
