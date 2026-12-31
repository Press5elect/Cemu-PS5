// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Host test of the Wii U GamePad's H.264 encoder (platform/ps5/gamepad/PadEncoder.cpp). Every picture goes three ways:
//   - with the parameter sets and slice headers the GamePad has built in, through ffmpeg: all 864x480 pixels must be what
//     the encoder says the GamePad shows;
//   - through the reader below, which takes the macroblocks apart: nothing the GamePad is not known to take (planar
//     prediction, a vector too long or to outside the picture, skipped macroblocks, a QP out of range), and each chunk holds all its macroblock rows need;
//   - against what went in: PSNR, sizes and times are printed.
// Run without arguments; "quick" makes shorter films (for the sanitizers). ffmpeg must be in the PATH.
#include "gamepad/PadCabac.h"
#include "gamepad/PadEncoder.h"
#include "host_check.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <functional>
#include <random>
#include <string>
#include <time.h>
#include <unistd.h>

using namespace ps5::gamepad;

namespace
{
	// ----- reading a slice (7.3.5, 9.3.3), as a decoder does

	struct Found
	{
		int inter = 0, moved = 0, intra4 = 0, intra16 = 0, leastQp = 99, mostQp = 0;
		bool legal = true;
		size_t after[kChunks] = {}; // bytes read after each chunk's rows
		size_t all = 0;
	};

	class Reader
	{
	public:
		Reader(const std::vector<uint8_t>& bytes, bool predicted) : m_bytes(bytes), m_predicted(predicted), m_contexts(cabac::StartContexts(predicted, 32))
		{
			for (int i = 0; i < 9; ++i)
				Bit();
		}

		Found Read()
		{
			struct Mb { int type = 0; int cbp = 0; int chroma = 0; int flags[4] = {}; int mv[2] = {}, coded[2] = {}; bool there = false; };
			constexpr int across = 54, count = across * 30;
			std::vector<Mb> all(count);
			Found found;
			int qp = 32;
			bool changed = false;
			const Mb none;
			for (int n = 0; n < count; ++n)
			{
				Mb& mb = all[n];
				const Mb& a = n % across ? all[n - 1] : none;
				const Mb& t = n >= across ? all[n - across] : none;
				mb.there = true;
				bool intra = true;
				if (m_predicted)
				{
					if (Bin(11 + a.there + t.there))
						found.legal = false;
					intra = Bin(14);
				}
				int cbp = -1;
				if (!intra)
				{
					found.legal &= !Bin(15) && !Bin(16);
					found.inter++;
				}
				else if (!Bin(m_predicted ? 17 : 3 + (a.type == 2) + (t.type == 2)))
				{
					mb.type = 1;
					found.intra4++;
					for (int i = 0; i < 16; ++i)
						if (!Bin(68))
							for (int k = 0; k < 3; ++k)
								Bin(69);
				}
				else
				{
					mb.type = 2;
					found.intra16++;
					const int base = m_predicted ? 17 : 5;
					found.legal &= !Terminate(); // I_PCM
					cbp = Bin(base + 1) ? 15 : 0;
					if (Bin(base + 2))
						cbp |= Bin(base + (m_predicted ? 2 : 3)) ? 32 : 16;
					int mode = Bin(base + (m_predicted ? 3 : 4)) * 2;
					mode += Bin(base + (m_predicted ? 3 : 5));
					found.legal &= mode != 3; // planar
				}
				if (intra)
				{
					int mode = Bin(64 + (a.chroma != 0) + (t.chroma != 0));
					if (mode && Bin(67))
						mode += 1 + Bin(67);
					found.legal &= mode != 3;
					mb.chroma = mode;
				}
				else
				{
					// 8.4.1.3 again, written another way: the vector itself is needed to know where it points
					const Mb* right = n < across ? nullptr : n % across + 1 < across ? &all[n - across + 1] : &all[n - across - 1];
					const Mb* near[3] = {n % across ? &all[n - 1] : nullptr, n >= across ? &all[n - across] : nullptr, right};
					int counted = 0;
					for (const Mb* o : near)
						counted += o && o->type == 0;
					for (int part = 0; part < 2; ++part)
					{
						mb.coded[part] = Vector(part ? 47 : 40, std::abs(a.coded[part]) + std::abs(t.coded[part]));
						int v[3] = {}, sum = 0;
						for (int i = 0; i < 3; ++i)
							sum += v[i] = near[i] && near[i]->type == 0 ? near[i]->mv[part] : 0;
						std::sort(v, v + 3);
						mb.mv[part] = mb.coded[part] + (counted == 1 ? sum : v[1]);
						found.moved += mb.mv[part] != 0;
					}
					const int px = n % across * 64 + mb.mv[0], py = n / across * 64 + mb.mv[1];
					found.legal &= std::abs(mb.mv[0]) <= 280 && std::abs(mb.mv[1]) <= 220 && px >= 0 && py >= 0 && px <= 848 * 4 && py <= 464 * 4;
				}
				if (cbp < 0)
				{
					cbp = 0;
					const auto empty = [](const Mb& m, int bit) { return m.there && !((m.cbp >> bit) & 1); };
					cbp |= Bin(73 + empty(a, 1) + 2 * empty(t, 2));
					cbp |= Bin(73 + !(cbp & 1) + 2 * empty(t, 3)) << 1;
					cbp |= Bin(73 + empty(a, 3) + 2 * !(cbp & 1)) << 2;
					cbp |= Bin(73 + !(cbp & 4) + 2 * !(cbp & 2)) << 3;
					if (Bin(77 + (a.cbp > 15) + 2 * (t.cbp > 15)))
						cbp |= Bin(81 + (a.cbp > 31) + 2 * (t.cbp > 31)) ? 32 : 16;
				}
				mb.cbp = cbp;
				if (cbp || mb.type == 2)
				{
					int steps = Bin(60 + changed);
					if (steps && Bin(62))
						for (++steps; Bin(63);)
							++steps;
					changed = steps != 0;
					qp += steps & 1 ? (steps + 1) / 2 : -steps / 2;
					found.leastQp = std::min(found.leastQp, qp);
					found.mostQp = std::max(found.mostQp, qp);
					const auto side = [&](const Mb& m, int flag) { return m.there ? (m.flags[flag >> 5] >> (flag & 31)) & 1 : int(intra); };
					// flags[0]: DCs, flags[1]: brightness, flags[2]: colour
					if (mb.type == 2)
						mb.flags[0] |= Coefficients(0, 16, side(a, 0) + 2 * side(t, 0));
					for (int i = 0; i < 16; ++i)
					{
						if (!((cbp >> (i / 4)) & 1))
							continue;
						const int x = (i & 1) + (i >> 1 & 2), y = (i >> 1 & 1) + (i >> 2 & 2);
						const int left = x ? (mb.flags[1] >> (y * 4 + x - 1)) & 1 : side(a, 32 + y * 4 + 3);
						const int top = y ? (mb.flags[1] >> (y * 4 - 4 + x)) & 1 : side(t, 32 + 12 + x);
						mb.flags[1] |= Coefficients(mb.type == 2 ? 1 : 2, mb.type == 2 ? 15 : 16, left + 2 * top) << (y * 4 + x);
					}
					if (cbp > 15)
						for (int p = 1; p < 3; ++p)
							mb.flags[0] |= Coefficients(3, 4, side(a, p) + 2 * side(t, p)) << p;
					if (cbp > 31)
						for (int i = 0; i < 8; ++i)
						{
							const int x = i & 1, y = i >> 1 & 1, base = i & 4;
							const int left = x ? (mb.flags[2] >> (base + y * 2)) & 1 : side(a, 64 + base + y * 2 + 1);
							const int top = y ? (mb.flags[2] >> (base + x)) & 1 : side(t, 64 + base + 2 + x);
							mb.flags[2] |= Coefficients(4, 15, left + 2 * top) << i;
						}
				}
				else
					changed = false;
				if (Terminate() != (n == count - 1))
				{
					found.legal = false;
					break;
				}
				if ((n + 1) % (across * 6) == 0)
					found.after[n / (across * 6)] = (m_at + 7) / 8;
			}
			found.all = (m_at + 7) / 8;
			return found;
		}

	private:
		void Bit()
		{
			const size_t byte = m_at >> 3;
			m_offset = m_offset << 1 | (byte < m_bytes.size() ? (m_bytes[byte] >> (7 - (m_at & 7))) & 1u : 0u);
			++m_at;
		}
		int Bin(int context)
		{
			uint8_t& state = m_contexts[context];
			const uint32_t least = cabac::kRangeLps[state >> 1][m_range >> 6 & 3];
			m_range -= least;
			int bin = state & 1;
			if (m_offset >= m_range)
			{
				m_offset -= m_range;
				m_range = least;
				bin ^= 1;
			}
			state = cabac::kNext[state][bin];
			for (; m_range < 256; m_range <<= 1)
				Bit();
			return bin;
		}
		int Vector(int context, int around)
		{
			if (!Bin(context + (around > 32 ? 2 : around > 2)))
				return 0;
			int size = 1;
			while (size < 9 && Bin(context + std::min(2 + size, 6)))
				++size;
			if (size == 9)
			{
				int k = 3;
				for (; Bypass() && k < 16; ++k)
					size += 1 << k;
				while (k-- > 0)
					size += Bypass() << k;
			}
			return Bypass() ? -size : size;
		}
		int Bypass()
		{
			Bit();
			if (m_offset < m_range)
				return 0;
			m_offset -= m_range;
			return 1;
		}
		bool Terminate()
		{
			m_range -= 2;
			if (m_offset >= m_range)
				return true;
			for (; m_range < 256; m_range <<= 1)
				Bit();
			return false;
		}
		int Coefficients(int category, int count, int context)
		{
			constexpr int kMap[5] = {0, 15, 29, 44, 47}, kSize[5] = {0, 10, 20, 30, 39};
			if (!Bin(85 + category * 4 + context))
				return 0;
			int some = 0, i = 0;
			for (; i < count - 1; ++i)
			{
				const int place = kMap[category] + (category == 3 ? std::min(i, 2) : i);
				if (!Bin(105 + place))
					continue;
				++some;
				if (Bin(166 + place))
					break;
			}
			some += i == count - 1;
			for (int ones = 0, more = 0; some > 0; --some)
			{
				if (Bin(227 + kSize[category] + (more ? 0 : std::min(4, 1 + ones))))
				{
					const int place = 232 + kSize[category] + std::min(4 - (category == 3), more);
					int left = 1;
					while (left < 14 && Bin(place))
						++left;
					if (left == 14)
					{
						int k = 0;
						while (Bypass() && k < 20)
							++k;
						while (k-- > 0)
							Bypass();
					}
					++more;
				}
				else
					++ones;
				Bypass();
			}
			return 1;
		}

		const std::vector<uint8_t>& m_bytes;
		bool m_predicted;
		cabac::Contexts m_contexts;
		size_t m_at = 0;
		uint32_t m_range = 510, m_offset = 0;
	};

	// ----- the material: drawn here

	using Rgba = std::vector<uint8_t>;
	constexpr int W = kShownWidth, H = kCodedHeight;
	uint32_t Hash(uint32_t v)
	{
		v = (v ^ (v >> 15)) * 0x2c1b3c6du;
		v = (v ^ (v >> 12)) * 0x297a2d39u;
		return v ^ (v >> 15);
	}
	void Put(Rgba& p, int x, int y, int r, int g, int b)
	{
		if (x < 0 || y < 0 || x >= W || y >= H)
			return;
		uint8_t* o = &p[size_t(y * W + x) * 4];
		o[0] = uint8_t(std::clamp(r, 0, 255));
		o[1] = uint8_t(std::clamp(g, 0, 255));
		o[2] = uint8_t(std::clamp(b, 0, 255));
		o[3] = 255;
	}
	void Fill(Rgba& p, int x, int y, int w, int h, int r, int g, int b)
	{
		for (int j = y; j < y + h; ++j)
			for (int i = x; i < x + w; ++i)
				Put(p, i, j, r, g, b);
	}
	// lines of made-up 5x7 signs
	void Text(Rgba& p, int x, int y, int signs, int size, int seed, int shade)
	{
		for (int s = 0; s < signs; ++s)
			for (int k = 0; k < 35; ++k)
				if (Hash(uint32_t(seed * 977 + s * 35 + k)) % 100 < 48)
					Fill(p, x + s * 6 * size + k % 5 * size, y + k / 5 * size, size, size, shade, shade, shade);
	}
	void Menu(Rgba& p, int f)
	{
		for (int y = 0; y < H; ++y)
			for (int x = 0; x < W; ++x)
				Put(p, x, y, 20 + y / 8, 40 + y / 6, 90 + y / 5);
		const int chosen = f / 12 % 5;
		for (int i = 0; i < 5; ++i)
		{
			Fill(p, 60, 60 + i * 76, 420, 60, i == chosen ? 240 : 60, i == chosen ? 190 : 80, i == chosen ? 40 : 120);
			Text(p, 80, 76 + i * 76, 18, 3, i, i == chosen ? 20 : 235);
		}
		for (int i = 0; i < 12; ++i)
			Text(p, 520, 70 + i * 26, 26, 2, 40 + i + f / 40, 220);
		Fill(p, 520, 420, f * 3 % 300, 18, 90, 220, 90);
	}
	void World(Rgba& p, int f) // a turning view with texture, a sky and things that move
	{
		for (int y = 0; y < H; ++y)
			for (int x = 0; x < W; ++x)
			{
				const int wx = x + f * 4;
				if (y < 190 + int(30 * std::sin(wx / 90.0)))
				{
					Put(p, x, y, 110 + y / 3, 160 + y / 4, 230);
					continue;
				}
				const int grain = int(Hash(uint32_t(wx / 2 * 7919 + y / 2)) % 40) - 20;
				const int stripes = ((wx / 24 + y / 16) & 1) * 22;
				Put(p, x, y, 80 + stripes + grain, 110 + stripes + grain, 50 + grain / 2);
			}
		for (int i = 0; i < 6; ++i)
		{
			const int cx = int(W / 2 + 300 * std::sin(f / 20.0 + i)), cy = int(300 + 100 * std::cos(f / 14.0 + i * 2));
			for (int y = -26; y <= 26; ++y)
				for (int x = -26; x <= 26; ++x)
					if (x * x + y * y < 26 * 26)
						Put(p, cx + x, cy + y, 200 - y * 3, 60 + i * 30, 40 + x * 2);
		}
		Text(p, 20, 14, 12, 3, f / 10, 255);
	}
	void Fight(Rgba& p, int f) // everything moves: the view swings, a crowd, a striped floor, flashes over it, a cut every second and a half
	{
		const int cut = f / 45, at = int(90 * std::sin(f / 9.0)) + cut * 311, up = int(8 * std::sin(f / 5.0));
		for (int y = 0; y < H; ++y)
			for (int x = 0; x < W; ++x)
			{
				const int wx = x + at, wy = y + up;
				if (wy < 250)
				{
					const uint32_t c = Hash(uint32_t((wx + 4096) / 9 * 7919 + wy / 11 + cut));
					const int fine = int(Hash(uint32_t(wx * 131 + wy * 7)) % 24);
					Put(p, x, y, int(c & 127) + fine, int(c >> 8 & 127) + fine, int(c >> 16 & 127) + fine);
				}
				else
				{
					const int depth = wy - 230, tile = ((wx - W / 2) * 40 / depth + 4096) ^ (4000 / depth);
					const int grain = int(Hash(uint32_t(wx * 7919 + wy)) % 30);
					Put(p, x, y, 60 + (tile & 8) * 9 + grain, 50 + (tile & 8) * 7 + grain, 40 + (tile & 4) * 9 + grain);
				}
			}
		for (int i = 0; i < 2; ++i)
			for (int k = 0; k < 60; ++k)
				Fill(p, 300 + i * 180 + int(24 * std::sin(f / 3.0 + i + k / 8.0)), 130 + k * 5, 70, 5, 200 - k * 2, int(Hash(uint32_t(k + i * 99)) % 200), 60 + i * 120);
	}
	void Noise(Rgba& p, int f)
	{
		std::mt19937 random(static_cast<uint32_t>(f + 1));
		for (size_t i = 0; i < p.size(); i += 4)
		{
			const uint32_t v = random();
			std::memcpy(&p[i], &v, 4);
		}
	}
	void Fade(Rgba& p, int f)
	{
		World(p, 0);
		const int part = std::clamp(256 - f * 2, 0, 256);
		for (uint8_t& v : p)
			v = uint8_t(v * part >> 8);
	}
	void Cuts(Rgba& p, int f)
	{
		const uint32_t c = Hash(uint32_t(f / 7));
		if (f / 7 % 3 == 0)
			Fill(p, 0, 0, W, H, c & 255, c >> 8 & 255, c >> 16 & 255);
		else if (f / 7 % 3 == 1)
			for (int y = 0; y < H; ++y) // the hardest edges there are
				for (int x = 0; x < W; ++x)
					Put(p, x, y, ((x ^ y) & 1) * 255, ((x ^ y) & 2) * 127, (x & 4) * 63);
		else
			World(p, f);
	}

	// ----- streams

	void Nal(std::vector<uint8_t>& out, std::vector<uint8_t> whole)
	{
		out.insert(out.end(), {0, 0, 0, 1});
		int zeroes = 0;
		for (const uint8_t v : whole)
		{
			if (zeroes >= 2 && v <= 3)
			{
				out.push_back(3);
				zeroes = 0;
			}
			out.push_back(v);
			zeroes = v ? 0 : zeroes + 1;
		}
	}
	void Slice(std::vector<uint8_t>& out, const EncodedPicture& picture, int number)
	{
		std::vector<uint8_t> slice = picture.idr ? std::vector<uint8_t>{0x25, 0xb8, 0x04, 0xff}
												 : std::vector<uint8_t>{0x21, uint8_t(0xe0 | number >> 3), uint8_t(0x03 | number << 5), 0xff};
		slice.insert(slice.end(), picture.bytes.begin(), picture.bytes.end());
		Nal(out, slice);
	}

	double Now() // this thread's own time in ms: the machine may be busy with something else
	{
		timespec t{};
		clock_gettime(CLOCK_THREAD_CPUTIME_ID, &t);
		return t.tv_sec * 1e3 + t.tv_nsec / 1e6;
	}

	std::string g_where;
	double Psnr(const PadPicture& a, const PadPicture& b)
	{
		double sum = 0;
		for (int y = 0; y < kCodedHeight; ++y)
			for (int x = 0; x < kShownWidth; ++x)
			{
				const double d = double(a.Y()[y * kCodedWidth + x]) - b.Y()[y * kCodedWidth + x];
				sum += d * d;
			}
		sum /= double(kShownWidth) * kCodedHeight;
		return sum == 0 ? 99 : 10 * std::log10(255 * 255 / sum);
	}

	void Film(const char* name, int frames, const PadEncoder::Options& options, int idrEvery, const std::function<void(Rgba&, int)>& draw, int qpStep = 0, size_t mostP = 0, size_t mostIdr = 0, int allowed = 0, int fine = 0, int64_t us = 0)
	{
		PadEncoder encoder(options);
		encoder.SetMost(mostP, mostIdr);
		encoder.SetFine(fine, mostP * 3 / 5);
		encoder.SetTime(us);
		double qps = 0;
		int over = 0, highest = 0;
		size_t bigP = 0;
		EncodedPicture out;
		Rgba rgba(size_t{W} * H * 4);
		std::vector<uint8_t> stream;
		Nal(stream, {0x67, 0x64, 0x00, 0x20, 0xac, 0x2b, 0x40, 0x6c, 0x1e, 0xf3, 0x68});
		Nal(stream, {0x68, 0xee, 0x06, 0x0c, 0xe8});
		const std::string h264 = g_where + "/film.h264", shown = g_where + "/shown.yuv";
		FILE* yuv = std::fopen(shown.c_str(), "wb");
		CHECK(yuv != nullptr, "%s", shown.c_str());
		if (!yuv)
			return;
		std::vector<double> ms;
		double psnr = 0, worstPsnr = 99, convert = 0;
		size_t bytes = 0, idrBytes = 0, idrs = 0, most = 0;
		int number = 0, illegal = 0, outside = 0, cut = 0, inter = 0, intra4 = 0, intra16 = 0;
		const int least = fine ? fine : options.stillQp ? options.stillQp : options.qp;
		for (int f = 0; f < frames; ++f)
		{
			draw(rgba, f);
			encoder.SetQp(options.qp + f * qpStep);
			double at = Now();
			ToPadPicture(rgba.data(), W, H, encoder.Source());
			convert += Now() - at;
			const PadPicture source = encoder.Source();
			const bool idr = f == 0 || (idrEvery && f % idrEvery == 0);
			at = Now();
			encoder.Encode(idr, out);
			ms.push_back(Now() - at);
			number = idr ? 0 : (number + 1) & 255;
			Slice(stream, out, number);
			std::fwrite(encoder.Shown().Y(), 1, PadPicture::kLuma + 2 * PadPicture::kChroma, yuv);
			const double quality = Psnr(source, encoder.Shown());
			psnr += quality;
			worstPsnr = std::min(worstPsnr, quality);
			bytes += out.bytes.size();
			most = std::max(most, out.bytes.size());
			over += mostP && out.bytes.size() > (idr ? mostIdr : mostP);
			bigP = std::max(bigP, idr ? 0 : out.bytes.size());
			highest = std::max(highest, out.mostQp);
			qps += (out.leastQp + out.mostQp) / 2.0;
			idrBytes += idr ? out.bytes.size() : 0;
			idrs += idr;
			const Found found = Reader(out.bytes, !idr).Read();
			illegal += !found.legal || found.inter + found.intra4 + found.intra16 != 1620 || (idr && found.inter);
			outside += found.mostQp > (mostP ? 40 : std::max(options.qp + (frames - 1) * qpStep, 32)) || found.leastQp < least;
			uint32_t from = 0;
			for (int i = 0; i < kChunks; ++i)
			{
				cut += out.ends[i] <= from || out.ends[i] > out.bytes.size() || (i + 1 < kChunks && out.ends[i] < found.after[i] && out.ends[i] + (kChunks - 1 - i) < out.bytes.size());
				from = out.ends[i];
			}
			cut += from != out.bytes.size();
			inter += found.inter;
			intra4 += found.intra4;
			intra16 += found.intra16;
		}
		std::fclose(yuv);
		FILE* file = std::fopen(h264.c_str(), "wb");
		std::fwrite(stream.data(), 1, stream.size(), file);
		std::fclose(file);
		CHECK(illegal == 0, "%s: %d pictures hold something the GamePad is not known to take", name, illegal);
		CHECK(outside == 0, "%s: %d pictures with a QP out of range", name, outside);
		CHECK(cut == 0, "%s: %d chunks end too early", name, cut);
		if (mostP)
			std::printf("%-16s %d of %d pictures over %zu/%zu bytes, the biggest predicted one %zu, QP %.1f, up to %d\n", name, over, frames, mostP, mostIdr, bigP, qps / frames, highest);
		if (mostP)
			CHECK(over <= allowed, "%s: %d pictures are too big", name, over);

		const std::string command = "env -u LD_PRELOAD ffmpeg -v error -xerror -apply_cropping 0 -c:v h264 -f h264 -i " + h264 + " -f rawvideo -pix_fmt yuv420p - | cmp - " + shown;
		CHECK(std::system(command.c_str()) == 0, "%s: ffmpeg shows something else", name);

		std::sort(ms.begin(), ms.end());
		double sum = 0;
		for (const double v : ms)
			sum += v;
		std::printf("%-16s %4d pictures, PSNR %5.2f (worst %5.2f) dB, IDR %6zu, P %6zu, most %6zu bytes, %5.2f ms (99%% %5.2f, most %5.2f), RGB %4.2f ms, inter/4/16 %d/%d/%d\n",
					name, frames, psnr / frames, worstPsnr, idrs ? idrBytes / idrs : 0, frames > int(idrs) ? (bytes - idrBytes) / (frames - idrs) : 0, most,
					sum / frames, ms[ms.size() * 99 / 100], ms.back(), convert / frames, inter / frames, intra4 / frames, intra16 / frames);
	}

	void Colours()
	{
		PadPicture picture;
		const struct { uint8_t r, g, b, y, u, v; } known[] = {{0, 0, 0, 16, 128, 128}, {255, 255, 255, 235, 128, 128}, {255, 0, 0, 81, 90, 240}, {0, 255, 0, 145, 54, 34}, {0, 0, 255, 41, 240, 110}, {128, 128, 128, 126, 128, 128}};
		for (const auto& c : known)
			for (const auto [w, h] : {std::pair{854, 480}, {427, 240}, {1280, 720}, {1, 1}})
			{
				Rgba rgba(size_t(w) * h * 4);
				for (size_t i = 0; i < rgba.size(); i += 4)
				{
					rgba[i] = c.r;
					rgba[i + 1] = c.g;
					rgba[i + 2] = c.b;
					rgba[i + 3] = 7; // no one looks at it
				}
				ToPadPicture(rgba.data(), w, h, picture);
				int wrong = 0;
				for (size_t i = 0; i < PadPicture::kLuma; ++i)
					wrong += std::abs(picture.Y()[i] - c.y) > 1;
				for (size_t i = 0; i < PadPicture::kChroma; ++i)
					wrong += std::abs(picture.U()[i] - c.u) > 1 || std::abs(picture.V()[i] - c.v) > 1;
				CHECK(wrong == 0, "%d,%d,%d at %dx%d: %d wrong", c.r, c.g, c.b, w, h, wrong);
			}
		// where things are: a white column and row, and the columns nobody sees
		Rgba rgba(size_t{W} * H * 4);
		Fill(rgba, 853, 0, 1, H, 255, 255, 255);
		Fill(rgba, 0, 479, W, 1, 255, 255, 255);
		ToPadPicture(rgba.data(), W, H, picture);
		CHECK(picture.Y()[852] == 16 && picture.Y()[853] == 235 && picture.Y()[863] == 235 && picture.Y()[478 * 864] == 16 && picture.Y()[479 * 864] == 235, "the edges");
		ToPadPicture(nullptr, 0, 0, picture);
		CHECK(picture.Y()[5] == 16 && picture.V()[5] == 128, "no picture is black");
	}
}

int main(int argc, char** argv)
{
	const bool quick = argc > 1 && std::strcmp(argv[1], "quick") == 0;
	g_where = (std::filesystem::temp_directory_path() / ("gamepad-encoder-" + std::to_string(getpid()))).string();
	std::filesystem::create_directory(g_where);
	const int many = quick ? 12 : 60;
	Colours();
	Film("menu", many, {}, 0, Menu);
	Film("world", quick ? 12 : 300, {}, 0, World); // the pictures' number goes past 255
	Film("world, IDRs", many, {}, 5, World);
	Film("noise", quick ? 4 : 12, {}, 4, Noise);
	Film("fade", quick ? 10 : 140, {}, 0, Fade);
	Film("cuts", quick ? 21 : 63, {}, 10, Cuts);
	Film("black", 8, {}, 4, [](Rgba& p, int) { std::fill(p.begin(), p.end(), uint8_t{0}); });
	Film("world, QP 28", many, {.qp = 28}, 20, World);
	Film("menu, QP 28", many, {.qp = 28}, 20, Menu);
	Film("noise, QP 12", 4, {.qp = 12}, 2, Noise);
	Film("cuts, QP 40", 21, {.qp = 40}, 10, Cuts);
	Film("noise, QP rises", 7, {.qp = 28}, 0, Noise, 2);
	Film("menu, still 20", many, {.stillQp = 20}, 0, Menu);
	Film("world, still 20", 10, {.stillQp = 20}, 0, [](Rgba& p, int f) { World(p, f / 8); });
	// no bigger than a Wii U's
	Film("fight, any size", quick ? 6 : 90, {.qp = 28}, 30, Fight);
	Film("fight", quick ? 6 : 90, {.qp = 28}, 30, Fight, 0, 20000, 40000, 2);
	Film("world, 20 KB", many, {.qp = 28}, 20, World, 0, 20000, 40000);
	Film("menu, 20 KB", many, {.qp = 28}, 20, Menu, 0, 20000, 40000);
	Film("world, fine", many, {.qp = 28}, 0, World, 0, 20000, 40000, 0, 18);
	Film("menu, fine", many, {.qp = 28}, 0, Menu, 0, 20000, 40000, 0, 18);
	Film("fight, fine", quick ? 6 : 90, {.qp = 28}, 0, Fight, 0, 20000, 40000, 2, 18);
	Film("fight, no time", quick ? 6 : 90, {.qp = 28}, 0, Fight, 0, 20000, 40000, 4, 18, 1);
	Film("fight, 3 ms", quick ? 6 : 90, {.qp = 28}, 0, Fight, 0, 20000, 40000, 4, 18, 3000);
	Film("world, no time", many, {.qp = 28}, 0, World, 0, 20000, 40000, 0, 18, 1);
	Film("cuts, 20 KB", quick ? 21 : 63, {.qp = 28}, 10, Cuts, 0, 20000, 40000, 63);
	Film("fight, 9 KB", quick ? 6 : 60, {.qp = 28}, 0, Fight, 0, 9000, 18000, 60);
	std::filesystem::remove_all(g_where);
	std::printf("gamepad_encoder_test: %u checks, %u failed\n", g_checks, g_failed);
	return g_failed ? 1 : 0;
}
