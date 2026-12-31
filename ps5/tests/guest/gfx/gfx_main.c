// Cemu-PS5 graphics test - a Wii U program that draws a known picture every frame.
// SPDX-FileCopyrightText: 2026 Press5elect
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Two scenes, chosen by the argument "scene=2d" or "scene=3d":
//   2d  a scrolling checkered panel and a ring of twelve tinted, half-transparent sprites, all from one
//       64x64 texture (point sampling, wrap), drawn with a textured vertex and pixel shader;
//   3d  two rotating cubes that cut through each other, lit by one directional light (per-vertex
//       diffuse and ambient), depth-tested, with the 2d scene's shaders drawing a small panel on top.
// Both draw the frame's number as eight bars at the bottom left (white: 1, grey: 0, lowest bit on
// the right). Everything on screen depends on the frame's number only, never on time, so the Nth
// picture the program sends to the TV is the same on every run: the PC's and the console's captures
// of it are compared with the reference pictures (ps5/tests/guest/expected/gfx-*.png).
// "frames=N" sets how many frames it draws before it returns (default 180).
// "drc=1" also draws a picture of its own for the GamePad (854x480: a green field, three coloured squares
// at the top left and the frame's bars) and sends it to the GamePad's screen (GX2_SCAN_TARGET_DRC) every
// frame; "drc=2" only every second frame (as games that draw the GamePad at 30 a second); "drc=0" (the
// default) never, as a game that leaves the GamePad's screen alone. The TV's pictures are the same with
// any of them: the host test shows the GamePad's screen on the TV (Cemu's toggle) and looks at what the
// TV is given (ps5/tests/guest/run-gfx-test.py).
// "touch=1" reads the GamePad every frame and says on one line each change of its touch screen
// ("gfx: touch 1 at 427,240 in frame 80"): what a game sees of the phone's finger (ps5/tests/phone).
// "read=N" reads /vol/content/stream.bin over and over on a thread of its own, N MiB a second in blocks of
// 256 KiB, as a game that streams its world does (a Wii U disc gives about 22 MB a second), and says every
// 5 s how much came and the longest a block took ("gfx: read ...").
// "copy=1" also copies the 64x64 texture into a TM_LINEAR_SPECIAL surface once a frame (GX2CopySurface):
// Cemu does that copy on its GPU thread while the calling core waits for it (LatteAsyncCommands), the
// path the host test's copy fault takes (ps5/tests/guest/run-gfx-test.py). The copy is not drawn: the
// pictures are the same with it.
// "readback=1" at frame 2 clears an 8x8 colour buffer to (0.2, 0.6, 1.0, 0.0), copies it into an 8x8
// TM_1D_TILED_THIN1 surface (GX2CopySurface: Cemu reads such a copy back to the CPU, its texture readback)
// and, after GX2DrawDone, counts the texels of the surface's memory that hold 33 99 ff 00: all 64 when the
// readback reached the CPU, none when it did not (the memory starts zeroed). It says so on one line
// ("gfx: readback: 64 of 64 ...") and then draws the scene as without it.
// "query=1" counts the scene's samples with an occlusion query every frame and waits for it (GX2DrawDone), as
// games do, and at the end leaves one query ended but never waited for and one never ended: what a game
// stopped in the middle leaves. The next program in the same process must not wait for them. It says how many
// frames' queries came back ("gfx: queries: 90 of 90 ..."); the pictures are the same with it.
// "answers=1" (with any scene) asks how many samples of ten squares are seen, with result slots that go to other squares
// in every picture, and reads the answers in the same picture after the GPU's timestamp (GX2WaitTimeStamp, not GX2DrawDone),
// as games do that leave out what is hidden; "answers=2" reads them at a different moment in every picture, and
// "answers=3" in the next picture, before it asks again (scene_answers below; run-gfx-test.py).
// "draws=N" makes N draws a frame, for the GPU thread's speed (scene_draws below).
// "scene=capture" is a third scene, for Capture Frame (ps5/tests/guest/run-capture-test.py, which works out
// what every value must be): scene_capture below. It has no reference picture.
// "scene=defaults" draws with a pixel shader whose only input no vertex shader export matches, which the GPU
// gives the default value its register names (scene_defaults below; run-capture-test.py checks the values).
// "scene=depth" reads its depth buffer as a texture between the draws that write it, and with "loop=1" in one that
// writes it; one draw has its vertices in another order (scene_depth below; run-gfx-test.py).
// "target=N" (with any scene) reads the colour buffer as a texture: 1 in a draw that writes it, 2 so and as another
// format, 3 as its sRGB twin and in a pass of its own (read_target below; run-gfx-test.py). 4 is 1 in the first ten
// pictures alone, and no picture but the first clears the buffer: a draw covers it. 5 is 4 without the draw that reads it.
// "volume=1" (with any scene) copies four cleared color buffers into the four slices of a 3D texture and one into a
// 1D texture (GX2CopySurface), none of them used before, and draws them (volume_* below; run-gfx-test.py).
// "passes=N" (with any scene) draws N see-through squares on one another, every second one with the depth buffer: a
// render pass each, all into the same colour buffer (scene_passes below; run-gfx-test.py).
// "left=N" (with any scene) draws into a small linear colour buffer, which Cemu reads back to the CPU, then six times into
// the scene's: 1 leaves it at that, 2 comes back to the small one after the first of the six, 3 is 1 with six draws over
// the whole screen. After GX2DrawDone the CPU counts the texels with this picture's last colour, and says at the end in
// how many pictures they all had it and how long GX2DrawDone took.
// "strips=1" (with any scene) covers a 320x192 colour buffer four times, clipped to all of it, none of it, its upper
// two thirds and its upper third, and draws it at the top left (scene_strips below; run-gfx-test.py).
// "levels=1" (with any scene) draws four textures whose levels come at different times, as in a game that streams them
// (levels_* below; run-gfx-test.py).
// "moved=1" (with any scene) draws textures in memory that had another one before, their data partly from the CPU and partly
// copied by the GPU (moved_* below; run-gfx-test.py).
// "high=1" (with any scene) has all buffers, textures and targets above 0x50000000, as a game with a community patch
// that gives it more memory; only with such a patch (gfx-pack-memory).
// "rewrite=1" (with any scene) draws sixteen squares from one uniform block, which the GPU itself changes between the
// draws: each must have its own place and colour (scene_rewrite below; run-gfx-test.py).
// "signed=1" (with any scene) draws a texture of two 16-bit signed channels at the top left: (0.5, 1), then (-0.5, 0.25)
// (signed_* below; run-gfx-test.py).
// "arrays=1" (with any scene) draws layers and levels of textures of every layered kind, all written anew every eighth picture;
// with "arrays=2" every picture, with "arrays=3" two very large ones (arrays_* below; run-gfx-test.py, driver-recording.py).
// "kept=1" (with any scene) draws in the first picture alone into buffers of several kinds, and shows them in every picture
// at the top left (kept_* below; run-state-picture-test.py): the memory never has what is in them.
// The shaders are written in the GPU's own code (latte_asm.h): homebrew has no shader compiler.
// This program is a test tool: it is never part of a release.

#include "latte_asm.h"

#include <coreinit/cache.h>
#include <coreinit/debug.h>
#include <coreinit/filesystem.h>
#include <coreinit/thread.h>
#include <coreinit/time.h>
#include <gx2/clear.h>
#include <gx2/context.h>
#include <gx2/display.h>
#include <gx2/draw.h>
#include <gx2/enum.h>
#include <gx2/event.h>
#include <gx2/mem.h>
#include <gx2/registers.h>
#include <gx2/sampler.h>
#include <gx2/shaders.h>
#include <gx2/state.h>
#include <gx2/surface.h>
#include <gx2/swap.h>
#include <gx2/texture.h>
#include <gx2/utils.h>

#include <padscore/wpad.h>
#include <sysapp/launch.h>
#include <vpad/input.h>

// not in wut's headers (its library has them); type 0 is a query the CPU reads
void GX2QueryBegin(uint32_t type, void* query);
void GX2QueryEnd(uint32_t type, void* query);
BOOL GX2QueryGetOcclusionResult(void* query, uint64_t* result);
#define QUERY_CPU 0
#define QUERY_SIZE 0x40

#include <malloc.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#define TV_W 1280
#define TV_H 720
#define DRC_W 854
#define DRC_H 480

// The size of the picture being drawn (the TV's, or the GamePad's): sprite() places in its pixels.
static float s_viewW = TV_W, s_viewH = TV_H;

static uint8_t* s_high; // "high=1": the next free byte above the 1 GiB of main memory a Wii U has
static void* galloc(size_t align, size_t size)
{
	void* p;
	if (s_high)
	{
		p = (void*)(((uintptr_t)s_high + align - 1) & ~(uintptr_t)(align - 1));
		s_high = (uint8_t*)p + size;
	}
	else
		p = memalign(align, (size + align - 1) & ~(align - 1));
	if (p)
		memset(p, 0, size);
	return p;
}

static void to_gpu(void* p, size_t size, GX2InvalidateMode mode)
{
	DCFlushRange(p, size);
	GX2Invalidate(mode, p, size);
}

// ---------------------------------------------------------------- shaders

typedef struct
{
	GX2VertexShader vs;
	GX2PixelShader ps;
	GX2FetchShader fs;
} Program;

static uint32_t* program_words(uint32_t slots)
{
	return (uint32_t*)galloc(GX2_SHADER_PROGRAM_ALIGNMENT, slots * 8);
}

static void finish_vs(GX2VertexShader* vs, LaProgram* p, uint32_t gprs, uint32_t params, uint32_t attribs)
{
	vs->regs.sq_pgm_resources_vs = gprs; // NUM_GPRS, stack 0
	vs->regs.vgt_primitiveid_en = 0;
	vs->regs.spi_vs_out_config = (params - 1) << 1; // VS_EXPORT_COUNT
	vs->regs.num_spi_vs_out_id = 1;
	for (int i = 0; i < 10; ++i)
		vs->regs.spi_vs_out_id[i] = 0xFFFFFFFF;
	uint32_t ids = 0xFFFFFFFF;
	for (uint32_t i = 0; i < params; ++i) // parameter i has semantic i
		ids = (ids & ~(0xFFu << (8 * i))) | (i << (8 * i));
	vs->regs.spi_vs_out_id[0] = ids;
	vs->regs.pa_cl_vs_out_cntl = 0;
	vs->regs.sq_vtx_semantic_clear = ~((1u << attribs) - 1);
	vs->regs.num_sq_vtx_semantic = attribs;
	for (int i = 0; i < 32; ++i)
		vs->regs.sq_vtx_semantic[i] = (uint32_t)i < attribs ? (uint32_t)i : 0xFF; // attribute i in R(i+1)
	vs->regs.vgt_vertex_reuse_block_cntl = 14;
	vs->regs.vgt_hos_reuse_depth = 16;
	vs->size = p->count * 4;
	vs->program = p->words;
	vs->mode = GX2_SHADER_MODE_UNIFORM_REGISTER;
	to_gpu(p->words, vs->size, GX2_INVALIDATE_MODE_CPU_SHADER);
}

static void finish_ps(GX2PixelShader* ps, LaProgram* p, uint32_t gprs, uint32_t inputs)
{
	ps->regs.sq_pgm_resources_ps = gprs;
	ps->regs.sq_pgm_exports_ps = 2; // one colour export
	ps->regs.spi_ps_in_control_0 = inputs | (1u << 26) | (1u << 28);
	ps->regs.spi_ps_in_control_1 = 0;
	ps->regs.num_spi_ps_input_cntl = inputs;
	for (uint32_t i = 0; i < inputs; ++i)
		ps->regs.spi_ps_input_cntls[i] = i | 0x100; // semantic i, default (0, 0, 0, 1)
	ps->regs.cb_shader_mask = 0xF;
	ps->regs.cb_shader_control = 1;
	ps->regs.db_shader_control = 0x10;
	ps->regs.spi_input_z = 0;
	ps->size = p->count * 4;
	ps->program = p->words;
	ps->mode = GX2_SHADER_MODE_UNIFORM_REGISTER;
	to_gpu(p->words, ps->size, GX2_INVALIDATE_MODE_CPU_SHADER);
}

static void make_fetch(GX2FetchShader* fs, GX2AttribStream* streams, uint32_t count)
{
	const uint32_t size = GX2CalcFetchShaderSizeEx(count, GX2_FETCH_SHADER_TESSELLATION_NONE, GX2_TESSELLATION_MODE_DISCRETE);
	void* buffer = galloc(GX2_SHADER_PROGRAM_ALIGNMENT, size);
	GX2InitFetchShaderEx(fs, (uint8_t*)buffer, count, streams, GX2_FETCH_SHADER_TESSELLATION_NONE, GX2_TESSELLATION_MODE_DISCRETE);
	to_gpu(buffer, size, GX2_INVALIDATE_MODE_CPU_SHADER);
}

static void stream(GX2AttribStream* s, uint32_t location, uint32_t offset, GX2AttribFormat format, uint32_t mask)
{
	memset(s, 0, sizeof(*s));
	s->location = location;
	s->buffer = 0;
	s->offset = offset;
	s->format = format;
	s->type = GX2_ATTRIB_INDEX_PER_VERTEX;
	s->aluDivisor = 0;
	s->mask = mask;
	s->endianSwap = GX2_ENDIAN_SWAP_DEFAULT;
}

// The 2d program. Vertex: R1 = position (unit square), R2 = texture coordinate.
//   C0 = (offset.x, offset.y, scale.x, scale.y) in clip space; C1 = tint; C2 = (uv scale.xy, uv offset.xy)
// Pixel: R0 = uv, R1 = tint; colour = texture(uv) * tint.
static void make_sprite_program(Program* pr)
{
	LaProgram v = {program_words(24), 0};
	la_cf_call_fs(&v, 0);
	la_cf_alu(&v, 1, 8, 12);
	la_cf_export(&v, 2, 1, 0, LA_EXP_POS, LA_EXP_POS0, 4);
	la_cf_export(&v, 3, 0, 0, LA_EXP_PARAM, 0, 6);
	la_cf_export(&v, 4, 1, 1, LA_EXP_PARAM, 1, 5);
	uint32_t s = 8;
	la_op3(&v, s++, LA_OP3_MULADD, 4, LA_X, la_src(LA_GPR(1), LA_X), la_src(LA_C(0), LA_Z), la_src(LA_C(0), LA_X), 0);
	la_op3(&v, s++, LA_OP3_MULADD, 4, LA_Y, la_src(LA_GPR(1), LA_Y), la_src(LA_C(0), LA_W), la_src(LA_C(0), LA_Y), 0);
	la_op2(&v, s++, LA_OP2_MOV, 4, LA_Z, 1, la_src(LA_ZERO, LA_X), la_src(LA_ZERO, LA_X), 0);
	la_op2(&v, s++, LA_OP2_MOV, 4, LA_W, 1, la_src(LA_ONE, LA_X), la_src(LA_ZERO, LA_X), 1);
	la_op3(&v, s++, LA_OP3_MULADD, 6, LA_X, la_src(LA_GPR(2), LA_X), la_src(LA_C(2), LA_X), la_src(LA_C(2), LA_Z), 0);
	la_op3(&v, s++, LA_OP3_MULADD, 6, LA_Y, la_src(LA_GPR(2), LA_Y), la_src(LA_C(2), LA_Y), la_src(LA_C(2), LA_W), 0);
	la_op2(&v, s++, LA_OP2_MOV, 6, LA_Z, 1, la_src(LA_ZERO, LA_X), la_src(LA_ZERO, LA_X), 0);
	la_op2(&v, s++, LA_OP2_MOV, 6, LA_W, 1, la_src(LA_ONE, LA_X), la_src(LA_ZERO, LA_X), 1);
	for (uint32_t c = 0; c < 4; ++c)
		la_op2(&v, s++, LA_OP2_MOV, 5, c, 1, la_src(LA_C(1), c), la_src(LA_ZERO, LA_X), c == 3);
	finish_vs(&pr->vs, &v, 8, 2, 2);

	LaProgram p = {program_words(16), 0};
	la_cf_tex(&p, 0, 8, 1);
	la_cf_alu(&p, 1, 4, 4);
	la_cf_export(&p, 2, 1, 1, LA_EXP_PIXEL, 0, 2);
	for (uint32_t c = 0; c < 4; ++c)
		la_op2(&p, 4 + c, LA_OP2_MUL, 2, c, 1, la_src(LA_GPR(2), c), la_src(LA_GPR(1), c), c == 3);
	la_tex_sample(&p, 8, 2, 0, 0, 0);
	finish_ps(&pr->ps, &p, 3, 2);

	GX2AttribStream st[2];
	stream(&st[0], 0, 0, GX2_ATTRIB_FORMAT_FLOAT_32_32, GX2_SEL_MASK(GX2_SQ_SEL_X, GX2_SQ_SEL_Y, GX2_SQ_SEL_0, GX2_SQ_SEL_1));
	stream(&st[1], 1, 8, GX2_ATTRIB_FORMAT_FLOAT_32_32, GX2_SEL_MASK(GX2_SQ_SEL_X, GX2_SQ_SEL_Y, GX2_SQ_SEL_0, GX2_SQ_SEL_1));
	make_fetch(&pr->fs, st, 2);
}

// The capture scene's vertex shaders. Vertex: R1 = position (unit square), R2 = texture coordinate.
//   vec4 0 = (offset.xy, scale.xy) in clip space; the tint is vec4 1 + floor(uv.x), so vec4 1 at the quad's
//   left edge and vec4 2 at its right: an index only the vertex knows, as a skinned model's bones have.
// The vec4s are uniform registers, or uniform block 0's with `block`. Pixel: the 2d program's.
static void make_indexed_program(Program* pr, const Program* sprites, int block)
{
	LaProgram v = {program_words(24), 0};
	la_cf_call_fs(&v, 0);
	if (block)
		la_cf_alu_block(&v, 1, 8, 13, 0);
	else
		la_cf_alu(&v, 1, 8, 13);
	la_cf_export(&v, 2, 1, 0, LA_EXP_POS, LA_EXP_POS0, 4);
	la_cf_export(&v, 3, 0, 0, LA_EXP_PARAM, 0, 6);
	la_cf_export(&v, 4, 1, 1, LA_EXP_PARAM, 1, 5);
	const uint32_t u = block ? LA_BLOCK(0) : LA_C(0);
	uint32_t s = 8;
	la_op2(&v, s++, LA_OP2_MOVA_FLOOR, 0, LA_X, 0, la_src(LA_GPR(2), LA_X), la_src(LA_ZERO, LA_X), 1);
	la_op3(&v, s++, LA_OP3_MULADD, 4, LA_X, la_src(LA_GPR(1), LA_X), la_src(u, LA_Z), la_src(u, LA_X), 0);
	la_op3(&v, s++, LA_OP3_MULADD, 4, LA_Y, la_src(LA_GPR(1), LA_Y), la_src(u, LA_W), la_src(u, LA_Y), 0);
	la_op2(&v, s++, LA_OP2_MOV, 4, LA_Z, 1, la_src(LA_ZERO, LA_X), la_src(LA_ZERO, LA_X), 0);
	la_op2(&v, s++, LA_OP2_MOV, 4, LA_W, 1, la_src(LA_ONE, LA_X), la_src(LA_ZERO, LA_X), 1);
	for (uint32_t c = 0; c < 4; ++c)
		la_op2(&v, s++, LA_OP2_MOV, 6, c, 1, la_src(LA_GPR(2), c), la_src(LA_ZERO, LA_X), c == 3);
	for (uint32_t c = 0; c < 4; ++c)
		la_op2(&v, s++, LA_OP2_MOV, 5, c, 1, la_src_rel(u + 1, c), la_src(LA_ZERO, LA_X), c == 3);
	finish_vs(&pr->vs, &v, 8, 2, 2);
	if (block)
		pr->vs.mode = GX2_SHADER_MODE_UNIFORM_BLOCK;
	pr->ps = sprites->ps;
	pr->fs = sprites->fs;
}

// The capture scene's cube map program: the 2d program's vertex shader; the pixel shader looks a cube map up
// in the direction the tint gives.
static void make_cube_map_program(Program* pr, const Program* sprites)
{
	*pr = *sprites;
	LaProgram p = {program_words(20), 0};
	la_cf_alu(&p, 0, 4, 9);
	la_cf_tex(&p, 1, 14, 1);
	la_cf_export(&p, 2, 1, 1, LA_EXP_PIXEL, 0, 2);
	static const uint32_t a[4] = {LA_Z, LA_Z, LA_X, LA_Y}, b[4] = {LA_Y, LA_X, LA_Z, LA_Z};
	uint32_t s = 4;
	for (uint32_t c = 0; c < 4; ++c)
		la_op2(&p, s++, LA_OP2_CUBE, 2, c, 1, la_src(LA_GPR(1), a[c]), la_src(LA_GPR(1), b[c]), c == 3);
	// 2 x the major axis is z, signed: its absolute value (SRC0_ABS) divides
	la_op2(&p, s++, LA_OP2_RECIP_IEEE, 3, LA_X, 1, la_src(LA_GPR(2), LA_Z), la_src(LA_ZERO, LA_X), 1);
	p.words[(s - 1) * 2 + 1] |= la_word(1u);
	la_op3(&p, s++, LA_OP3_MULADD, 1, LA_X, la_src(LA_GPR(2), LA_Y), la_src(LA_GPR(3), LA_X), la_src(LA_LITERAL, LA_X), 0);
	la_op3(&p, s++, LA_OP3_MULADD, 1, LA_Y, la_src(LA_GPR(2), LA_X), la_src(LA_GPR(3), LA_X), la_src(LA_LITERAL, LA_X), 0);
	la_op2(&p, s++, LA_OP2_MOV, 1, LA_Z, 1, la_src(LA_GPR(2), LA_W), la_src(LA_ZERO, LA_X), 1);
	la_literal(&p, s++, 1.5f, 0.f);
	la_tex_sample_face(&p, 14, 2, 1, 0, 0, 1);
	finish_ps(&pr->ps, &p, 4, 2);
}

// The 3d program. Vertex: R1 = position (x, y, z, 1), R2 = normal (x, y, z, 0).
//   C0..C3 = model-view-projection rows; C4..C6 = model rotation rows (w 0); C7 = light direction (w 0);
//   C8 = (diffuse, ambient, 0, 0); C9 = colour.
//   R3 = clip position; R4 = world normal; R5.x = light; R6 = colour * light, alpha from C9.
// Pixel: R0 = colour.
static void make_lit_program(Program* pr)
{
	LaProgram v = {program_words(48), 0};
	la_cf_call_fs(&v, 0);
	la_cf_alu(&v, 1, 4, 38);
	la_cf_export(&v, 2, 1, 0, LA_EXP_POS, LA_EXP_POS0, 3);
	la_cf_export(&v, 3, 1, 1, LA_EXP_PARAM, 0, 6);
	uint32_t s = 4;
	for (uint32_t r = 0; r < 4; ++r, s += 4)
		la_dot4(&v, s, 3, r, LA_GPR(1), LA_C(r));
	for (uint32_t r = 0; r < 3; ++r, s += 4)
		la_dot4(&v, s, 4, r, LA_GPR(2), LA_C(4 + r));
	la_dot4(&v, s, 5, LA_X, LA_GPR(4), LA_C(7));
	s += 4;
	la_op2(&v, s++, LA_OP2_MAX, 5, LA_X, 1, la_src(LA_GPR(5), LA_X), la_src(LA_ZERO, LA_X), 1);
	la_op3(&v, s++, LA_OP3_MULADD, 5, LA_X, la_src(LA_GPR(5), LA_X), la_src(LA_C(8), LA_X), la_src(LA_C(8), LA_Y), 1);
	for (uint32_t c = 0; c < 3; ++c)
		la_op2(&v, s++, LA_OP2_MUL, 6, c, 1, la_src(LA_GPR(5), LA_X), la_src(LA_C(9), c), 0);
	la_op2(&v, s++, LA_OP2_MOV, 6, LA_W, 1, la_src(LA_C(9), LA_W), la_src(LA_ZERO, LA_X), 1);
	finish_vs(&pr->vs, &v, 8, 1, 2);

	LaProgram p = {program_words(2), 0};
	la_cf_export(&p, 0, 1, 1, LA_EXP_PIXEL, 0, 0);
	la_slot(&p, 1, 0, 0);
	finish_ps(&pr->ps, &p, 1, 1);

	GX2AttribStream st[2];
	stream(&st[0], 0, 0, GX2_ATTRIB_FORMAT_FLOAT_32_32_32, GX2_SEL_MASK(GX2_SQ_SEL_X, GX2_SQ_SEL_Y, GX2_SQ_SEL_Z, GX2_SQ_SEL_1));
	stream(&st[1], 1, 12, GX2_ATTRIB_FORMAT_FLOAT_32_32_32, GX2_SEL_MASK(GX2_SQ_SEL_X, GX2_SQ_SEL_Y, GX2_SQ_SEL_Z, GX2_SQ_SEL_0));
	make_fetch(&pr->fs, st, 2);
}

static void use_program(const Program* pr)
{
	GX2SetFetchShader(&pr->fs);
	GX2SetVertexShader(&pr->vs);
	GX2SetPixelShader(&pr->ps);
}

// ---------------------------------------------------------------- data

static float* s_quad;	  // 6 vertices: position xy, uv
static float* s_cube;	  // 36 vertices: position xyz, normal xyz
static GX2Texture s_texture;
static GX2Sampler s_sampler;

static void make_quad(void)
{
	static const float q[6][4] = {{0, 0, 0, 0}, {1, 0, 1, 0}, {1, 1, 1, 1}, {0, 0, 0, 0}, {1, 1, 1, 1}, {0, 1, 0, 1}};
	s_quad = (float*)galloc(GX2_VERTEX_BUFFER_ALIGNMENT, sizeof(q));
	memcpy(s_quad, q, sizeof(q));
	to_gpu(s_quad, sizeof(q), GX2_INVALIDATE_MODE_CPU_ATTRIBUTE_BUFFER);
}

static void make_cube(void)
{
	// six faces: normal, then two axes spanning the face
	static const float faces[6][3][3] = {
		{{1, 0, 0}, {0, 1, 0}, {0, 0, 1}},	{{-1, 0, 0}, {0, 0, 1}, {0, 1, 0}}, {{0, 1, 0}, {0, 0, 1}, {1, 0, 0}},
		{{0, -1, 0}, {1, 0, 0}, {0, 0, 1}}, {{0, 0, 1}, {1, 0, 0}, {0, 1, 0}},	{{0, 0, -1}, {0, 1, 0}, {1, 0, 0}},
	};
	static const float corners[6][2] = {{-1, -1}, {1, -1}, {1, 1}, {-1, -1}, {1, 1}, {-1, 1}};
	const size_t size = 36 * 6 * sizeof(float);
	s_cube = (float*)galloc(GX2_VERTEX_BUFFER_ALIGNMENT, size);
	float* o = s_cube;
	for (int f = 0; f < 6; ++f)
		for (int v = 0; v < 6; ++v)
		{
			for (int k = 0; k < 3; ++k)
				*o++ = faces[f][0][k] + corners[v][0] * faces[f][1][k] + corners[v][1] * faces[f][2][k];
			for (int k = 0; k < 3; ++k)
				*o++ = faces[f][0][k];
		}
	to_gpu(s_cube, size, GX2_INVALIDATE_MODE_CPU_ATTRIBUTE_BUFFER);
}

static void make_texture(void)
{
	memset(&s_texture, 0, sizeof(s_texture));
	GX2Surface* sf = &s_texture.surface;
	sf->dim = GX2_SURFACE_DIM_TEXTURE_2D;
	sf->width = 64;
	sf->height = 64;
	sf->depth = 1;
	sf->mipLevels = 1;
	sf->format = GX2_SURFACE_FORMAT_UNORM_R8_G8_B8_A8;
	sf->aa = GX2_AA_MODE1X;
	sf->use = GX2_SURFACE_USE_TEXTURE;
	sf->tileMode = GX2_TILE_MODE_LINEAR_ALIGNED;
	s_texture.viewNumMips = 1;
	s_texture.viewNumSlices = 1;
	s_texture.compMap = GX2_COMP_MAP(GX2_SQ_SEL_R, GX2_SQ_SEL_G, GX2_SQ_SEL_B, GX2_SQ_SEL_A);
	GX2CalcSurfaceSizeAndAlignment(sf);
	GX2InitTextureRegs(&s_texture);
	uint8_t* image = (uint8_t*)galloc(sf->alignment, sf->imageSize);
	sf->image = image;
	for (uint32_t y = 0; y < 64; ++y)
		for (uint32_t x = 0; x < 64; ++x)
		{
			uint8_t* t = image + (y * sf->pitch + x) * 4;
			const int light = ((x / 8) + (y / 8)) % 2 == 0;
			// light cells white; dark cells a warm orange that grows darker towards the bottom right
			t[0] = light ? 255 : (uint8_t)(240 - (x + y));
			t[1] = light ? 255 : (uint8_t)(128 - (x + y) / 2);
			t[2] = light ? 255 : 40;
			t[3] = 255;
		}
	to_gpu(image, sf->imageSize, GX2_INVALIDATE_MODE_CPU_TEXTURE);
	GX2InitSampler(&s_sampler, GX2_TEX_CLAMP_MODE_WRAP, GX2_TEX_XY_FILTER_MODE_POINT);
}

// ---------------------------------------------------------------- drawing

static void uniforms(uint32_t first, const float* values, uint32_t vec4s)
{
	GX2SetVertexUniformReg(first * 4, vec4s * 4, (const void*)values);
}

// A rectangle in TV pixels (top left x, y; width; height) with the sprite program.
static void sprite(float x, float y, float w, float h, const float tint[4], const float uv[4])
{
	float c[12] = {x / (s_viewW / 2.f) - 1.f, 1.f - y / (s_viewH / 2.f), w / (s_viewW / 2.f), -h / (s_viewH / 2.f), tint[0], tint[1], tint[2], tint[3],
				   uv[0], uv[1], uv[2], uv[3]};
	uniforms(0, c, 3);
	GX2DrawEx(GX2_PRIMITIVE_MODE_TRIANGLES, 6, 0, 1);
}

static const float kWhiteTexel[4] = {0.f, 0.f, 0.5f / 64.f, 0.5f / 64.f};

static void blend(BOOL on)
{
	GX2SetColorControl(GX2_LOGIC_OP_COPY, on ? 1 : 0, FALSE, TRUE);
	GX2SetBlendControl(GX2_RENDER_TARGET_0, GX2_BLEND_MODE_SRC_ALPHA, GX2_BLEND_MODE_INV_SRC_ALPHA, GX2_BLEND_COMBINE_MODE_ADD, TRUE,
					   GX2_BLEND_MODE_ONE, GX2_BLEND_MODE_INV_SRC_ALPHA, GX2_BLEND_COMBINE_MODE_ADD);
}

// ---------------------------------------------------------------- the draws scene ("draws=N")
// N small draws a frame, for the GPU thread's speed (ps5/tests/guest/driver-recording.py): what a large world does
// between two draws, in its proportions. Each draw has vertices and indices of its own and changes its uniforms, in
// registers or in a uniform block; every second another texture, every eighth other shaders, every 32nd the blending.
#define DRAWS_TEXTURES 48
#define DRAWS_MESHES 64
static Program s_drawsRegister, s_drawsBlock;
static GX2Texture s_drawsTexture[DRAWS_TEXTURES];
static float* s_drawsMesh;
static uint16_t* s_drawsIndex;
static uint8_t* s_drawsBlocks;
static uint32_t s_drawsCount;

static void make_indexed_program(Program* pr, const Program* sprites, int block);

static void make_draws_scene(const Program* sprites, uint32_t count)
{
	s_drawsCount = count;
	make_indexed_program(&s_drawsRegister, sprites, 0);
	make_indexed_program(&s_drawsBlock, sprites, 1);
	for (int i = 0; i < DRAWS_TEXTURES; ++i)
	{
		s_drawsTexture[i] = s_texture;
		uint8_t* image = (uint8_t*)galloc(s_texture.surface.alignment, s_texture.surface.imageSize);
		memcpy(image, s_texture.surface.image, s_texture.surface.imageSize);
		for (uint32_t t = 0; t < s_texture.surface.imageSize; t += 4)
			image[t + 2] = (uint8_t)(i * 5);
		to_gpu(image, s_texture.surface.imageSize, GX2_INVALIDATE_MODE_CPU_TEXTURE);
		s_drawsTexture[i].surface.image = image;
		GX2InitTextureRegs(&s_drawsTexture[i]);
	}
	// each mesh: 64 vertices (the quad's corners again and again), 96 indices
	const size_t meshSize = DRAWS_MESHES * 64 * 4 * sizeof(float);
	s_drawsMesh = (float*)galloc(0x100, meshSize);
	for (uint32_t v = 0; v < DRAWS_MESHES * 64; ++v)
		memcpy(s_drawsMesh + v * 4, s_quad + (v % 6) * 4, 4 * sizeof(float));
	to_gpu(s_drawsMesh, meshSize, GX2_INVALIDATE_MODE_CPU_ATTRIBUTE_BUFFER);
	s_drawsIndex = (uint16_t*)galloc(0x100, DRAWS_MESHES * 96 * sizeof(uint16_t));
	for (uint32_t i = 0; i < DRAWS_MESHES * 96; ++i)
		s_drawsIndex[i] = (uint16_t)((i % 96) * 5 % 60);
	DCFlushRange(s_drawsIndex, DRAWS_MESHES * 96 * sizeof(uint16_t));
	s_drawsBlocks = (uint8_t*)galloc(GX2_UNIFORM_BLOCK_ALIGNMENT, 2 * count * 0x100);
}

static void scene_draws(uint32_t frame)
{
	uint8_t* blocks = s_drawsBlocks + (frame % 2) * s_drawsCount * 0x100;
	for (uint32_t d = 0; d < s_drawsCount; ++d)
	{
		float* b = (float*)(blocks + d * 0x100);
		const uint32_t at = d + frame;
		const float v[12] = {(float)(at % 80) / 40.f - 1.f, (float)(at / 80 % 45) / 22.5f - 1.f, 0.02f, 0.03f, 1.f, 0.5f, 0.2f, 1.f, 0.2f, 0.5f, 1.f, 1.f};
		for (int i = 0; i < 12; ++i) // the GPU reads a block little-endian
		{
			union { float f; uint32_t u; } w = {v[i]};
			w.u = __builtin_bswap32(w.u);
			b[i] = w.f;
		}
	}
	to_gpu(blocks, s_drawsCount * 0x100, GX2_INVALIDATE_MODE_CPU | GX2_INVALIDATE_MODE_UNIFORM_BLOCK);
	for (uint32_t d = 0; d < s_drawsCount; ++d)
	{
		const int block = (d / 8) % 2;
		if (d % 8 == 0)
		{
			GX2SetShaderModeEx(block ? GX2_SHADER_MODE_UNIFORM_BLOCK : GX2_SHADER_MODE_UNIFORM_REGISTER, 48, 64, 0, 0, 200, 192);
			use_program(block ? &s_drawsBlock : &s_drawsRegister);
		}
		if (d % 32 == 0)
			blend((d / 32) % 2);
		if (d % 2 == 0)
			GX2SetPixelTexture(&s_drawsTexture[(d / 2) % DRAWS_TEXTURES], 0);
		const uint32_t mesh = d * 7 % DRAWS_MESHES;
		GX2SetAttribBuffer(0, 64 * 4 * sizeof(float), 4 * sizeof(float), s_drawsMesh + mesh * 64 * 4);
		if (block)
			GX2SetVertexUniformBlock(0, 0x100, blocks + d * 0x100);
		else
		{
			const float at = (float)((d + frame) % 1000) / 500.f - 1.f;
			const float c[12] = {at, at * 0.5f, 0.02f, 0.03f, 1.f, 1.f, 1.f, 1.f, 0.5f, 1.f, 0.5f, 1.f};
			uniforms(0, c, 3);
		}
		GX2DrawIndexedEx(GX2_PRIMITIVE_MODE_TRIANGLES, 96, GX2_INDEX_TYPE_U16, s_drawsIndex + (d * 5 % DRAWS_MESHES) * 96, 0, 1);
	}
	GX2SetShaderModeEx(GX2_SHADER_MODE_UNIFORM_REGISTER, 48, 64, 0, 0, 200, 192);
	GX2SetPixelTexture(&s_texture, 0);
}

// "rewrite=1" (above). The block changes in the order of the draws, with no wait and nothing the CPU does between them:
// GX2SubmitUserTimeStamp writes eight bytes when the GPU gets there. Every draw needs the block as it is then, also when
// a draw before it in the same command buffer still needs what it was.
void GX2SubmitUserTimeStamp(uint64_t* at, uint64_t value, uint32_t pipe, BOOL interrupt); // not in wut's headers with these types
static Program s_rewriteProgram;
static uint8_t* s_rewriteBlocks; // 16 blocks 1 KiB apart: only the first and the last are used, in turn

static uint64_t two_floats(float a, float b) // as the GPU reads them from a block: little-endian; the GPU itself writes b first
{
	union { float f; uint32_t u; } x = {a}, y = {b};
	return (uint64_t)__builtin_bswap32(x.u) << 32 | __builtin_bswap32(y.u);
}

static void scene_rewrite(const Program* sprites, uint32_t frame)
{
	if (!s_rewriteBlocks)
	{
		make_indexed_program(&s_rewriteProgram, sprites, 1);
		s_rewriteBlocks = (uint8_t*)galloc(0x400, 16 * 0x400);
		for (int block = 0; block < 16; block += 15)
		{
			uint64_t* b = (uint64_t*)(s_rewriteBlocks + block * 0x400);
			b[1] = two_floats(0.05f, 0.08f); // the square's size
			b[3] = b[5] = two_floats(0.2f, 1.f); // blue, alpha
		}
		to_gpu(s_rewriteBlocks, 16 * 0x400, GX2_INVALIDATE_MODE_CPU | GX2_INVALIDATE_MODE_UNIFORM_BLOCK);
	}
	GX2SetShaderModeEx(GX2_SHADER_MODE_UNIFORM_BLOCK, 48, 64, 0, 0, 200, 192);
	use_program(&s_rewriteProgram);
	blend(FALSE);
	GX2SetAttribBuffer(0, 6 * 4 * sizeof(float), 4 * sizeof(float), s_quad);
	for (int i = 0; i < 16; ++i)
	{
		uint8_t* block = s_rewriteBlocks + (i % 3 == 2 ? 15 * 0x400 : 0);
		uint64_t* b = (uint64_t*)block;
		GX2SubmitUserTimeStamp(b, two_floats(0.75f - 0.01f * (float)(frame % 8), -0.9f + 0.115f * (float)i), 2, FALSE);
		GX2SubmitUserTimeStamp(b + 2, two_floats(1.f - (float)i / 15.f, (float)i / 15.f), 2, FALSE);
		GX2SubmitUserTimeStamp(b + 4, two_floats(1.f - (float)i / 15.f, (float)i / 15.f), 2, FALSE);
		GX2Invalidate(GX2_INVALIDATE_MODE_UNIFORM_BLOCK, block, 0x100);
		GX2SetVertexUniformBlock(0, 0x100, block);
		GX2DrawEx(GX2_PRIMITIVE_MODE_TRIANGLES, 6, 0, 1);
	}
	GX2SetShaderModeEx(GX2_SHADER_MODE_UNIFORM_REGISTER, 48, 64, 0, 0, 200, 192);
}

// "passes=N" (above)
static void scene_passes(const Program* sp, GX2DepthBuffer* depth, uint32_t count)
{
	static const float whole[4] = {1.f, 1.f, 0.f, 0.f};
	use_program(sp);
	GX2SetAttribBuffer(0, 6 * 4 * sizeof(float), 4 * sizeof(float), s_quad);
	blend(TRUE);
	GX2SetDepthBuffer(depth);
	for (uint32_t i = 0; i < count; ++i)
	{
		const float tint[4] = {(i % 3) * 0.5f, (i % 5) * 0.25f, (i % 7) / 6.f, 0.4f};
		GX2SetDepthOnlyControl(i % 2, i % 2, i % 2 ? GX2_COMPARE_FUNC_LEQUAL : GX2_COMPARE_FUNC_ALWAYS);
		sprite(200.f + (i % 40) * 11.f, 120.f + (i % 23) * 9.f, 260.f, 200.f, tint, whole);
	}
	GX2SetDepthOnlyControl(FALSE, FALSE, GX2_COMPARE_FUNC_ALWAYS);
	blend(FALSE);
}

// "answers=N" (above). Square n is 10+n across, and every second one hidden (its depth test never passes); two more are
// counted by one query inside another. An answer may not be there yet ("later"), but is never another square's or an earlier
// picture's.
#define ANSWERS 8
static uint32_t s_answersRight, s_answersLater, s_answersWrong;
static void answers_square(uint32_t place, uint32_t across)
{
	static const float dim[4] = {0.1f, 0.1f, 0.1f, 1.f};
	sprite(8.f + 32.f * (float)place, 8.f, (float)across, (float)across, dim, kWhiteTexel);
}
static void answers_read(uint8_t* slots, const uint32_t* want, uint32_t frame)
{
	for (uint32_t slot = 0; slot < ANSWERS + 2; ++slot)
	{
		uint64_t samples = 0;
		if (!GX2QueryGetOcclusionResult(slots + slot * QUERY_SIZE, &samples))
			s_answersLater++;
		else if (samples == want[slot])
			s_answersRight++;
		else if (s_answersWrong++ < 8)
			OSReport("gfx: answers: picture %u, slot %u: %u samples, not %u\n", (unsigned)frame, (unsigned)slot, (unsigned)samples, (unsigned)want[slot]);
	}
}
static void scene_answers(const Program* sp, GX2DepthBuffer* depth, uint32_t frame, int how)
{
	static uint8_t* slots;
	static const float veil[4] = {0.f, 0.f, 0.f, 0.01f};
	static uint32_t want[ANSWERS + 2];
	if (!slots)
		slots = (uint8_t*)galloc(0x40, (ANSWERS + 2) * QUERY_SIZE);
	else if (how == 3)
		answers_read(slots, want, frame);
	use_program(sp);
	GX2SetAttribBuffer(0, 6 * 4 * sizeof(float), 4 * sizeof(float), s_quad);
	GX2SetDepthBuffer(depth);
	GX2SetDepthOnlyControl(FALSE, FALSE, GX2_COMPARE_FUNC_ALWAYS);
	blend(TRUE);
	for (int i = 0; i < 12; ++i) // the GPU has something to do before the first answer
		sprite(0.f, 0.f, s_viewW, s_viewH, veil, kWhiteTexel);
	blend(FALSE);
	for (uint32_t slot = 0; slot < ANSWERS; ++slot)
	{
		const uint32_t square = (slot + frame) % ANSWERS, across = 10 + square;
		const BOOL hidden = square % 2;
		want[slot] = hidden ? 0 : across * across;
		GX2SetDepthOnlyControl(TRUE, FALSE, hidden ? GX2_COMPARE_FUNC_NEVER : GX2_COMPARE_FUNC_ALWAYS);
		GX2QueryBegin(QUERY_CPU, slots + slot * QUERY_SIZE);
		answers_square(slot, across);
		GX2QueryEnd(QUERY_CPU, slots + slot * QUERY_SIZE);
	}
	GX2SetDepthOnlyControl(FALSE, FALSE, GX2_COMPARE_FUNC_ALWAYS);
	const uint32_t inner = 20 + frame % 3;
	GX2QueryBegin(QUERY_CPU, slots + ANSWERS * QUERY_SIZE);
	answers_square(ANSWERS, 10);
	GX2QueryBegin(QUERY_CPU, slots + (ANSWERS + 1) * QUERY_SIZE);
	answers_square(ANSWERS + 1, inner);
	GX2QueryEnd(QUERY_CPU, slots + (ANSWERS + 1) * QUERY_SIZE);
	answers_square(ANSWERS + 2, 5);
	GX2QueryEnd(QUERY_CPU, slots + ANSWERS * QUERY_SIZE);
	want[ANSWERS] = 100 + inner * inner + 25;
	want[ANSWERS + 1] = inner * inner;
	GX2Flush();
	if (how == 1)
		GX2WaitTimeStamp(GX2GetLastSubmittedTimeStamp());
	else if (how == 2)
		OSSleepTicks(OSMicrosecondsToTicks(2000 * (frame % 8))); // the last picture's answers come at any moment
	if (how != 3)
		answers_read(slots, want, frame);
}

// "left=N" (above)
#define LEFT_SIZE 64
static uint32_t s_leftRight;
static OSTime s_leftWaited;
static void scene_left(const Program* sp, GX2ColorBuffer* colour, uint32_t frame, int how)
{
	static GX2ColorBuffer small;
	static const float whole[4] = {1.f, 1.f, 0.f, 0.f};
	if (!small.surface.image)
	{
		small = *colour;
		small.surface.width = LEFT_SIZE;
		small.surface.height = LEFT_SIZE;
		small.surface.use = GX2_SURFACE_USE_TEXTURE | GX2_SURFACE_USE_COLOR_BUFFER;
		small.surface.tileMode = GX2_TILE_MODE_LINEAR_ALIGNED;
		GX2CalcSurfaceSizeAndAlignment(&small.surface);
		GX2InitColorBufferRegs(&small);
		small.surface.image = galloc(small.surface.alignment, small.surface.imageSize);
		to_gpu(small.surface.image, small.surface.imageSize, GX2_INVALIDATE_MODE_COLOR_BUFFER);
	}
	const uint8_t want = (uint8_t)(frame * 5 + 1);
	use_program(sp);
	GX2SetAttribBuffer(0, 6 * 4 * sizeof(float), 4 * sizeof(float), s_quad);
	blend(FALSE);
	int back = how == 2;
	for (int i = 0; i < 7; ++i)
	{
		if (i == 0 || (i == 2 && back))
		{
			const float value = (back && i == 0 ? (uint8_t)~want : want) / 255.f, tint[4] = {value, value, value, value};
			GX2SetColorBuffer(&small, GX2_RENDER_TARGET_0);
			GX2SetViewport(0.f, 0.f, LEFT_SIZE, LEFT_SIZE, 0.f, 1.f);
			GX2SetScissor(0, 0, LEFT_SIZE, LEFT_SIZE);
			sprite(0.f, 0.f, s_viewW, s_viewH, tint, kWhiteTexel);
			GX2SetColorBuffer(colour, GX2_RENDER_TARGET_0);
			GX2SetViewport(0.f, 0.f, (float)TV_W, (float)TV_H, 0.f, 1.f);
			GX2SetScissor(0, 0, TV_W, TV_H);
		}
		if (i)
		{
			const float tint[4] = {i / 6.f, 0.3f, 0.6f, 1.f};
			if (how == 3)
				sprite(0.f, 0.f, TV_W, TV_H, tint, whole);
			else
				sprite(300.f + i * 30.f, 60.f, 28.f, 28.f, tint, whole);
		}
	}
	const OSTime before = OSGetSystemTime();
	GX2DrawDone();
	s_leftWaited += OSGetSystemTime() - before;
	DCInvalidateRange(small.surface.image, small.surface.imageSize);
	uint32_t right = 0;
	for (uint32_t y = 0; y < LEFT_SIZE; ++y)
		for (uint32_t x = 0; x < LEFT_SIZE * 4; ++x)
			right += ((const uint8_t*)small.surface.image)[y * small.surface.pitch * 4 + x] == want;
	s_leftRight += right == LEFT_SIZE * LEFT_SIZE * 4;
}

static void frame_bars(const Program* sp, uint32_t frame)
{
	use_program(sp);
	GX2SetAttribBuffer(0, 6 * 4 * sizeof(float), 4 * sizeof(float), s_quad);
	blend(FALSE);
	static const float on[4] = {1.f, 1.f, 1.f, 1.f}, off[4] = {0.22f, 0.22f, 0.25f, 1.f};
	for (int bit = 0; bit < 8; ++bit)
		sprite(32.f + (7 - bit) * 22.f, s_viewH - 56.f, 16.f, 28.f, (frame >> bit) & 1 ? on : off, kWhiteTexel);
}

// The GamePad's picture: unlike the TV's in every part (its colour, its size, what is on it), so a TV
// that shows it cannot be mistaken for one that shows the TV's.
static void scene_drc(const Program* sp, uint32_t frame)
{
	use_program(sp);
	GX2SetAttribBuffer(0, 6 * 4 * sizeof(float), 4 * sizeof(float), s_quad);
	blend(FALSE);
	static const float squares[3][4] = {{0.95f, 0.15f, 0.2f, 1.f}, {0.2f, 0.95f, 0.3f, 1.f}, {0.25f, 0.35f, 1.f, 1.f}};
	for (int i = 0; i < 3; ++i)
		sprite(24.f + i * 104.f, 24.f, 88.f, 88.f, squares[i], kWhiteTexel);
	// the checkered panel at the right, sliding down one cell every 8 frames
	const float white[4] = {1.f, 1.f, 1.f, 1.f};
	const float uv[4] = {2.f, 2.f, 0.f, (float)(frame % 64) / 64.f};
	sprite(DRC_W - 304.f, 96.f, 256.f, 256.f, white, uv);
}

static void scene_2d(const Program* sp, uint32_t frame)
{
	use_program(sp);
	GX2SetAttribBuffer(0, 6 * 4 * sizeof(float), 4 * sizeof(float), s_quad);
	// the panel: the texture repeated 4 x 4 times, scrolling one texture width every 120 frames
	blend(FALSE);
	const float grey[4] = {0.85f, 0.85f, 0.9f, 1.f};
	const float scroll = (float)(frame % 120) / 120.f;
	const float panelUv[4] = {4.f, 4.f, scroll, scroll * 0.5f};
	sprite(TV_W / 2.f - 240.f, TV_H / 2.f - 240.f, 480.f, 480.f, grey, panelUv);
	// the ring: twelve sprites going round once every 240 frames
	blend(TRUE);
	static const float tints[4][4] = {{1.f, 0.35f, 0.35f, 0.75f}, {0.35f, 1.f, 0.45f, 0.75f}, {0.4f, 0.55f, 1.f, 0.75f}, {1.f, 0.9f, 0.3f, 0.75f}};
	const float wholeUv[4] = {1.f, 1.f, 0.f, 0.f};
	for (int i = 0; i < 12; ++i)
	{
		const float a = 6.2831853f * ((float)i / 12.f + (float)(frame % 240) / 240.f);
		const float x = TV_W / 2.f + 300.f * cosf(a) - 48.f;
		const float y = TV_H / 2.f + 300.f * sinf(a) - 48.f;
		sprite(x, y, 96.f, 96.f, tints[i % 4], wholeUv);
	}
}

typedef struct
{
	float m[4][4];
} Mat4;

static Mat4 mat_mul(const Mat4* a, const Mat4* b)
{
	Mat4 r;
	for (int i = 0; i < 4; ++i)
		for (int j = 0; j < 4; ++j)
			r.m[i][j] = a->m[i][0] * b->m[0][j] + a->m[i][1] * b->m[1][j] + a->m[i][2] * b->m[2][j] + a->m[i][3] * b->m[3][j];
	return r;
}

static Mat4 mat_identity(void)
{
	Mat4 r;
	memset(&r, 0, sizeof(r));
	for (int i = 0; i < 4; ++i)
		r.m[i][i] = 1.f;
	return r;
}

static Mat4 mat_rot(int axis, float a)
{
	Mat4 r = mat_identity();
	const float c = cosf(a), s = sinf(a);
	const int i = (axis + 1) % 3, j = (axis + 2) % 3;
	r.m[i][i] = c;
	r.m[i][j] = -s;
	r.m[j][i] = s;
	r.m[j][j] = c;
	return r;
}

static void cube(const Program* lp, const Mat4* viewProj, float x, float y, float z, float size, float ay, float ax, const float colour[4])
{
	const Mat4 ry = mat_rot(1, ay), rx = mat_rot(0, ax);
	const Mat4 rot = mat_mul(&ry, &rx);
	Mat4 model = rot;
	for (int i = 0; i < 3; ++i)
		for (int j = 0; j < 3; ++j)
			model.m[i][j] *= size;
	model.m[0][3] = x;
	model.m[1][3] = y;
	model.m[2][3] = z;
	const Mat4 mvp = mat_mul(viewProj, &model);
	float c[40];
	memcpy(c, mvp.m, sizeof(mvp.m));
	for (int r = 0; r < 3; ++r)
	{
		c[16 + r * 4 + 0] = rot.m[r][0];
		c[16 + r * 4 + 1] = rot.m[r][1];
		c[16 + r * 4 + 2] = rot.m[r][2];
		c[16 + r * 4 + 3] = 0.f;
	}
	const float lx = 0.4f, ly = 0.6f, lz = 0.7f, ln = 1.f / sqrtf(lx * lx + ly * ly + lz * lz);
	const float light[8] = {lx * ln, ly * ln, lz * ln, 0.f, 0.75f, 0.25f, 0.f, 0.f};
	memcpy(c + 28, light, sizeof(light));
	memcpy(c + 36, colour, 4 * sizeof(float));
	uniforms(0, c, 10);
	GX2DrawEx(GX2_PRIMITIVE_MODE_TRIANGLES, 36, 0, 1);
}

static void scene_3d(const Program* lp, const Program* sp, GX2DepthBuffer* depth, uint32_t frame)
{
	GX2SetDepthBuffer(depth);
	GX2SetDepthOnlyControl(TRUE, TRUE, GX2_COMPARE_FUNC_LESS);
	GX2SetCullOnlyControl(GX2_FRONT_FACE_CCW, FALSE, FALSE);
	blend(FALSE);
	use_program(lp);
	GX2SetAttribBuffer(0, 36 * 6 * sizeof(float), 6 * sizeof(float), s_cube);
	// projection: 60 degrees vertical, 16:9, near 1, far 20; the camera 6 units back
	const float n = 1.f, f = 20.f, t = 1.f / tanf(0.5f * 1.0471976f);
	Mat4 proj;
	memset(&proj, 0, sizeof(proj));
	proj.m[0][0] = t / (16.f / 9.f);
	proj.m[1][1] = t;
	proj.m[2][2] = (f + n) / (n - f);
	proj.m[2][3] = 2.f * f * n / (n - f);
	proj.m[3][2] = -1.f;
	Mat4 view = mat_identity();
	view.m[2][3] = -6.f;
	const Mat4 viewProj = mat_mul(&proj, &view);
	const float a = 6.2831853f * (float)(frame % 360) / 360.f;
	static const float teal[4] = {0.2f, 0.8f, 0.75f, 1.f}, coral[4] = {0.95f, 0.45f, 0.35f, 1.f};
	cube(lp, &viewProj, -0.6f, 0.f, 0.f, 1.1f, a, 0.5f * a + 0.3f, teal);
	cube(lp, &viewProj, 0.7f, 0.2f, -0.4f, 0.9f, -1.5f * a, 0.4f, coral);
	// a small panel on top, without depth: the second pair of shaders
	GX2SetDepthOnlyControl(FALSE, FALSE, GX2_COMPARE_FUNC_ALWAYS);
	use_program(sp);
	GX2SetAttribBuffer(0, 6 * 4 * sizeof(float), 4 * sizeof(float), s_quad);
	const float white[4] = {1.f, 1.f, 1.f, 1.f};
	const float uv[4] = {2.f, 1.f, 0.f, 0.f};
	sprite(TV_W - 288.f, 32.f, 256.f, 128.f, white, uv);
}

// ---------------------------------------------------------------- the capture scene

static Program s_indexed, s_blocks, s_cubeMap;
static GX2Texture s_bc1, s_cubeTexture, s_floatTexture;
static GX2ColorBuffer s_float; // 32x32, half floats
static uint16_t* s_indices;	   // the quad's six vertices, last triangle first
static float* s_quadB;		   // the quad again, its texture coordinates' v the other way round
static float* s_block;		   // the uniform block, little-endian as the GPU reads it

static void texture_surface(GX2Texture* t, GX2SurfaceDim dim, uint32_t size, uint32_t depth, uint32_t mips, GX2SurfaceFormat format)
{
	memset(t, 0, sizeof(*t));
	GX2Surface* sf = &t->surface;
	sf->dim = dim;
	sf->width = sf->height = size;
	sf->depth = depth;
	sf->mipLevels = mips;
	sf->format = format;
	sf->aa = GX2_AA_MODE1X;
	sf->use = GX2_SURFACE_USE_TEXTURE;
	sf->tileMode = GX2_TILE_MODE_LINEAR_ALIGNED;
	t->viewNumMips = mips;
	t->viewNumSlices = depth;
	t->compMap = GX2_COMP_MAP(GX2_SQ_SEL_R, GX2_SQ_SEL_G, GX2_SQ_SEL_B, GX2_SQ_SEL_A);
	GX2CalcSurfaceSizeAndAlignment(sf);
	GX2InitTextureRegs(t);
	sf->image = galloc(sf->alignment, sf->imageSize);
	if (sf->mipmapSize)
		sf->mipmaps = galloc(sf->alignment, sf->mipmapSize);
}

static void bc1_blocks(uint8_t* p, uint32_t size, uint16_t c0, uint16_t c1)
{
	// every row of every block: c0, c1, 2/3 c0 + 1/3 c1, 1/3 c0 + 2/3 c1
	const uint8_t block[8] = {(uint8_t)c0, (uint8_t)(c0 >> 8), (uint8_t)c1, (uint8_t)(c1 >> 8), 0xE4, 0xE4, 0xE4, 0xE4};
	for (uint32_t i = 0; i + 8 <= size; i += 8)
		memcpy(p + i, block, 8);
}

static void make_capture_scene(const Program* sprites)
{
	make_indexed_program(&s_indexed, sprites, 0);
	make_indexed_program(&s_blocks, sprites, 1);
	make_cube_map_program(&s_cubeMap, sprites);
	// 64x64, seven mips: white and red, white and green, white and blue, then white and black
	texture_surface(&s_bc1, GX2_SURFACE_DIM_TEXTURE_2D, 64, 1, 7, GX2_SURFACE_FORMAT_UNORM_BC1);
	static const uint16_t second[7] = {0xF800, 0x07E0, 0x001F, 0x0000, 0x0000, 0x0000, 0x0000};
	bc1_blocks((uint8_t*)s_bc1.surface.image, s_bc1.surface.imageSize, 0xFFFF, second[0]);
	for (uint32_t m = 1; m < 7; ++m)
	{
		const uint32_t from = m == 1 ? 0 : s_bc1.surface.mipLevelOffset[m - 1], to = m == 6 ? s_bc1.surface.mipmapSize : s_bc1.surface.mipLevelOffset[m];
		bc1_blocks((uint8_t*)s_bc1.surface.mipmaps + from, to - from, 0xFFFF, second[m]);
	}
	to_gpu(s_bc1.surface.image, s_bc1.surface.imageSize, GX2_INVALIDATE_MODE_CPU_TEXTURE);
	to_gpu(s_bc1.surface.mipmaps, s_bc1.surface.mipmapSize, GX2_INVALIDATE_MODE_CPU_TEXTURE);
	// a cube map of 16x16, each face one colour: (32 x face, 255 - 32 x face, 64, 255)
	texture_surface(&s_cubeTexture, GX2_SURFACE_DIM_TEXTURE_CUBE, 16, 6, 1, GX2_SURFACE_FORMAT_UNORM_R8_G8_B8_A8);
	const uint32_t faceSize = s_cubeTexture.surface.imageSize / 6;
	for (uint32_t i = 0; i + 4 <= s_cubeTexture.surface.imageSize; i += 4)
	{
		uint8_t* t = (uint8_t*)s_cubeTexture.surface.image + i;
		const uint32_t face = i / faceSize;
		t[0] = (uint8_t)(32 * face);
		t[1] = (uint8_t)(255 - 32 * face);
		t[2] = 64;
		t[3] = 255;
	}
	to_gpu(s_cubeTexture.surface.image, s_cubeTexture.surface.imageSize, GX2_INVALIDATE_MODE_CPU_TEXTURE);
	// the half-float target and the texture of the same memory
	memset(&s_float, 0, sizeof(s_float));
	s_float.surface.dim = GX2_SURFACE_DIM_TEXTURE_2D;
	s_float.surface.width = s_float.surface.height = 32;
	s_float.surface.depth = s_float.surface.mipLevels = 1;
	s_float.surface.format = GX2_SURFACE_FORMAT_FLOAT_R16_G16_B16_A16;
	s_float.surface.aa = GX2_AA_MODE1X;
	s_float.surface.use = GX2_SURFACE_USE_TEXTURE_COLOR_BUFFER_TV;
	s_float.surface.tileMode = GX2_TILE_MODE_DEFAULT;
	s_float.viewNumSlices = 1;
	GX2CalcSurfaceSizeAndAlignment(&s_float.surface);
	GX2InitColorBufferRegs(&s_float);
	s_float.surface.image = galloc(s_float.surface.alignment, s_float.surface.imageSize);
	memset(&s_floatTexture, 0, sizeof(s_floatTexture));
	s_floatTexture.surface = s_float.surface;
	s_floatTexture.viewNumMips = s_floatTexture.viewNumSlices = 1;
	s_floatTexture.compMap = GX2_COMP_MAP(GX2_SQ_SEL_R, GX2_SQ_SEL_G, GX2_SQ_SEL_B, GX2_SQ_SEL_A);
	GX2InitTextureRegs(&s_floatTexture);
	static const uint16_t indices[6] = {3, 4, 5, 0, 1, 2};
	s_indices = (uint16_t*)galloc(GX2_INDEX_BUFFER_ALIGNMENT, sizeof(indices));
	memcpy(s_indices, indices, sizeof(indices));
	to_gpu(s_indices, sizeof(indices), GX2_INVALIDATE_MODE_CPU_ATTRIBUTE_BUFFER);
	s_quadB = (float*)galloc(GX2_VERTEX_BUFFER_ALIGNMENT, 6 * 4 * sizeof(float));
	memcpy(s_quadB, s_quad, 6 * 4 * sizeof(float));
	for (int i = 0; i < 6; ++i)
		s_quadB[i * 4 + 3] = 1.f - s_quadB[i * 4 + 3];
	to_gpu(s_quadB, 6 * 4 * sizeof(float), GX2_INVALIDATE_MODE_CPU_ATTRIBUTE_BUFFER);
	const float block[16] = {-0.75f, 0.75f, 1.5f, -1.5f, 0.25f, 0.5f, 0.75f, 1.f, 0.25f, 0.5f, 0.75f, 1.f};
	s_block = (float*)galloc(GX2_UNIFORM_BLOCK_ALIGNMENT, sizeof(block));
	for (int i = 0; i < 16; ++i)
	{
		uint32_t word;
		memcpy(&word, &block[i], 4);
		word = __builtin_bswap32(word);
		memcpy(&s_block[i], &word, 4);
	}
	to_gpu(s_block, sizeof(block), GX2_INVALIDATE_MODE_CPU | GX2_INVALIDATE_MODE_UNIFORM_BLOCK);
}

static void indexed_quad(void)
{
	GX2DrawIndexedEx(GX2_PRIMITIVE_MODE_TRIANGLES, 6, GX2_INDEX_TYPE_U16, s_indices, 0, 1);
}

// Its draws, in order (all cover the screen's middle; no blending; depth off but in draw 7):
//   0, 1  the half-float target: (NaN, 100000, more than a half float holds, -1, 2), then (0.25, 0.5, 0.75, 1)
//   2     BC1 texture x a tint between two uniform registers the vertex indexes: (1, 0.5, 1, 1) and (0.5, 1, 1, 1)
//   3     as 2 with other tints, (0, 1, 0, 1) twice: a further draw of Cemu's same draw sequence
//   4     as 3 with the quad's other vertex buffer and tints (0, 0, 1, 1) and (0, 0, 0.5, 1): the same sequence
//   5     the cube map in the direction (0.1, -1, 0.2): face 3 (-y)
//   6     BC1 texture x (0.25, 0.5, 0.75, 1) from a uniform block
//   7     the half-float target as a texture x (1, 1, 1, 1), with the depth test (less) and depth written
//   8     as 7 at the same depth, tinted black: the test fails, nothing is drawn
//   9, 10 the 2d scene's texture x black, twice, without depth: the second changes no texel
// then the frame's bars.
static void scene_capture(const Program* sprites, GX2ColorBuffer* colour, GX2DepthBuffer* depth)
{
	const float nan = __builtin_nanf("");
	const float all[4] = {-1.f, 1.f, 2.f, -2.f}, middle[4] = {-0.75f, 0.75f, 1.5f, -1.5f};
	blend(FALSE);
	GX2SetAttribBuffer(0, 6 * 4 * sizeof(float), 4 * sizeof(float), s_quad);
	GX2SetColorBuffer(&s_float, GX2_RENDER_TARGET_0);
	GX2SetViewport(0.f, 0.f, 32.f, 32.f, 0.f, 1.f);
	GX2SetScissor(0, 0, 32, 32);
	use_program(sprites);
	const float bad[12] = {all[0], all[1], all[2], all[3], nan, 100000.f, -1.f, 2.f, 0.f, 0.f, 0.5f / 64.f, 0.5f / 64.f};
	uniforms(0, bad, 3);
	GX2DrawEx(GX2_PRIMITIVE_MODE_TRIANGLES, 6, 0, 1);
	const float good[12] = {all[0], all[1], all[2], all[3], 0.25f, 0.5f, 0.75f, 1.f, 0.f, 0.f, 0.5f / 64.f, 0.5f / 64.f};
	uniforms(0, good, 3);
	GX2DrawEx(GX2_PRIMITIVE_MODE_TRIANGLES, 6, 0, 1);

	GX2SetColorBuffer(colour, GX2_RENDER_TARGET_0);
	GX2SetDepthBuffer(depth);
	GX2SetViewport(0.f, 0.f, (float)TV_W, (float)TV_H, 0.f, 1.f);
	GX2SetScissor(0, 0, TV_W, TV_H);
	use_program(&s_indexed);
	GX2SetPixelTexture(&s_bc1, 0);
	float c[12] = {middle[0], middle[1], middle[2], middle[3], 1.f, 0.5f, 1.f, 1.f, 0.5f, 1.f, 1.f, 1.f};
	uniforms(0, c, 3);
	indexed_quad();
	const float green[8] = {0.f, 1.f, 0.f, 1.f, 0.f, 1.f, 0.f, 1.f};
	uniforms(1, green, 2);
	indexed_quad();
	const float blue[8] = {0.f, 0.f, 1.f, 1.f, 0.f, 0.f, 0.5f, 1.f};
	uniforms(1, blue, 2);
	GX2SetAttribBuffer(0, 6 * 4 * sizeof(float), 4 * sizeof(float), s_quadB);
	indexed_quad();

	GX2SetAttribBuffer(0, 6 * 4 * sizeof(float), 4 * sizeof(float), s_quad);
	use_program(&s_cubeMap);
	GX2SetPixelTexture(&s_cubeTexture, 0);
	const float cube[12] = {middle[0], middle[1], middle[2], middle[3], 0.1f, -1.f, 0.2f, 1.f, 1.f, 1.f, 0.f, 0.f};
	uniforms(0, cube, 3);
	indexed_quad();

	GX2SetShaderModeEx(GX2_SHADER_MODE_UNIFORM_BLOCK, 48, 64, 0, 0, 200, 192);
	use_program(&s_blocks);
	GX2SetPixelTexture(&s_bc1, 0);
	GX2SetVertexUniformBlock(0, 16 * sizeof(float), s_block);
	indexed_quad();
	GX2SetShaderModeEx(GX2_SHADER_MODE_UNIFORM_REGISTER, 48, 64, 0, 0, 200, 192);

	GX2Invalidate(GX2_INVALIDATE_MODE_COLOR_BUFFER | GX2_INVALIDATE_MODE_TEXTURE, s_float.surface.image, s_float.surface.imageSize);
	use_program(sprites);
	GX2SetPixelTexture(&s_floatTexture, 0);
	GX2SetDepthOnlyControl(TRUE, TRUE, GX2_COMPARE_FUNC_LESS);
	float f[12] = {middle[0], middle[1], middle[2], middle[3], 1.f, 1.f, 1.f, 1.f, 1.f, 1.f, 0.f, 0.f};
	uniforms(0, f, 3);
	indexed_quad();
	f[4] = f[5] = f[6] = 0.f;
	uniforms(0, f, 3);
	indexed_quad();
	GX2SetDepthOnlyControl(FALSE, FALSE, GX2_COMPARE_FUNC_ALWAYS);
	GX2SetPixelTexture(&s_texture, 0);
	for (int i = 0; i < 2; ++i)
	{
		uniforms(0, f, 3);
		indexed_quad();
	}
}

static const uint8_t* readbackLate; // the readback's memory while the result has not come (Full sync at GX2DrawDone() off)

static unsigned readback_matches(const uint8_t* p)
{
	unsigned match = 0;
	for (int i = 0; i < 64; ++i)
		match += p[i * 4] == 0x33 && p[i * 4 + 1] == 0x99 && p[i * 4 + 2] == 0xff && p[i * 4 + 3] == 0x00;
	return match;
}

// "readback=1" (above): one texture readback, its result checked by the CPU
static void readback_check(GX2ContextState* context)
{
	GX2ColorBuffer source;
	memset(&source, 0, sizeof(source));
	source.surface.dim = GX2_SURFACE_DIM_TEXTURE_2D;
	source.surface.width = 8;
	source.surface.height = 8;
	source.surface.depth = 1;
	source.surface.mipLevels = 1;
	source.surface.format = GX2_SURFACE_FORMAT_UNORM_R8_G8_B8_A8;
	source.surface.aa = GX2_AA_MODE1X;
	source.surface.use = GX2_SURFACE_USE_TEXTURE_COLOR_BUFFER_TV;
	source.surface.tileMode = GX2_TILE_MODE_DEFAULT;
	source.viewNumSlices = 1;
	GX2CalcSurfaceSizeAndAlignment(&source.surface);
	GX2InitColorBufferRegs(&source);
	source.surface.image = galloc(source.surface.alignment, source.surface.imageSize);
	to_gpu(source.surface.image, source.surface.imageSize, GX2_INVALIDATE_MODE_COLOR_BUFFER);

	GX2Surface target = source.surface;
	target.use = GX2_SURFACE_USE_TEXTURE;
	target.tileMode = GX2_TILE_MODE_TILED_1D_THIN1;
	GX2CalcSurfaceSizeAndAlignment(&target);
	target.image = galloc(target.alignment, target.imageSize);
	to_gpu(target.image, target.imageSize, GX2_INVALIDATE_MODE_CPU_TEXTURE);

	GX2ClearColor(&source, 0.2f, 0.6f, 1.f, 0.f);
	GX2SetContextState(context);
	GX2CopySurface(&source.surface, 0, 0, &target, 0, 0);
	GX2DrawDone();
	DCInvalidateRange(target.image, target.imageSize);

	// 8x8 texels of 4 bytes: one 1D tile, the first 256 bytes of the surface whatever their order in it
	const uint8_t* p = (const uint8_t*)target.image;
	const unsigned match = readback_matches(p);
	if (match != 64)
		readbackLate = p;
	OSReport("gfx: readback: %u of 64 texels 33 99 ff 00 (first: %02x %02x %02x %02x; surface %u bytes)\n", match, p[0], p[1], p[2], p[3],
			 (unsigned)target.imageSize);
}

// Eight draws over the whole screen, no blending: the colour is the pixel shader's input of semantic 7, which
// the vertex shader (semantics 0 and 1) does not export, with each default value in turn:
//   0..3  triangles: (0, 0, 0, 0), (0, 0, 0, 1), (1, 1, 1, 0), (1, 1, 1, 1)
//   4..7  the same as rectangles, which Cemu draws with a geometry shader of its own
static Program s_defaults[4];

static void make_defaults_scene(const Program* sprites)
{
	for (uint32_t i = 0; i < 4; ++i)
	{
		s_defaults[i] = *sprites;
		LaProgram p = {program_words(2), 0};
		la_cf_export(&p, 0, 1, 1, LA_EXP_PIXEL, 0, 0);
		la_slot(&p, 1, 0, 0);
		finish_ps(&s_defaults[i].ps, &p, 1, 1);
		s_defaults[i].ps.regs.spi_ps_input_cntls[0] = 7 | (i << 8);
	}
}

static void scene_defaults(void)
{
	blend(FALSE);
	GX2SetAttribBuffer(0, 6 * 4 * sizeof(float), 4 * sizeof(float), s_quad);
	const float c[12] = {-1.f, 1.f, 2.f, -2.f, 0.5f, 0.5f, 0.5f, 0.5f, 1.f, 1.f, 0.f, 0.f};
	for (int i = 0; i < 8; ++i)
	{
		use_program(&s_defaults[i & 3]);
		uniforms(0, c, 3);
		GX2DrawEx(i < 4 ? GX2_PRIMITIVE_MODE_TRIANGLES : GX2_PRIMITIVE_MODE_RECTS, i < 4 ? 6 : 3, 0, 1);
	}
}

// The depth buffer read as a texture (x of it, its depth) in every way games do:
//   a cube, whose depth is written; the depth drawn at the top right without a depth test (a read after the write);
//   a half-transparent panel over the left half, tested against the depth it also reads and not written (soft particles);
//   a second cube that cuts through the first (a write after the reads); the depth again below the first picture of it;
//   with `loop`, a panel at the bottom right that writes the depth of its own place and reads that of another.
// The pictures of the depth are drawn with s_depthSprites: the sprite program's shaders, its vertices the other way round
// in memory (texture coordinate, then position), so that one vertex shader is used with two vertex layouts.
static Program s_depthSprites;
static float* s_quadSwapped;
static GX2Texture s_depthTexture;

static void make_depth_scene(const Program* sprites, const GX2DepthBuffer* depth)
{
	memset(&s_depthTexture, 0, sizeof(s_depthTexture));
	s_depthTexture.surface = depth->surface;
	s_depthTexture.surface.use = (GX2SurfaceUse)(GX2_SURFACE_USE_DEPTH_BUFFER | GX2_SURFACE_USE_TEXTURE);
	s_depthTexture.viewNumMips = s_depthTexture.viewNumSlices = 1;
	s_depthTexture.compMap = GX2_COMP_MAP(GX2_SQ_SEL_R, GX2_SQ_SEL_R, GX2_SQ_SEL_R, GX2_SQ_SEL_1);
	GX2InitTextureRegs(&s_depthTexture);
	s_depthSprites = *sprites;
	GX2AttribStream st[2];
	stream(&st[0], 0, 8, GX2_ATTRIB_FORMAT_FLOAT_32_32, GX2_SEL_MASK(GX2_SQ_SEL_X, GX2_SQ_SEL_Y, GX2_SQ_SEL_0, GX2_SQ_SEL_1));
	stream(&st[1], 1, 0, GX2_ATTRIB_FORMAT_FLOAT_32_32, GX2_SEL_MASK(GX2_SQ_SEL_X, GX2_SQ_SEL_Y, GX2_SQ_SEL_0, GX2_SQ_SEL_1));
	make_fetch(&s_depthSprites.fs, st, 2);
	s_quadSwapped = (float*)galloc(GX2_VERTEX_BUFFER_ALIGNMENT, 6 * 4 * sizeof(float));
	for (int i = 0; i < 6 * 4; ++i)
		s_quadSwapped[i] = s_quad[i ^ 2];
	to_gpu(s_quadSwapped, 6 * 4 * sizeof(float), GX2_INVALIDATE_MODE_CPU_ATTRIBUTE_BUFFER);
}

static void read_depth_next(GX2DepthBuffer* depth)
{
	GX2Invalidate(GX2_INVALIDATE_MODE_DEPTH_BUFFER | GX2_INVALIDATE_MODE_TEXTURE, depth->surface.image, depth->surface.imageSize);
	GX2SetPixelTexture(&s_depthTexture, 0);
}

static void show_depth(GX2DepthBuffer* depth, float x, float y)
{
	const float white[4] = {1.f, 1.f, 1.f, 1.f}, whole[4] = {1.f, 1.f, 0.f, 0.f};
	GX2SetDepthOnlyControl(FALSE, FALSE, GX2_COMPARE_FUNC_ALWAYS);
	read_depth_next(depth);
	use_program(&s_depthSprites);
	GX2SetAttribBuffer(0, 6 * 4 * sizeof(float), 4 * sizeof(float), s_quadSwapped);
	sprite(x, y, 256.f, 144.f, white, whole);
}

static void depth_cube(const Program* lp, float x, float z, float size, float a, const float colour[4])
{
	// near 4, far 9: the depths are far apart, and seen in the pictures of them
	const float n = 4.f, f = 9.f, t = 1.f / tanf(0.5f * 1.0471976f);
	Mat4 proj;
	memset(&proj, 0, sizeof(proj));
	proj.m[0][0] = t / (16.f / 9.f);
	proj.m[1][1] = t;
	proj.m[2][2] = (f + n) / (n - f);
	proj.m[2][3] = 2.f * f * n / (n - f);
	proj.m[3][2] = -1.f;
	proj.m[2][3] -= 6.f * proj.m[2][2];
	proj.m[3][3] = 6.f; // the camera 6 units back
	GX2SetDepthOnlyControl(TRUE, TRUE, GX2_COMPARE_FUNC_LESS);
	use_program(lp);
	GX2SetAttribBuffer(0, 36 * 6 * sizeof(float), 6 * sizeof(float), s_cube);
	cube(lp, &proj, x, 0.f, z, size, a, 0.5f * a + 0.3f, colour);
}

static void scene_depth(const Program* lp, const Program* sp, GX2DepthBuffer* depth, uint32_t frame, int loop)
{
	const float a = 6.2831853f * (float)(frame % 360) / 360.f;
	static const float teal[4] = {0.2f, 0.8f, 0.75f, 1.f}, coral[4] = {0.95f, 0.45f, 0.35f, 1.f}, mist[4] = {0.9f, 0.9f, 1.f, 0.5f};
	static const float whole[4] = {1.f, 1.f, 0.f, 0.f}, corner[4] = {0.1f, 0.1f, 0.f, 0.f};
	GX2SetDepthBuffer(depth);
	blend(FALSE);
	depth_cube(lp, -0.6f, 0.f, 1.1f, a, teal);
	show_depth(depth, TV_W - 288.f, 32.f);
	// sprite() draws at the depth 0.5: the cube cuts through the panel
	GX2SetDepthOnlyControl(TRUE, FALSE, GX2_COMPARE_FUNC_LESS);
	use_program(sp);
	GX2SetAttribBuffer(0, 6 * 4 * sizeof(float), 4 * sizeof(float), s_quad);
	blend(TRUE);
	sprite(0.f, 0.f, TV_W / 2, TV_H, mist, whole);
	blend(FALSE);
	depth_cube(lp, 0.7f, -0.4f, 0.9f, -1.5f * a, coral);
	show_depth(depth, TV_W - 288.f, 208.f);
	if (loop)
	{
		GX2SetDepthOnlyControl(TRUE, TRUE, GX2_COMPARE_FUNC_ALWAYS);
		use_program(sp);
		GX2SetAttribBuffer(0, 6 * 4 * sizeof(float), 4 * sizeof(float), s_quad);
		sprite(TV_W - 288.f, 384.f, 256.f, 144.f, coral, corner);
		show_depth(depth, TV_W - 288.f, 560.f);
	}
	GX2SetDepthOnlyControl(FALSE, FALSE, GX2_COMPARE_FUNC_ALWAYS);
	GX2SetPixelTexture(&s_texture, 0);
	use_program(sp);
	GX2SetAttribBuffer(0, 6 * 4 * sizeof(float), 4 * sizeof(float), s_quad);
}

// The colour buffer's top left, drawn small at the bottom right: at once (a feedback loop), or by way of a second colour
// buffer of its size.
static GX2ColorBuffer s_second;

static void texture_of(GX2Texture* t, const GX2ColorBuffer* c, GX2SurfaceFormat format)
{
	memset(t, 0, sizeof(*t));
	t->surface = c->surface;
	t->surface.format = format;
	t->viewNumMips = t->viewNumSlices = 1;
	t->compMap = GX2_COMP_MAP(GX2_SQ_SEL_R, GX2_SQ_SEL_G, GX2_SQ_SEL_B, GX2_SQ_SEL_1);
	GX2InitTextureRegs(t);
}

static void read_target_next(GX2Texture* t, const GX2ColorBuffer* c, GX2SurfaceFormat format)
{
	GX2Invalidate(GX2_INVALIDATE_MODE_COLOR_BUFFER | GX2_INVALIDATE_MODE_TEXTURE, c->surface.image, c->surface.imageSize);
	texture_of(t, c, format);
	GX2SetPixelTexture(t, 0);
}

static void read_target(const Program* sp, GX2ColorBuffer* colour, int how)
{
	static const float white[4] = {1.f, 1.f, 1.f, 1.f}, whole[4] = {1.f, 1.f, 0.f, 0.f}, part[4] = {0.5f, 0.5f, 0.f, 0.f};
	static GX2Texture texture;
	GX2SetDepthOnlyControl(FALSE, FALSE, GX2_COMPARE_FUNC_ALWAYS);
	blend(FALSE);
	use_program(sp);
	GX2SetAttribBuffer(0, 6 * 4 * sizeof(float), 4 * sizeof(float), s_quad);
	if (how == 3)
	{
		if (!s_second.surface.image)
		{
			s_second = *colour;
			s_second.surface.image = galloc(colour->surface.alignment, colour->surface.imageSize);
		}
		read_target_next(&texture, colour, GX2_SURFACE_FORMAT_SRGB_R8_G8_B8_A8);
		GX2SetColorBuffer(&s_second, GX2_RENDER_TARGET_0);
		sprite(0.f, 0.f, TV_W, TV_H, white, whole);
		read_target_next(&texture, &s_second, GX2_SURFACE_FORMAT_UNORM_R8_G8_B8_A8);
		GX2SetColorBuffer(colour, GX2_RENDER_TARGET_0);
	}
	else
		read_target_next(&texture, colour, how == 2 ? GX2_SURFACE_FORMAT_SNORM_R8_G8_B8_A8 : GX2_SURFACE_FORMAT_UNORM_R8_G8_B8_A8);
	sprite(TV_W - 352.f, TV_H - 228.f, 320.f, 180.f, white, part);
	GX2SetPixelTexture(&s_texture, 0);
}

// "strips=1" (above)
#define STRIPS_W 320
#define STRIPS_H 192
static void scene_strips(const Program* sp, GX2ColorBuffer* colour)
{
	static const float whole[4] = {1.f, 1.f, 0.f, 0.f}, white[4] = {1.f, 1.f, 1.f, 1.f};
	static GX2ColorBuffer small;
	static GX2Texture texture;
	if (!small.surface.image)
	{
		small = *colour;
		small.surface.width = STRIPS_W;
		small.surface.height = STRIPS_H;
		small.surface.format = GX2_SURFACE_FORMAT_FLOAT_R16_G16_B16_A16;
		small.surface.swizzle = 0;
		GX2CalcSurfaceSizeAndAlignment(&small.surface);
		GX2InitColorBufferRegs(&small);
		small.surface.image = galloc(small.surface.alignment, small.surface.imageSize);
		to_gpu(small.surface.image, small.surface.imageSize, GX2_INVALIDATE_MODE_COLOR_BUFFER);
	}
	blend(FALSE);
	use_program(sp);
	GX2SetAttribBuffer(0, 6 * 4 * sizeof(float), 4 * sizeof(float), s_quad);
	GX2SetColorBuffer(&small, GX2_RENDER_TARGET_0);
	GX2SetViewport(0.f, 0.f, STRIPS_W, STRIPS_H, 0.f, 1.f);
	for (uint32_t i = 0; i < 4; ++i)
	{
		static const uint32_t bottom[4] = {STRIPS_H, 0, STRIPS_H * 2 / 3, STRIPS_H / 3};
		const float tint[4] = {i == 0, i == 2, i == 3, 1.f};
		GX2SetScissor(0, 0, STRIPS_W, bottom[i]);
		sprite(0.f, 0.f, s_viewW, s_viewH, tint, kWhiteTexel);
	}
	GX2SetColorBuffer(colour, GX2_RENDER_TARGET_0);
	GX2SetViewport(0.f, 0.f, (float)TV_W, (float)TV_H, 0.f, 1.f);
	GX2SetScissor(0, 0, TV_W, TV_H);
	GX2Invalidate(GX2_INVALIDATE_MODE_COLOR_BUFFER | GX2_INVALIDATE_MODE_TEXTURE, small.surface.image, small.surface.imageSize);
	texture_of(&texture, &small, GX2_SURFACE_FORMAT_FLOAT_R16_G16_B16_A16);
	GX2SetPixelTexture(&texture, 0);
	sprite(16.f, 16.f, STRIPS_W, STRIPS_H, white, whole);
	GX2SetPixelTexture(&s_texture, 0);
}

static void controller_connected(WPADChan channel, WPADError status)
{
}
static void extension_connected(WPADChan channel, WPADExtensionType type)
{
}

// ---------------------------------------------------------------- read=N

#define READ_BLOCK (256 * 1024)
static OSThread s_reader __attribute__((aligned(16)));

static int read_on(int rate, void* argv)
{
	(void)argv;
	static FSClient client;
	static FSCmdBlock block;
	FSFileHandle file;
	uint8_t* data = (uint8_t*)memalign(0x40, READ_BLOCK);
	FSInit();
	FSAddClient(&client, FS_ERROR_FLAG_ALL);
	FSInitCmdBlock(&block);
	if (FSOpenFile(&client, &block, "/vol/content/stream.bin", "r", &file, FS_ERROR_FLAG_ALL) != FS_STATUS_OK)
	{
		OSReport("gfx: read: no stream.bin\n");
		return 0;
	}
	const OSTime pace = OSMicrosecondsToTicks(1000000ll * READ_BLOCK / (rate * 1024ll * 1024ll));
	OSTime next = OSGetTime(), since = next, longest = 0;
	uint32_t blocks = 0, expected = 0, wrong = 0;
	for (;;)
	{
		const OSTime from = OSGetTime();
		const int got = FSReadFile(&client, &block, data, 1, READ_BLOCK, file, 0, FS_ERROR_FLAG_ALL);
		const OSTime now = OSGetTime();
		if (got < READ_BLOCK)
		{
			FSSetPosFile(&client, &block, file, 0, FS_ERROR_FLAG_ALL);
			expected = 0;
			continue;
		}
		if (*(uint32_t*)data != expected++) // each block starts with its number
			wrong++;
		blocks++;
		if (now - from > longest)
			longest = now - from;
		if (now - since > (OSTime)OSSecondsToTicks(5))
		{
			OSReport("gfx: read %u KiB in %u ms, a block at most %u us, %u wrong\n", (unsigned)(blocks * (READ_BLOCK / 1024)), (unsigned)OSTicksToMilliseconds(now - since),
					 (unsigned)OSTicksToMicroseconds(longest), (unsigned)wrong);
			since = now;
			longest = 0;
			blocks = 0;
		}
		next += pace;
		if (next > now)
			OSSleepTicks(next - now);
		else if (now - next > (OSTime)OSSecondsToTicks(1))
			next = now; // behind: the rest of a second is not caught up
	}
	return 0;
}

static void start_reader(int rate)
{
	uint8_t* stack = (uint8_t*)memalign(16, 0x8000);
	OSCreateThread(&s_reader, read_on, rate, NULL, stack + 0x8000, 0x8000, 18, OS_THREAD_ATTRIB_AFFINITY_CPU2);
	OSResumeThread(&s_reader);
}

// "volume=1": copies whose target is a 3D and a 1D texture that no draw has used yet, as games make their color tables.
// Five sprites of 80x80 at the top left: the 3D texture's slices, then the 1D texture.
static const float kVolumeColors[5][4] = {{1.f, 0.f, 0.f, 1.f}, {0.f, 1.f, 0.f, 1.f}, {0.f, 0.f, 1.f, 1.f}, {1.f, 1.f, 0.f, 1.f}, {0.f, 1.f, 1.f, 1.f}};
static Program s_volumeProgram;
static GX2Texture s_volume, s_line;

// ---------------------------------------------------------------- drawn once ("kept=1")
// What only the GPU has: a colour buffer with three levels, one of floats, one of two slices (drawn into, not shown), a
// depth buffer, and one with a stencil (cleared, not shown).
static GX2ColorBuffer s_keptLevels, s_keptFloats, s_keptSlices;
static GX2DepthBuffer s_keptDepth, s_keptStencil;

static void kept_colour(GX2ColorBuffer* c, uint32_t w, uint32_t h, uint32_t depth, uint32_t mips, GX2SurfaceFormat format)
{
	memset(c, 0, sizeof(*c));
	c->surface.dim = depth > 1 ? GX2_SURFACE_DIM_TEXTURE_2D_ARRAY : GX2_SURFACE_DIM_TEXTURE_2D;
	c->surface.width = w;
	c->surface.height = h;
	c->surface.depth = depth;
	c->surface.mipLevels = mips;
	c->surface.format = format;
	c->surface.aa = GX2_AA_MODE1X;
	c->surface.use = GX2_SURFACE_USE_TEXTURE_COLOR_BUFFER_TV;
	c->surface.tileMode = GX2_TILE_MODE_DEFAULT;
	c->viewNumSlices = 1;
	GX2CalcSurfaceSizeAndAlignment(&c->surface);
	c->surface.image = galloc(c->surface.alignment, c->surface.imageSize);
	if (mips > 1)
		c->surface.mipmaps = galloc(c->surface.alignment, c->surface.mipmapSize);
	GX2InitColorBufferRegs(c);
}

static void kept_depth(GX2DepthBuffer* d, uint32_t w, uint32_t h, GX2SurfaceFormat format)
{
	memset(d, 0, sizeof(*d));
	d->surface.dim = GX2_SURFACE_DIM_TEXTURE_2D;
	d->surface.width = w;
	d->surface.height = h;
	d->surface.depth = d->surface.mipLevels = d->viewNumSlices = 1;
	d->surface.format = format;
	d->surface.aa = GX2_AA_MODE1X;
	d->surface.use = (GX2SurfaceUse)(GX2_SURFACE_USE_DEPTH_BUFFER | GX2_SURFACE_USE_TEXTURE);
	d->surface.tileMode = GX2_TILE_MODE_DEFAULT;
	GX2CalcSurfaceSizeAndAlignment(&d->surface);
	d->surface.image = galloc(d->surface.alignment, d->surface.imageSize);
	GX2InitDepthBufferRegs(d);
}

static void kept_draw(const Program* sp, GX2ColorBuffer* to, uint32_t mip, uint32_t slice, const float tint[4], float cells)
{
	static const float part[4] = {0.3f, 0.9f, 1.7f, 1.f};
	const float uv[4] = {cells, cells, 0.f, 0.f};
	const uint32_t w = to->surface.width >> mip, h = to->surface.height >> mip;
	to->viewMip = mip;
	to->viewFirstSlice = slice;
	GX2InitColorBufferRegs(to);
	GX2SetColorBuffer(to, GX2_RENDER_TARGET_0);
	GX2SetViewport(0.f, 0.f, (float)w, (float)h, 0.f, 1.f);
	GX2SetScissor(0, 0, w, h);
	use_program(sp);
	GX2SetAttribBuffer(0, 6 * 4 * sizeof(float), 4 * sizeof(float), s_quad);
	sprite(0.f, 0.f, s_viewW, s_viewH, tint, uv);
	sprite(s_viewW / 4.f, s_viewH / 4.f, s_viewW / 3.f, s_viewH / 2.f, part, kWhiteTexel);
}

static void kept_make(const Program* sp, GX2ContextState* context)
{
	static const float tints[3][4] = {{0.4f, 1.f, 0.7f, 1.f}, {1.f, 0.5f, 0.9f, 1.f}, {0.6f, 0.7f, 1.f, 1.f}};
	kept_colour(&s_keptLevels, 256, 128, 1, 3, GX2_SURFACE_FORMAT_UNORM_R8_G8_B8_A8);
	kept_colour(&s_keptFloats, 320, 192, 1, 1, GX2_SURFACE_FORMAT_FLOAT_R16_G16_B16_A16);
	kept_colour(&s_keptSlices, 128, 128, 2, 1, GX2_SURFACE_FORMAT_FLOAT_R11_G11_B10);
	kept_depth(&s_keptDepth, 256, 128, GX2_SURFACE_FORMAT_FLOAT_R32);
	kept_depth(&s_keptStencil, 128, 128, GX2_SURFACE_FORMAT_FLOAT_D24_S8);
	GX2ClearDepthStencilEx(&s_keptDepth, 0.2f, 0, GX2_CLEAR_FLAGS_DEPTH);
	GX2ClearDepthStencilEx(&s_keptStencil, 0.7f, 0x5A, (GX2ClearFlags)(GX2_CLEAR_FLAGS_DEPTH | GX2_CLEAR_FLAGS_STENCIL));
	GX2SetContextState(context);
	GX2SetShaderModeEx(GX2_SHADER_MODE_UNIFORM_REGISTER, 48, 64, 0, 0, 200, 192);
	GX2SetPixelTexture(&s_texture, 0);
	GX2SetPixelSampler(&s_sampler, 0);
	GX2SetDepthOnlyControl(FALSE, FALSE, GX2_COMPARE_FUNC_ALWAYS);
	GX2SetCullOnlyControl(GX2_FRONT_FACE_CCW, FALSE, FALSE);
	blend(FALSE);
	for (uint32_t mip = 0; mip < 3; ++mip)
		kept_draw(sp, &s_keptLevels, mip, 0, tints[mip], 2.f);
	kept_draw(sp, &s_keptFloats, 0, 0, tints[1], 3.f);
	for (uint32_t slice = 0; slice < 2; ++slice)
		kept_draw(sp, &s_keptSlices, 0, slice, tints[slice], 1.f + slice);
	// a square at the depth 0.5
	GX2SetDepthBuffer(&s_keptDepth);
	GX2SetViewport(0.f, 0.f, 256.f, 128.f, 0.f, 1.f);
	GX2SetScissor(0, 0, 256, 128);
	GX2SetColorBuffer(&s_keptFloats, GX2_RENDER_TARGET_0); // (at least as large)
	GX2SetDepthOnlyControl(TRUE, TRUE, GX2_COMPARE_FUNC_ALWAYS);
	sprite(s_viewW / 2.f, s_viewH / 4.f, s_viewW / 3.f, s_viewH / 2.f, tints[2], kWhiteTexel);
	GX2SetDepthOnlyControl(FALSE, FALSE, GX2_COMPARE_FUNC_ALWAYS);
	GX2Invalidate((GX2InvalidateMode)(GX2_INVALIDATE_MODE_COLOR_BUFFER | GX2_INVALIDATE_MODE_DEPTH_BUFFER | GX2_INVALIDATE_MODE_TEXTURE), NULL, 0xFFFFFFFF);
}

static void kept_show(const Program* sp)
{
	static const float white[4] = {1.f, 1.f, 1.f, 1.f}, whole[4] = {1.f, 1.f, 0.f, 0.f};
	static GX2Texture textures[4];
	for (int i = 0; i < 4; ++i)
	{
		GX2Texture* t = &textures[i];
		if (!t->surface.image)
		{
			t->surface = i < 2 ? s_keptLevels.surface : i == 2 ? s_keptFloats.surface : s_keptDepth.surface;
			t->viewFirstMip = i == 1;
			t->viewNumMips = t->viewNumSlices = 1;
			t->compMap = i == 3 ? GX2_COMP_MAP(GX2_SQ_SEL_R, GX2_SQ_SEL_R, GX2_SQ_SEL_R, GX2_SQ_SEL_1) : GX2_COMP_MAP(GX2_SQ_SEL_R, GX2_SQ_SEL_G, GX2_SQ_SEL_B, GX2_SQ_SEL_1);
			GX2InitTextureRegs(t);
		}
		blend(FALSE);
		use_program(sp);
		GX2SetAttribBuffer(0, 6 * 4 * sizeof(float), 4 * sizeof(float), s_quad);
		GX2SetPixelTexture(t, 0);
		sprite(16.f + 272.f * i, 16.f, 256.f, 128.f, white, whole);
	}
	GX2SetPixelTexture(&s_texture, 0);
}

static void volume_texture(GX2Texture* t, GX2SurfaceDim dim, uint32_t height, uint32_t depth)
{
	memset(t, 0, sizeof(*t));
	t->surface.dim = dim;
	t->surface.width = 16;
	t->surface.height = height;
	t->surface.depth = depth;
	t->surface.mipLevels = 1;
	t->surface.format = GX2_SURFACE_FORMAT_UNORM_R8_G8_B8_A8;
	t->surface.aa = GX2_AA_MODE1X;
	t->surface.use = GX2_SURFACE_USE_TEXTURE;
	t->surface.tileMode = GX2_TILE_MODE_DEFAULT;
	t->viewNumMips = 1;
	t->viewNumSlices = depth;
	t->compMap = GX2_COMP_MAP(GX2_SQ_SEL_R, GX2_SQ_SEL_G, GX2_SQ_SEL_B, GX2_SQ_SEL_A);
	GX2CalcSurfaceSizeAndAlignment(&t->surface);
	GX2InitTextureRegs(t);
	t->surface.image = galloc(t->surface.alignment, t->surface.imageSize);
	to_gpu(t->surface.image, t->surface.imageSize, GX2_INVALIDATE_MODE_CPU_TEXTURE);
}

static void volume_copies(const Program* sprites, GX2ContextState* context)
{
	s_volumeProgram = *sprites;
	LaProgram p = {program_words(16), 0};
	la_cf_alu(&p, 0, 4, 1);
	la_cf_tex(&p, 1, 8, 1);
	la_cf_export(&p, 2, 1, 1, LA_EXP_PIXEL, 0, 2);
	la_op2(&p, 4, LA_OP2_MOV, 0, LA_Z, 1, la_src(LA_GPR(1), LA_X), la_src(LA_ZERO, LA_X), 1); // the slice: the tint's red
	la_tex_sample_face(&p, 8, 2, 0, 0, 0, 1);
	p.words[8 * 2 + 1] |= la_word(0xFu << 28); // all four coordinates normalized
	finish_ps(&s_volumeProgram.ps, &p, 3, 2);

	volume_texture(&s_volume, GX2_SURFACE_DIM_TEXTURE_3D, 16, 4);
	volume_texture(&s_line, GX2_SURFACE_DIM_TEXTURE_1D, 1, 1);
	for (uint32_t i = 0; i < 5; ++i)
	{
		GX2ColorBuffer from;
		memset(&from, 0, sizeof(from));
		from.surface = s_volume.surface;
		from.surface.dim = GX2_SURFACE_DIM_TEXTURE_2D;
		from.surface.height = i < 4 ? 16 : 1;
		from.surface.depth = 1;
		from.surface.use = GX2_SURFACE_USE_TEXTURE_COLOR_BUFFER_TV;
		from.surface.tileMode = GX2_TILE_MODE_DEFAULT;
		from.viewNumSlices = 1;
		GX2CalcSurfaceSizeAndAlignment(&from.surface);
		GX2InitColorBufferRegs(&from);
		from.surface.image = galloc(from.surface.alignment, from.surface.imageSize);
		to_gpu(from.surface.image, from.surface.imageSize, GX2_INVALIDATE_MODE_COLOR_BUFFER);
		GX2ClearColor(&from, kVolumeColors[i][0], kVolumeColors[i][1], kVolumeColors[i][2], kVolumeColors[i][3]);
		GX2SetContextState(context);
		GX2CopySurface(&from.surface, 0, 0, i < 4 ? &s_volume.surface : &s_line.surface, 0, i < 4 ? i : 0);
	}
	GX2DrawDone();
	OSReport("gfx: volume: five copies made (tile modes %u and %u)\n", (unsigned)s_volume.surface.tileMode, (unsigned)s_line.surface.tileMode);
}

static void volume_draw(void)
{
	static const float whole[4] = {1.f, 1.f, 0.f, 0.f};
	blend(FALSE);
	use_program(&s_volumeProgram);
	GX2SetAttribBuffer(0, 6 * 4 * sizeof(float), 4 * sizeof(float), s_quad);
	for (uint32_t i = 0; i < 5; ++i)
	{
		const float slice[4] = {i < 4 ? (i + 0.5f) / 4.f : 0.f, 0.f, 0.f, 0.f};
		GX2SetPixelTexture(i < 4 ? &s_volume : &s_line, 0);
		sprite(16.f + 96.f * i, 16.f, 80.f, 80.f, slice, whole);
	}
	GX2SetPixelTexture(&s_texture, 0);
}

// ---------------------------------------------------------------- textures that are streamed ("levels=1")
// Each 128x128 and BC1, drawn at its own size, with the sampler kept to the levels that are there:
//   0  no base level and no address for one, level 1 green: green, not what was bound before (red)
//   1  no base level, level 1 not there yet (red), level 2 blue: blue; from frame 12 on level 1 is there, in white: white
//   2  all levels blue; at frame 12 the smaller ones turn yellow, and GX2Invalidate says so with their address: yellow
//   3  the same, but nothing tells the GPU: yellow all the same, a few pictures later

#define LEVELS_TEXTURES 4
static GX2Texture s_levels[LEVELS_TEXTURES], s_levelsRed;
static GX2Sampler s_levelsFrom[3];

static void one_color(uint8_t* p, uint32_t size, uint16_t color)
{
	const uint8_t block[8] = {(uint8_t)color, (uint8_t)(color >> 8), 0, 0, 0, 0, 0, 0};
	for (uint32_t i = 0; i + 8 <= size; i += 8)
		memcpy(p + i, block, 8);
}

static void level_fill(GX2Texture* t, uint32_t level, uint16_t color)
{
	const GX2Surface* sf = &t->surface;
	if (level == 0)
	{
		one_color((uint8_t*)sf->image, sf->imageSize, color);
		DCFlushRange(sf->image, sf->imageSize);
		return;
	}
	const uint32_t from = level == 1 ? 0 : sf->mipLevelOffset[level - 1], to = level + 1 == sf->mipLevels ? sf->mipmapSize : sf->mipLevelOffset[level];
	one_color((uint8_t*)sf->mipmaps + from, to - from, color);
	DCFlushRange((uint8_t*)sf->mipmaps + from, to - from);
}

static void levels_make(void)
{
	static const uint16_t first[LEVELS_TEXTURES][3] = {{0xF800, 0x07E0, 0x07E0}, {0xF800, 0xF800, 0x001F}, {0x001F, 0x001F, 0x001F}, {0x001F, 0x001F, 0x001F}};
	for (int i = 0; i <= LEVELS_TEXTURES; ++i)
	{
		GX2Texture* t = i < LEVELS_TEXTURES ? &s_levels[i] : &s_levelsRed;
		texture_surface(t, GX2_SURFACE_DIM_TEXTURE_2D, 128, 1, 6, GX2_SURFACE_FORMAT_UNORM_BC1);
		for (uint32_t level = 0; level < 6; ++level)
			level_fill(t, level, i < LEVELS_TEXTURES ? first[i][level < 2 ? level : 2] : 0xF800);
		GX2Invalidate(GX2_INVALIDATE_MODE_CPU_TEXTURE, t->surface.image, t->surface.imageSize);
		GX2Invalidate(GX2_INVALIDATE_MODE_CPU_TEXTURE, t->surface.mipmaps, t->surface.mipmapSize);
	}
	s_levels[0].surface.image = s_levels[1].surface.image = NULL;
	for (int i = 0; i < 3; ++i)
	{
		GX2InitSampler(&s_levelsFrom[i], GX2_TEX_CLAMP_MODE_WRAP, GX2_TEX_XY_FILTER_MODE_LINEAR);
		GX2InitSamplerZMFilter(&s_levelsFrom[i], GX2_TEX_Z_FILTER_MODE_POINT, GX2_TEX_MIP_FILTER_MODE_LINEAR);
		GX2InitSamplerLOD(&s_levelsFrom[i], (float)i, 13.f, 0.f);
	}
}

static void levels_draw(const Program* sp, uint32_t frame)
{
	static const float whole[4] = {1.f, 1.f, 0.f, 0.f}, white[4] = {1.f, 1.f, 1.f, 1.f};
	if (frame == 12)
	{
		GX2DrawDone();
		level_fill(&s_levels[1], 1, 0xFFFF);
		for (uint32_t level = 1; level < 6; ++level)
		{
			level_fill(&s_levels[2], level, 0xFFE0);
			level_fill(&s_levels[3], level, 0xFFE0);
		}
		GX2Invalidate(GX2_INVALIDATE_MODE_CPU_TEXTURE, s_levels[2].surface.mipmaps, s_levels[2].surface.mipmapSize);
	}
	blend(FALSE);
	use_program(sp);
	GX2SetAttribBuffer(0, 6 * 4 * sizeof(float), 4 * sizeof(float), s_quad);
	for (uint32_t i = 0; i < LEVELS_TEXTURES; ++i)
	{
		GX2SetPixelTexture(&s_levelsRed, 0);
		GX2SetPixelSampler(&s_levelsFrom[1], 0);
		sprite(16.f + 144.f * i, 160.f, 128.f, 32.f, white, whole);
		GX2SetPixelTexture(&s_levels[i], 0);
		GX2SetPixelSampler(&s_levelsFrom[i == 1 && frame < 12 ? 2 : 1], 0);
		sprite(16.f + 144.f * i, 16.f, 128.f, 128.f, white, whole);
	}
	GX2SetPixelTexture(&s_texture, 0);
	GX2SetPixelSampler(&s_sampler, 0);
}

// ---------------------------------------------------------------- memory that is used again ("moved=1")
// A game that streams its textures moves the levels it has to new memory with the GPU (GX2CopySurface, as blocks of
// 64 bits), and the CPU puts the larger level that comes from the disc there. The memory had another texture before. Each is
// 512x512, BC1: its base level is drawn above, its level 1 below. From frame 12 on all of it is green; what was there before is red.
//   0  the GPU copied red to where the base level is; then the CPU wrote all of a new texture there
//   1  a texture was drawn there in red; the CPU writes the base level, then the GPU copies level 1
//   2  the same, but the GPU copies level 1 and it is drawn with the red base level; the CPU writes the base level at frame 12
//   3  the GPU copied red there, and a texture was drawn with it; the CPU writes green there, and the GPU copies that to a new place
//   4  the GPU copied red there, and a texture of one level was drawn with it; the CPU writes a new texture of two levels there

#define MOVED 5
static GX2Texture s_moved[MOVED], s_movedFrom[2]; // red, green
static GX2Surface s_movedPlace;
static GX2Sampler s_movedLevel[2];

static void moved_surface(GX2Texture* t, uint32_t size, uint32_t mips, GX2SurfaceFormat format, int memory)
{
	memset(t, 0, sizeof(*t));
	GX2Surface* sf = &t->surface;
	sf->dim = GX2_SURFACE_DIM_TEXTURE_2D;
	sf->width = sf->height = size;
	sf->depth = 1;
	sf->mipLevels = mips;
	sf->format = format;
	sf->aa = GX2_AA_MODE1X;
	sf->use = GX2_SURFACE_USE_TEXTURE;
	sf->tileMode = GX2_TILE_MODE_DEFAULT;
	t->viewNumMips = mips;
	t->viewNumSlices = 1;
	t->compMap = GX2_COMP_MAP(GX2_SQ_SEL_R, GX2_SQ_SEL_G, GX2_SQ_SEL_B, GX2_SQ_SEL_1);
	GX2CalcSurfaceSizeAndAlignment(sf);
	if (memory)
	{
		sf->image = galloc(sf->alignment, sf->imageSize);
		if (sf->mipmapSize)
			sf->mipmaps = galloc(sf->alignment, sf->mipmapSize);
	}
	GX2InitTextureRegs(t);
}

static void moved_write(GX2Texture* t, uint32_t from, uint32_t to, uint16_t color)
{
	for (uint32_t level = from; level < to; ++level)
		level_fill(t, level, color);
	if (from == 0)
		GX2Invalidate(GX2_INVALIDATE_MODE_CPU_TEXTURE, t->surface.image, t->surface.imageSize);
	if (to > 1)
		GX2Invalidate(GX2_INVALIDATE_MODE_CPU_TEXTURE, t->surface.mipmaps, t->surface.mipmapSize);
}

// a level of one texture to the same level of another, or to a place of its size
static void moved_copy(const GX2Texture* from, void* to, uint32_t level)
{
	GX2Texture a, b;
	moved_surface(&a, 128 >> level, 1, GX2_SURFACE_FORMAT_UINT_R32_G32, 0);
	b = a;
	a.surface.image = level ? from->surface.mipmaps : from->surface.image;
	b.surface.image = to;
	GX2CopySurface(&a.surface, 0, 0, &b.surface, 0, 0);
}

static void moved_make(void)
{
	for (int i = 0; i < 2; ++i)
	{
		moved_surface(&s_movedFrom[i], 512, 2, GX2_SURFACE_FORMAT_UNORM_BC1, 1);
		moved_write(&s_movedFrom[i], 0, 2, i ? 0x07E0 : 0xF800);
	}
	for (int i = 0; i < MOVED; ++i)
	{
		moved_surface(&s_moved[i], 512, i == 3 ? 1 : 2, GX2_SURFACE_FORMAT_UNORM_BC1, 1);
		moved_write(&s_moved[i], 0, i == 3 ? 1 : 2, 0xF800);
	}
	for (int i = 0; i < 2; ++i)
	{
		GX2InitSampler(&s_movedLevel[i], GX2_TEX_CLAMP_MODE_WRAP, GX2_TEX_XY_FILTER_MODE_LINEAR);
		GX2InitSamplerZMFilter(&s_movedLevel[i], GX2_TEX_Z_FILTER_MODE_POINT, GX2_TEX_MIP_FILTER_MODE_POINT);
		GX2InitSamplerLOD(&s_movedLevel[i], (float)i, (float)i, 0.f);
	}
	GX2Texture place;
	moved_surface(&place, 512, 1, GX2_SURFACE_FORMAT_UNORM_BC1, 1);
	s_movedPlace = place.surface;
	moved_write(&place, 0, 1, 0x001F);
}

static void moved_draw(const Program* sp, uint32_t frame)
{
	static const float whole[4] = {1.f, 1.f, 0.f, 0.f}, white[4] = {1.f, 1.f, 1.f, 1.f};
	GX2Texture place = s_moved[3];
	place.surface.image = s_movedPlace.image;
	GX2InitTextureRegs(&place);
	if (frame == 4)
	{
		moved_copy(&s_movedFrom[0], s_moved[0].surface.image, 0);
		moved_copy(&s_movedFrom[0], s_movedPlace.image, 0);
		moved_copy(&s_movedFrom[0], s_moved[4].surface.image, 0);
	}
	else if (frame == 8)
		moved_copy(&s_movedFrom[1], s_moved[2].surface.mipmaps, 1);
	else if (frame == 12)
	{
		GX2DrawDone();
		moved_write(&s_moved[0], 0, 2, 0x07E0);
		moved_write(&s_moved[1], 0, 1, 0x07E0);
		moved_copy(&s_movedFrom[1], s_moved[1].surface.mipmaps, 1);
		moved_write(&s_moved[2], 0, 1, 0x07E0);
		moved_write(&place, 0, 1, 0x07E0);
		moved_copy(&place, s_moved[3].surface.image, 0);
		moved_write(&s_moved[4], 0, 2, 0x07E0);
	}
	blend(FALSE);
	use_program(sp);
	GX2SetAttribBuffer(0, 6 * 4 * sizeof(float), 4 * sizeof(float), s_quad);
	// the ones that are copied from are the GPU's too: Cemu copies the others in main memory
	for (int i = 0; i < 2; ++i)
	{
		GX2SetPixelTexture(&s_movedFrom[i], 0);
		GX2SetPixelSampler(&s_movedLevel[0], 0);
		sprite(16.f + 144.f * i, 304.f, 128.f, 32.f, white, whole);
	}
	for (int i = 0; i < MOVED; ++i)
		for (uint32_t level = 0; level < 2; ++level)
		{
			if ((i == 0 && frame < 12) || (i == 3 && (level || frame < 4 || (frame >= 8 && frame < 12))) || (i == 4 && frame < 12 && (level || frame < 4)))
				continue;
			GX2Texture view = i == 3 && frame < 12 ? place : s_moved[i];
			if (i == 4 && frame < 12)
			{
				view.surface.mipLevels = view.viewNumMips = 1;
				GX2InitTextureRegs(&view);
			}
			GX2SetPixelTexture(&view, 0);
			GX2SetPixelSampler(&s_movedLevel[level], 0);
			sprite(16.f + 144.f * i, 16.f + 144.f * level, 128.f, 128.f, white, whole);
		}
	GX2SetPixelTexture(&s_texture, 0);
	GX2SetPixelSampler(&s_sampler, 0);
}

static GX2Texture s_signed;

static void signed_make(void)
{
	texture_surface(&s_signed, GX2_SURFACE_DIM_TEXTURE_2D, 64, 1, 1, GX2_SURFACE_FORMAT_SNORM_R16_G16);
	s_signed.compMap = GX2_COMP_MAP(GX2_SQ_SEL_R, GX2_SQ_SEL_G, GX2_SQ_SEL_0, GX2_SQ_SEL_1);
	GX2InitTextureRegs(&s_signed);
	static const uint16_t left[2] = {0x4000, 0x7FFF}, right[2] = {0xC000, 0x2000};
	for (uint32_t y = 0; y < 64; ++y)
		for (uint32_t x = 0; x < s_signed.surface.pitch; ++x)
			for (int c = 0; c < 2; ++c) // little-endian, as the GPU reads it
				((uint16_t*)s_signed.surface.image)[(y * s_signed.surface.pitch + x) * 2 + c] = __builtin_bswap16(x < 32 ? left[c] : right[c]);
	to_gpu(s_signed.surface.image, s_signed.surface.imageSize, GX2_INVALIDATE_MODE_CPU_TEXTURE);
}

static void signed_draw(const Program* sp)
{
	static const float whole[4] = {1.f, 1.f, 0.f, 0.f}, white[4] = {1.f, 1.f, 1.f, 1.f};
	blend(FALSE);
	use_program(sp);
	GX2SetAttribBuffer(0, 6 * 4 * sizeof(float), 4 * sizeof(float), s_quad);
	GX2SetPixelTexture(&s_signed, 0);
	sprite(16.f, 16.f, 128.f, 128.f, white, whole);
	GX2SetPixelTexture(&s_texture, 0);
}

// ---------------------------------------------------------------- textures of many layers ("arrays=1", "arrays=2")
// One of every kind the loader has a path for: noise in every layer and level, tiled as games store it. A row for
// each texture: some of its layers at levels 0, 1 and 2, and at the smallest. All of it is written anew every eighth
// picture, or every picture with "arrays=2" (driver-recording.py measures that).

#define ARRAYS 7
static GX2Texture s_arrays[ARRAYS + 2];
static const struct { GX2SurfaceDim dim; uint32_t size, depth, mips; GX2SurfaceFormat format; } s_arrayKinds[ARRAYS + 2] = {
	{GX2_SURFACE_DIM_TEXTURE_2D_ARRAY, 256, 48, 9, GX2_SURFACE_FORMAT_UNORM_BC1},
	{GX2_SURFACE_DIM_TEXTURE_2D_ARRAY, 128, 48, 8, GX2_SURFACE_FORMAT_UNORM_BC3},
	{GX2_SURFACE_DIM_TEXTURE_2D_ARRAY, 64, 32, 7, GX2_SURFACE_FORMAT_UNORM_R8_G8_B8_A8},
	{GX2_SURFACE_DIM_TEXTURE_2D_ARRAY, 64, 32, 7, GX2_SURFACE_FORMAT_UNORM_R8},
	{GX2_SURFACE_DIM_TEXTURE_CUBE, 64, 6, 7, GX2_SURFACE_FORMAT_UNORM_BC1},
	{GX2_SURFACE_DIM_TEXTURE_3D, 32, 32, 6, GX2_SURFACE_FORMAT_UNORM_R8_G8_B8_A8},
	{GX2_SURFACE_DIM_TEXTURE_2D_ARRAY, 64, 5, 1, GX2_SURFACE_FORMAT_UNORM_R5_G6_B5},
	// "arrays=3" has these two alone: as large as games have them
	{GX2_SURFACE_DIM_TEXTURE_2D_ARRAY, 1024, 80, 11, GX2_SURFACE_FORMAT_UNORM_BC1},
	{GX2_SURFACE_DIM_TEXTURE_2D_ARRAY, 1024, 80, 11, GX2_SURFACE_FORMAT_UNORM_BC5},
};
static int s_arraysFrom = 0, s_arraysTo = ARRAYS;

static void noise(void* to, uint32_t size, uint32_t seed)
{
	uint32_t* p = (uint32_t*)to;
	for (uint32_t i = 0; i < size / 4; ++i)
	{
		seed = seed * 1664525u + 1013904223u;
		p[i] = seed ^ (seed >> 13);
	}
	DCFlushRange(to, size);
}

static void arrays_write(uint32_t turn)
{
	for (int i = s_arraysFrom; i < s_arraysTo; ++i)
	{
		const GX2Surface* sf = &s_arrays[i].surface;
		noise(sf->image, sf->imageSize, 77u * (uint32_t)i + 1000u * turn);
		GX2Invalidate(GX2_INVALIDATE_MODE_CPU_TEXTURE, sf->image, sf->imageSize);
		if (!sf->mipmapSize)
			continue;
		noise(sf->mipmaps, sf->mipmapSize, 78u * (uint32_t)i + 1000u * turn + 5u);
		GX2Invalidate(GX2_INVALIDATE_MODE_CPU_TEXTURE, sf->mipmaps, sf->mipmapSize);
	}
}

static void arrays_make(void)
{
	for (int i = s_arraysFrom; i < s_arraysTo; ++i)
	{
		GX2Texture* t = &s_arrays[i];
		GX2Surface* sf = &t->surface;
		sf->dim = s_arrayKinds[i].dim;
		sf->width = sf->height = s_arrayKinds[i].size;
		sf->depth = s_arrayKinds[i].depth;
		sf->mipLevels = s_arrayKinds[i].mips;
		sf->format = s_arrayKinds[i].format;
		sf->aa = GX2_AA_MODE1X;
		sf->use = GX2_SURFACE_USE_TEXTURE;
		sf->tileMode = GX2_TILE_MODE_DEFAULT;
		t->compMap = GX2_COMP_MAP(GX2_SQ_SEL_R, i == 3 ? GX2_SQ_SEL_R : GX2_SQ_SEL_G, i == 3 ? GX2_SQ_SEL_R : GX2_SQ_SEL_B, GX2_SQ_SEL_1);
		GX2CalcSurfaceSizeAndAlignment(sf);
		sf->image = galloc(sf->alignment, sf->imageSize);
		if (sf->mipmapSize)
			sf->mipmaps = galloc(sf->alignment, sf->mipmapSize);
	}
	arrays_write(0);
}

static void arrays_draw(const Program* sp, uint32_t frame, uint32_t every)
{
	static const float whole[4] = {1.f, 1.f, 0.f, 0.f}, white[4] = {1.f, 1.f, 1.f, 1.f};
	if (frame && frame % every == 0)
	{
		GX2DrawDone();
		arrays_write(frame / every);
	}
	blend(FALSE);
	use_program(sp);
	GX2SetAttribBuffer(0, 6 * 4 * sizeof(float), 4 * sizeof(float), s_quad);
	for (int i = s_arraysFrom; i < s_arraysTo; ++i)
	{
		const uint32_t depth = s_arrayKinds[i].depth, mips = s_arrayKinds[i].mips;
		const int layered = s_arrayKinds[i].dim == GX2_SURFACE_DIM_TEXTURE_2D_ARRAY;
		for (uint32_t c = 0; c < 12; ++c)
		{
			GX2Texture view = s_arrays[i];
			// the last layer, the first, and some between
			view.viewFirstSlice = !layered || (c >= 4 && c < 8) ? 0 : c < 4 ? depth - 1 : depth / 2 + c % 3;
			view.viewNumSlices = layered ? 1 : depth;
			view.viewFirstMip = c % 4 == 3 ? mips - 1 : c % 4 < mips ? c % 4 : 0;
			view.viewNumMips = 1;
			GX2InitTextureRegs(&view);
			GX2SetPixelTexture(&view, 0);
			sprite(16.f + 104.f * c, 8.f + 100.f * (i - s_arraysFrom), 96.f, 96.f, white, whole);
		}
	}
	GX2SetPixelTexture(&s_texture, 0);
}

// "pace=1": the time from each picture to the next as the game measures it (OSGetTime), the way an engine takes its step:
// 1 waits for the vsync, 2 only as long as GX2SwapScanBuffers waits, 3 for the flip. Said at the end, without the first 60
#define PACES 2000
static uint32_t s_paces[PACES], s_paceCount;
static void pace_take(uint32_t frame)
{
	static OSTime last;
	const OSTime now = OSGetTime();
	if (frame > 60 && s_paceCount < PACES)
		s_paces[s_paceCount++] = (uint32_t)OSTicksToMicroseconds(now - last);
	last = now;
}

static void pace_say(void)
{
	uint32_t uneven = 0;
	if (s_paceCount == 0)
		return;
	for (uint32_t i = 0; i < s_paceCount; ++i)
		uneven += s_paces[i] < 14600 || s_paces[i] > 18700;
	for (uint32_t i = 1; i < s_paceCount; ++i)
		for (uint32_t k = i; k > 0 && s_paces[k] < s_paces[k - 1]; --k)
		{
			const uint32_t t = s_paces[k];
			s_paces[k] = s_paces[k - 1];
			s_paces[k - 1] = t;
		}
	OSReport("gfx: pace: %u steps: 1%% %u us, 5%% %u, half %u, 95%% %u, 99%% %u, longest %u; %u uneven\n", (unsigned)s_paceCount, (unsigned)s_paces[s_paceCount / 100],
			 (unsigned)s_paces[s_paceCount / 20], (unsigned)s_paces[s_paceCount / 2], (unsigned)s_paces[s_paceCount * 95 / 100], (unsigned)s_paces[s_paceCount * 99 / 100],
			 (unsigned)s_paces[s_paceCount - 1], (unsigned)uneven);
}

int main(int argc, char** argv)
{
	int pace = 0;
	int hasSigned = 0;
	int threeD = 0, capture = 0, defaults = 0, depthScene = 0, loop = 0, target = 0, copy = 0, drc = 0, readback = 0, query = 0, touch = 0, readRate = 0, relaunch = 0, volume = 0, passes = 0, leaves = 0, strips = 0, levels = 0, rewrite = 0, answers = 0, kept = 0, arrays = 0, moved = 0;
	uint32_t frames = 180, draws = 0;
	for (int i = 1; i < argc; i++)
	{
		if (!argv[i])
			continue;
		if (strcmp(argv[i], "scene=3d") == 0)
			threeD = 1;
		else if (strcmp(argv[i], "scene=capture") == 0)
			capture = 1;
		else if (strcmp(argv[i], "scene=defaults") == 0)
			defaults = 1;
		else if (strcmp(argv[i], "scene=depth") == 0)
			depthScene = 1;
		else if (strcmp(argv[i], "loop=1") == 0)
			loop = 1;
		else if (strncmp(argv[i], "target=", 7) == 0)
			target = atoi(argv[i] + 7);
		else if (strncmp(argv[i], "passes=", 7) == 0)
			passes = atoi(argv[i] + 7);
		else if (strncmp(argv[i], "left=", 5) == 0)
			leaves = atoi(argv[i] + 5);
		else if (strcmp(argv[i], "strips=1") == 0)
			strips = 1;
		else if (strcmp(argv[i], "high=1") == 0)
			s_high = (uint8_t*)0x50000000;
		else if (strcmp(argv[i], "rewrite=1") == 0)
			rewrite = 1;
		else if (strcmp(argv[i], "levels=1") == 0)
			levels = 1;
		else if (strcmp(argv[i], "moved=1") == 0)
			moved = 1;
		else if (strncmp(argv[i], "arrays=", 7) == 0)
			arrays = atoi(argv[i] + 7);
		else if (strcmp(argv[i], "signed=1") == 0)
			hasSigned = 1;
		else if (strcmp(argv[i], "kept=1") == 0)
			kept = 1;
		else if (strcmp(argv[i], "volume=1") == 0)
			volume = 1;
		else if (strncmp(argv[i], "draws=", 6) == 0)
			draws = (uint32_t)strtoul(argv[i] + 6, NULL, 10);
		else if (strncmp(argv[i], "pace=", 5) == 0)
			pace = atoi(argv[i] + 5);
		else if (strncmp(argv[i], "frames=", 7) == 0)
			frames = (uint32_t)strtoul(argv[i] + 7, NULL, 10);
		else if (strcmp(argv[i], "copy=1") == 0)
			copy = 1;
		else if (strcmp(argv[i], "readback=1") == 0)
			readback = 1;
		else if (strcmp(argv[i], "query=1") == 0)
			query = 1;
		else if (strncmp(argv[i], "answers=", 8) == 0)
			answers = atoi(argv[i] + 8);
		else if (strncmp(argv[i], "read=", 5) == 0)
			readRate = (int)strtoul(argv[i] + 5, NULL, 10);
		else if (strcmp(argv[i], "relaunch=1") == 0)
			relaunch = i;
		else if (strcmp(argv[i], "touch=1") == 0)
			touch = 1;
		else if (strncmp(argv[i], "drc=", 4) == 0)
			drc = (int)strtoul(argv[i] + 4, NULL, 10);
	}
	OSReport("gfx: begin scene=%s frames=%u%s%s drc=%d\n", capture ? "capture" : defaults ? "defaults" : depthScene ? "depth" : threeD ? "3d" : "2d", (unsigned)frames, copy ? " copy=1" : "", readback ? " readback=1" : "", drc);

	// What the controller library still holds from the program before this one in the same process: nothing.
	// Left in place at the end, as games do ("gfx: controllers: 0 callback(s) left ..." is what the test wants).
	int left = 0;
	for (int i = 0; i < 4; i++)
	{
		left += WPADSetConnectCallback((WPADChan)i, controller_connected) != NULL;
		left += WPADSetExtensionCallback((WPADChan)i, extension_connected) != NULL;
	}
	OSReport("gfx: controllers: %d callback(s) left by the program before\n", left);

	if (readRate)
		start_reader(readRate);

	GX2Init(NULL);
	GX2ContextState* context = (GX2ContextState*)galloc(GX2_CONTEXT_STATE_ALIGNMENT, sizeof(GX2ContextState));
	GX2SetupContextStateEx(context, TRUE);
	GX2SetContextState(context);

	uint32_t tvSize = 0, unused = 0;
	GX2CalcTVSize(GX2_TV_RENDER_MODE_WIDE_720P, GX2_SURFACE_FORMAT_UNORM_R8_G8_B8_A8, GX2_BUFFERING_MODE_DOUBLE, &tvSize, &unused);
	void* tv = galloc(GX2_SCAN_BUFFER_ALIGNMENT, tvSize);
	GX2SetTVBuffer(tv, tvSize, GX2_TV_RENDER_MODE_WIDE_720P, GX2_SURFACE_FORMAT_UNORM_R8_G8_B8_A8, GX2_BUFFERING_MODE_DOUBLE);
	GX2SetSwapInterval(1);

	// The GamePad's scan buffer and its own colour buffer (drc=1 or 2)
	GX2ColorBuffer drcColour;
	memset(&drcColour, 0, sizeof(drcColour));
	if (drc)
	{
		uint32_t drcSize = 0;
		GX2CalcDRCSize(GX2_DRC_RENDER_MODE_SINGLE, GX2_SURFACE_FORMAT_UNORM_R8_G8_B8_A8, GX2_BUFFERING_MODE_DOUBLE, &drcSize, &unused);
		void* drcScan = galloc(GX2_SCAN_BUFFER_ALIGNMENT, drcSize);
		GX2SetDRCBuffer(drcScan, drcSize, GX2_DRC_RENDER_MODE_SINGLE, GX2_SURFACE_FORMAT_UNORM_R8_G8_B8_A8, GX2_BUFFERING_MODE_DOUBLE);
		drcColour.surface.dim = GX2_SURFACE_DIM_TEXTURE_2D;
		drcColour.surface.width = DRC_W;
		drcColour.surface.height = DRC_H;
		drcColour.surface.depth = 1;
		drcColour.surface.mipLevels = 1;
		drcColour.surface.format = GX2_SURFACE_FORMAT_UNORM_R8_G8_B8_A8;
		drcColour.surface.aa = GX2_AA_MODE1X;
		drcColour.surface.use = GX2_SURFACE_USE_TEXTURE_COLOR_BUFFER_TV;
		drcColour.surface.tileMode = GX2_TILE_MODE_DEFAULT;
		drcColour.viewNumSlices = 1;
		GX2CalcSurfaceSizeAndAlignment(&drcColour.surface);
		GX2InitColorBufferRegs(&drcColour);
		drcColour.surface.image = galloc(drcColour.surface.alignment, drcColour.surface.imageSize);
	}

	GX2ColorBuffer colour;
	memset(&colour, 0, sizeof(colour));
	colour.surface.dim = GX2_SURFACE_DIM_TEXTURE_2D;
	colour.surface.width = TV_W;
	colour.surface.height = TV_H;
	colour.surface.depth = 1;
	colour.surface.mipLevels = 1;
	colour.surface.format = GX2_SURFACE_FORMAT_UNORM_R8_G8_B8_A8;
	colour.surface.aa = GX2_AA_MODE1X;
	colour.surface.use = GX2_SURFACE_USE_TEXTURE_COLOR_BUFFER_TV;
	colour.surface.tileMode = GX2_TILE_MODE_DEFAULT;
	colour.viewNumSlices = 1;
	GX2CalcSurfaceSizeAndAlignment(&colour.surface);
	GX2InitColorBufferRegs(&colour);
	colour.surface.image = galloc(colour.surface.alignment, colour.surface.imageSize);

	GX2DepthBuffer depth;
	memset(&depth, 0, sizeof(depth));
	depth.surface.dim = GX2_SURFACE_DIM_TEXTURE_2D;
	depth.surface.width = TV_W;
	depth.surface.height = TV_H;
	depth.surface.depth = 1;
	depth.surface.mipLevels = 1;
	depth.surface.format = GX2_SURFACE_FORMAT_FLOAT_R32;
	depth.surface.aa = GX2_AA_MODE1X;
	depth.surface.use = GX2_SURFACE_USE_DEPTH_BUFFER;
	depth.surface.tileMode = GX2_TILE_MODE_DEFAULT;
	depth.viewNumSlices = 1;
	depth.depthClear = 1.f;
	GX2CalcSurfaceSizeAndAlignment(&depth.surface);
	GX2InitDepthBufferRegs(&depth);
	depth.surface.image = galloc(depth.surface.alignment, depth.surface.imageSize);

	Program sprites, lit;
	make_sprite_program(&sprites);
	if (threeD || depthScene)
		make_lit_program(&lit);
	make_quad();
	make_cube();
	make_texture();
	if (capture)
		make_capture_scene(&sprites);
	if (defaults)
		make_defaults_scene(&sprites);
	if (depthScene)
		make_depth_scene(&sprites, &depth);
	if (levels)
		levels_make();
	if (moved)
		moved_make();
	if (hasSigned)
		signed_make();
	if (arrays == 3)
	{
		s_arraysFrom = ARRAYS;
		s_arraysTo = ARRAYS + 2;
	}
	if (arrays)
		arrays_make();
	if (draws)
		make_draws_scene(&sprites, draws);
	GX2Surface linear;
	memset(&linear, 0, sizeof(linear));
	if (copy)
	{
		linear = s_texture.surface;
		linear.tileMode = GX2_TILE_MODE_LINEAR_SPECIAL;
		linear.use = GX2_SURFACE_USE_TEXTURE;
		GX2CalcSurfaceSizeAndAlignment(&linear);
		linear.image = galloc(linear.alignment, linear.imageSize);
	}

	uint8_t* queries = query ? (uint8_t*)galloc(0x40, 3 * QUERY_SIZE) : NULL;
	uint32_t counted = 0;
	for (uint32_t frame = 0; frame < frames; ++frame)
	{
		if (pace)
			pace_take(frame);
		if (readback && frame == 2) // once Cemu's renderer is drawing
			readback_check(context);
		if (readbackLate && frame > 2 && readback_matches(readbackLate) == 64)
		{
			OSReport("gfx: readback: complete %u picture(s) later\n", (unsigned)frame - 2);
			readbackLate = NULL;
		}
		if (volume && frame == 2)
			volume_copies(&sprites, context);
		if (kept && frame == 0)
			kept_make(&sprites, context);
		if (target >= 4 && frame > 0)
			;
		else if (threeD)
			GX2ClearColor(&colour, 0.06f, 0.07f, 0.09f, 1.f);
		else
			GX2ClearColor(&colour, 0.08f, 0.10f, 0.16f, 1.f);
		GX2ClearDepthStencilEx(&depth, 1.f, 0, GX2_CLEAR_FLAGS_DEPTH);
		GX2SetContextState(context);
		GX2SetColorBuffer(&colour, GX2_RENDER_TARGET_0);
		GX2SetViewport(0.f, 0.f, (float)TV_W, (float)TV_H, 0.f, 1.f);
		GX2SetScissor(0, 0, TV_W, TV_H);
		GX2SetShaderModeEx(GX2_SHADER_MODE_UNIFORM_REGISTER, 48, 64, 0, 0, 200, 192);
		GX2SetPixelTexture(&s_texture, 0);
		GX2SetPixelSampler(&s_sampler, 0);
		GX2SetDepthOnlyControl(FALSE, FALSE, GX2_COMPARE_FUNC_ALWAYS);
		GX2SetCullOnlyControl(GX2_FRONT_FACE_CCW, FALSE, FALSE);
		if (query)
			GX2QueryBegin(QUERY_CPU, queries);
		if (target >= 4)
		{
			static const float grey[4] = {0.5f, 0.5f, 0.5f, 1.f}, whole[4] = {1.f, 1.f, 0.f, 0.f};
			blend(FALSE);
			use_program(&sprites);
			GX2SetAttribBuffer(0, 6 * 4 * sizeof(float), 4 * sizeof(float), s_quad);
			sprite(0.f, 0.f, TV_W, TV_H, grey, whole);
		}
		if (draws)
			scene_draws(frame);
		else if (threeD)
			scene_3d(&lit, &sprites, &depth, frame);
		else if (capture)
			scene_capture(&sprites, &colour, &depth);
		else if (defaults)
			scene_defaults();
		else if (depthScene)
			scene_depth(&lit, &sprites, &depth, frame, loop);
		else
			scene_2d(&sprites, frame);
		if (target && target != 5 && (target != 4 || frame < 10))
			read_target(&sprites, &colour, target == 4 ? 1 : target);
		if (volume && frame >= 2)
			volume_draw();
		if (moved)
			moved_draw(&sprites, frame);
		if (levels)
			levels_draw(&sprites, frame);
		if (hasSigned)
			signed_draw(&sprites);
		if (arrays)
			arrays_draw(&sprites, frame, arrays == 1 ? 8 : 1);
		if (kept)
			kept_show(&sprites);
		if (rewrite)
			scene_rewrite(&sprites, frame);
		if (passes)
			scene_passes(&sprites, &depth, passes);
		if (answers)
			scene_answers(&sprites, &depth, frame, answers);
		if (strips)
			scene_strips(&sprites, &colour);
		if (leaves)
			scene_left(&sprites, &colour, frame, leaves);
		frame_bars(&sprites, frame);
		if (query)
		{
			uint64_t samples = 0;
			GX2QueryEnd(QUERY_CPU, queries);
			GX2DrawDone();
			counted += GX2QueryGetOcclusionResult(queries, &samples) && samples > 0;
		}
		if (copy)
			GX2CopySurface(&s_texture.surface, 0, 0, &linear, 0, 0);
		GX2CopyColorBufferToScanBuffer(&colour, GX2_SCAN_TARGET_TV);
		if (drc == 1 || (drc == 2 && frame % 2 == 0))
		{
			GX2ClearColor(&drcColour, 0.04f, 0.30f, 0.16f, 1.f);
			GX2SetContextState(context);
			GX2SetColorBuffer(&drcColour, GX2_RENDER_TARGET_0);
			GX2SetViewport(0.f, 0.f, (float)DRC_W, (float)DRC_H, 0.f, 1.f);
			GX2SetScissor(0, 0, DRC_W, DRC_H);
			GX2SetShaderModeEx(GX2_SHADER_MODE_UNIFORM_REGISTER, 48, 64, 0, 0, 200, 192);
			GX2SetPixelTexture(&s_texture, 0);
			GX2SetPixelSampler(&s_sampler, 0);
			GX2SetDepthOnlyControl(FALSE, FALSE, GX2_COMPARE_FUNC_ALWAYS);
			GX2SetCullOnlyControl(GX2_FRONT_FACE_CCW, FALSE, FALSE);
			s_viewW = DRC_W;
			s_viewH = DRC_H;
			scene_drc(&sprites, frame);
			frame_bars(&sprites, frame);
			s_viewW = TV_W;
			s_viewH = TV_H;
			GX2CopyColorBufferToScanBuffer(&drcColour, GX2_SCAN_TARGET_DRC);
		}
		if (touch)
		{
			// what a game sees of the GamePad's touch screen, a line at each change (the phone test reads them)
			static VPADTouchData was;
			VPADStatus pad;
			VPADReadError error;
			VPADTouchData now;
			if (VPADRead(VPAD_CHAN_0, &pad, 1, &error) > 0)
			{
				VPADGetTPCalibratedPointEx(VPAD_CHAN_0, VPAD_TP_854X480, &now, &pad.tpNormal);
				now.touched = pad.tpNormal.touched;
				if (now.touched != was.touched || (now.touched && (now.x != was.x || now.y != was.y)))
					OSReport("gfx: touch %u at %u,%u in frame %u\n", now.touched, now.x, now.y, (unsigned)frame);
				was = now;
			}
		}
		GX2SwapScanBuffers();
		GX2Flush();
		if (pace == 3)
			GX2WaitForFlip();
		else if (pace != 2)
			GX2WaitForVsync();
	}
	GX2DrawDone();
	pace_say();
	if (leaves)
		OSReport("gfx: left: the CPU had the last colour in %u of %u pictures, GX2DrawDone took %u us\n", (unsigned)s_leftRight, (unsigned)frames,
				 (unsigned)(OSTicksToMicroseconds(s_leftWaited) / frames));
	if (answers)
		OSReport("gfx: answers: %u right, %u later, %u wrong in %u pictures\n", (unsigned)s_answersRight, (unsigned)s_answersLater, (unsigned)s_answersWrong, (unsigned)frames);
	if (relaunch)
	{
		// "relaunch=1", the last argument: the program asks to be started again with the arguments before it
		OSReport("gfx: relaunch after %u frames\n", (unsigned)frames);
		SYSRelaunchTitle((uint32_t)(relaunch - 1), argv + 1);
	}
	if (query)
	{
		OSReport("gfx: queries: %u of %u frames' counts came back\n", (unsigned)counted, (unsigned)frames);
		GX2QueryBegin(QUERY_CPU, queries + QUERY_SIZE);
		frame_bars(&sprites, 0);
		GX2QueryEnd(QUERY_CPU, queries + QUERY_SIZE);
		GX2QueryBegin(QUERY_CPU, queries + 2 * QUERY_SIZE);
		frame_bars(&sprites, 0);
		GX2Flush();
		for (int i = 0; i < 10; i++) // the GPU thread takes them
			GX2WaitForVsync();
	}
	else
		GX2Shutdown();
	OSReport("gfx: end after %u frames\n", (unsigned)frames);
	return 0;
}
