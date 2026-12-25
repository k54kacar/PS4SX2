// SPDX-License-Identifier: GPL-3.0+
// (AI-assisted) The picture that belongs to a save state: a plain 24-bit BMP, so no encoder is needed and
// stb_image and any PC can read it. 640x480 is 0.9 MB, little next to the state itself.
#pragma once

#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

namespace PS4StatePicture
{
	// pixels: width x height, from the top, red in the lowest byte. False: nothing was written.
	inline bool Write(const std::string& path, const std::vector<std::uint32_t>& pixels, std::uint32_t width, std::uint32_t height)
	{
		if (path.empty() || width == 0 || height == 0 || width > 4096 || height > 4096 || pixels.size() < static_cast<size_t>(width) * height)
			return false;
		const std::uint32_t row = (width * 3 + 3) & ~3u, size = row * height, header = 54;
		std::vector<unsigned char> file(static_cast<size_t>(header) + size);
		const auto put = [&file](size_t at, std::uint32_t value) {
			for (int i = 0; i < 4; i++)
				file[at + i] = static_cast<unsigned char>(value >> (8 * i));
		};
		file[0] = 'B';
		file[1] = 'M';
		put(2, header + size);
		put(10, header);
		put(14, 40);
		put(18, width);
		put(22, height);
		put(26, 1 | (24u << 16)); // one plane, 24 bits
		put(34, size);
		for (std::uint32_t y = 0; y < height; y++)
		{
			const std::uint32_t* from = pixels.data() + static_cast<size_t>(y) * width;
			unsigned char* to = file.data() + header + static_cast<size_t>(height - 1 - y) * row; // the last row comes first
			for (std::uint32_t x = 0; x < width; x++, to += 3)
			{
				to[0] = static_cast<unsigned char>(from[x] >> 16);
				to[1] = static_cast<unsigned char>(from[x] >> 8);
				to[2] = static_cast<unsigned char>(from[x]);
			}
		}
		const std::string temporary = path + ".tmp";
		std::FILE* const out = std::fopen(temporary.c_str(), "wb");
		if (!out)
			return false;
		const bool written = std::fwrite(file.data(), 1, file.size(), out) == file.size();
		if (std::fclose(out) == 0 && written)
		{
			std::remove(path.c_str());
			if (std::rename(temporary.c_str(), path.c_str()) == 0)
				return true;
		}
		std::remove(temporary.c_str());
		return false;
	}
} // namespace PS4StatePicture
