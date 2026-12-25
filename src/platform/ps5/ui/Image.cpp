// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - pictures on the CPU (Image.h).

#include "ui/Image.h"

#include <png.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace ps5::ui
{
	namespace
	{
		void SetError(std::string* error, const char* text)
		{
			if (error)
				*error = text;
		}

		struct PngReader
		{
			const uint8_t* data;
			size_t size;
			size_t at;
		};

		void PngRead(png_structp png, png_bytep out, png_size_t count)
		{
			auto* reader = static_cast<PngReader*>(png_get_io_ptr(png));
			if (reader->at + count > reader->size)
				png_error(png, "truncated");
			std::memcpy(out, reader->data + reader->at, count);
			reader->at += count;
		}
	}

	bool DecodePng(const uint8_t* data, size_t size, Image& out, std::string* error)
	{
		if (size < 8 || png_sig_cmp(data, 0, 8) != 0)
		{
			SetError(error, "not a PNG");
			return false;
		}
		png_structp png = png_create_read_struct(PNG_LIBPNG_VER_STRING, nullptr, nullptr, nullptr);
		if (!png)
		{
			SetError(error, "libpng: no read struct");
			return false;
		}
		png_infop info = png_create_info_struct(png);
		if (!info)
		{
			png_destroy_read_struct(&png, nullptr, nullptr);
			SetError(error, "libpng: no info struct");
			return false;
		}
		PngReader reader{data, size, 0};
		// No C++ object is made or changed between setjmp and the end of the decode except through `out`
		// (a reference): rows are read one at a time into it.
		if (setjmp(png_jmpbuf(png)))
		{
			png_destroy_read_struct(&png, &info, nullptr);
			out.Clear();
			SetError(error, "libpng: the file is damaged");
			return false;
		}
		png_set_read_fn(png, &reader, PngRead);
		png_read_info(png, info);
		const png_uint_32 width = png_get_image_width(png, info);
		const png_uint_32 height = png_get_image_height(png, info);
		const int colourType = png_get_color_type(png, info);
		const int depth = png_get_bit_depth(png, info);
		if (width == 0 || height == 0 || width > 16384 || height > 16384)
			png_error(png, "size");
		// Everything to 8-bit RGBA.
		if (depth == 16)
			png_set_strip_16(png);
		if (colourType == PNG_COLOR_TYPE_PALETTE)
			png_set_palette_to_rgb(png);
		if (colourType == PNG_COLOR_TYPE_GRAY && depth < 8)
			png_set_expand_gray_1_2_4_to_8(png);
		if (png_get_valid(png, info, PNG_INFO_tRNS))
			png_set_tRNS_to_alpha(png);
		if (colourType == PNG_COLOR_TYPE_GRAY || colourType == PNG_COLOR_TYPE_GRAY_ALPHA)
			png_set_gray_to_rgb(png);
		if (!(colourType & PNG_COLOR_MASK_ALPHA) && !png_get_valid(png, info, PNG_INFO_tRNS))
			png_set_filler(png, 0xff, PNG_FILLER_AFTER);
		const int passes = png_set_interlace_handling(png);
		png_read_update_info(png, info);
		out.width = static_cast<int>(width);
		out.height = static_cast<int>(height);
		out.rgba.resize(static_cast<size_t>(width) * height * 4);
		for (int pass = 0; pass < passes; ++pass)
		{
			for (png_uint_32 y = 0; y < height; ++y)
				png_read_row(png, out.rgba.data() + static_cast<size_t>(y) * width * 4, nullptr);
		}
		png_read_end(png, nullptr);
		png_destroy_read_struct(&png, &info, nullptr);
		return true;
	}

	bool DecodeTga(const uint8_t* data, size_t size, Image& out, std::string* error)
	{
		if (size < 18)
		{
			SetError(error, "TGA: too short");
			return false;
		}
		const uint8_t idLength = data[0];
		const uint8_t colourMapType = data[1];
		const uint8_t type = data[2];
		const int width = data[12] | (data[13] << 8);
		const int height = data[14] | (data[15] << 8);
		const int bits = data[16];
		const uint8_t descriptor = data[17];
		if (colourMapType != 0 || (type != 2 && type != 10) || (bits != 24 && bits != 32) || width <= 0 || height <= 0 ||
			width > 8192 || height > 8192)
		{
			SetError(error, "TGA: not a true-colour 24/32-bit picture");
			return false;
		}
		const size_t bpp = static_cast<size_t>(bits / 8);
		size_t at = 18 + idLength;
		const size_t count = static_cast<size_t>(width) * height;
		out.width = width;
		out.height = height;
		out.rgba.assign(count * 4, 0);
		const bool topDown = (descriptor & 0x20) != 0;
		const bool rightToLeft = (descriptor & 0x10) != 0;
		auto store = [&](size_t index, const uint8_t* px) {
			const size_t sx = index % static_cast<size_t>(width);
			const size_t sy = index / static_cast<size_t>(width);
			const size_t x = rightToLeft ? static_cast<size_t>(width) - 1 - sx : sx;
			const size_t y = topDown ? sy : static_cast<size_t>(height) - 1 - sy;
			uint8_t* o = out.rgba.data() + (y * static_cast<size_t>(width) + x) * 4;
			o[0] = px[2];
			o[1] = px[1];
			o[2] = px[0];
			o[3] = bpp == 4 ? px[3] : 255;
		};
		if (type == 2)
		{
			if (at + count * bpp > size)
			{
				out.Clear();
				SetError(error, "TGA: truncated");
				return false;
			}
			for (size_t i = 0; i < count; ++i)
				store(i, data + at + i * bpp);
			return true;
		}
		// RLE
		size_t i = 0;
		while (i < count)
		{
			if (at >= size)
			{
				out.Clear();
				SetError(error, "TGA: truncated RLE");
				return false;
			}
			const uint8_t header = data[at++];
			const size_t run = static_cast<size_t>(header & 0x7f) + 1;
			if (header & 0x80)
			{
				if (at + bpp > size)
					break;
				for (size_t k = 0; k < run && i < count; ++k)
					store(i++, data + at);
				at += bpp;
			}
			else
			{
				if (at + run * bpp > size)
					break;
				for (size_t k = 0; k < run && i < count; ++k)
					store(i++, data + at + k * bpp);
				at += run * bpp;
			}
		}
		if (i < count)
		{
			out.Clear();
			SetError(error, "TGA: truncated RLE");
			return false;
		}
		return true;
	}

	bool DecodeAny(const uint8_t* data, size_t size, Image& out, std::string* error)
	{
		if (size >= 8 && png_sig_cmp(data, 0, 8) == 0)
			return DecodePng(data, size, out, error);
		return DecodeTga(data, size, out, error);
	}

	bool WritePngFile(const std::string& path, const Image& image)
	{
		if (image.Empty())
			return false;
		FILE* f = std::fopen(path.c_str(), "wb");
		if (!f)
			return false;
		png_structp png = png_create_write_struct(PNG_LIBPNG_VER_STRING, nullptr, nullptr, nullptr);
		png_infop info = png ? png_create_info_struct(png) : nullptr;
		if (!png || !info)
		{
			png_destroy_write_struct(&png, nullptr);
			std::fclose(f);
			return false;
		}
		std::vector<uint8_t> row(static_cast<size_t>(image.width) * 3);
		if (setjmp(png_jmpbuf(png)))
		{
			png_destroy_write_struct(&png, &info);
			std::fclose(f);
			return false;
		}
		png_init_io(png, f);
		png_set_IHDR(png, info, image.width, image.height, 8, PNG_COLOR_TYPE_RGB, PNG_INTERLACE_NONE, PNG_COMPRESSION_TYPE_DEFAULT,
					 PNG_FILTER_TYPE_DEFAULT);
		png_write_info(png, info);
		for (int y = 0; y < image.height; ++y)
		{
			const uint8_t* in = image.rgba.data() + static_cast<size_t>(y) * image.width * 4;
			for (int x = 0; x < image.width; ++x)
			{
				row[x * 3 + 0] = in[x * 4 + 0];
				row[x * 3 + 1] = in[x * 4 + 1];
				row[x * 3 + 2] = in[x * 4 + 2];
			}
			png_write_row(png, row.data());
		}
		png_write_end(png, nullptr);
		png_destroy_write_struct(&png, &info);
		return std::fclose(f) == 0;
	}

	bool LoadFile(const std::string& path, std::vector<uint8_t>& out)
	{
		FILE* file = std::fopen(path.c_str(), "rb");
		if (!file)
			return false;
		std::fseek(file, 0, SEEK_END);
		const long length = std::ftell(file);
		std::fseek(file, 0, SEEK_SET);
		if (length <= 0 || length > (64 << 20))
		{
			std::fclose(file);
			return false;
		}
		out.resize(static_cast<size_t>(length));
		const size_t read = std::fread(out.data(), 1, out.size(), file);
		std::fclose(file);
		return read == out.size();
	}

	void Resize(const Image& in, int width, int height, Image& out)
	{
		width = std::max(1, width);
		height = std::max(1, height);
		Image result;
		result.width = width;
		result.height = height;
		result.rgba.resize(static_cast<size_t>(width) * height * 4);
		const double sx = static_cast<double>(in.width) / width;
		const double sy = static_cast<double>(in.height) / height;
		for (int y = 0; y < height; ++y)
		{
			double y0 = y * sy, y1 = (y + 1) * sy;
			if (sy < 1.0) // enlarging: a bilinear footprint of one source pixel
			{
				const double c = (y + 0.5) * sy - 0.5;
				y0 = std::clamp(c, 0.0, in.height - 1.0);
				y1 = y0 + 1.0;
			}
			for (int x = 0; x < width; ++x)
			{
				double x0 = x * sx, x1 = (x + 1) * sx;
				if (sx < 1.0)
				{
					const double c = (x + 0.5) * sx - 0.5;
					x0 = std::clamp(c, 0.0, in.width - 1.0);
					x1 = x0 + 1.0;
				}
				double acc[4] = {0, 0, 0, 0};
				double weightSum = 0;
				const int iy0 = static_cast<int>(std::floor(y0)), iy1 = std::min(in.height, static_cast<int>(std::ceil(y1)));
				const int ix0 = static_cast<int>(std::floor(x0)), ix1 = std::min(in.width, static_cast<int>(std::ceil(x1)));
				for (int py = iy0; py < iy1; ++py)
				{
					const double wy = std::min<double>(py + 1, y1) - std::max<double>(py, y0);
					if (wy <= 0)
						continue;
					for (int px = ix0; px < ix1; ++px)
					{
						const double wx = std::min<double>(px + 1, x1) - std::max<double>(px, x0);
						if (wx <= 0)
							continue;
						const uint8_t* p = in.rgba.data() + (static_cast<size_t>(py) * in.width + px) * 4;
						const double w = wx * wy;
						const double a = p[3] / 255.0;
						acc[0] += p[0] * a * w;
						acc[1] += p[1] * a * w;
						acc[2] += p[2] * a * w;
						acc[3] += a * w;
						weightSum += w;
					}
				}
				uint8_t* o = result.rgba.data() + (static_cast<size_t>(y) * width + x) * 4;
				if (acc[3] > 0)
				{
					o[0] = static_cast<uint8_t>(std::clamp(acc[0] / acc[3] + 0.5, 0.0, 255.0));
					o[1] = static_cast<uint8_t>(std::clamp(acc[1] / acc[3] + 0.5, 0.0, 255.0));
					o[2] = static_cast<uint8_t>(std::clamp(acc[2] / acc[3] + 0.5, 0.0, 255.0));
				}
				else
				{
					o[0] = o[1] = o[2] = 0;
				}
				o[3] = static_cast<uint8_t>(std::clamp(weightSum > 0 ? acc[3] / weightSum * 255.0 + 0.5 : 0.0, 0.0, 255.0));
			}
		}
		out = std::move(result);
	}

	void FitSize(int srcW, int srcH, int maxW, int maxH, int& outW, int& outH)
	{
		if (srcW <= 0 || srcH <= 0)
		{
			outW = outH = 0;
			return;
		}
		const double s = std::min(static_cast<double>(maxW) / srcW, static_cast<double>(maxH) / srcH);
		outW = std::max(1, static_cast<int>(std::lround(srcW * s)));
		outH = std::max(1, static_cast<int>(std::lround(srcH * s)));
	}
}
