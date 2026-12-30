/*
	 This file is part of reicast.

	 reicast is free software: you can redistribute it and/or modify
	 it under the terms of the GNU General Public License as published by
	 the Free Software Foundation, either version 2 of the License, or
	 (at your option) any later version.

	 reicast is distributed in the hope that it will be useful,
	 but WITHOUT ANY WARRANTY; without even the implied warranty of
	 MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
	 GNU General Public License for more details.

	 You should have received a copy of the GNU General Public License
	 along with reicast.  If not, see <https://www.gnu.org/licenses/>.
 */
#include "osd.h"
#include "stdclass.h"
#include <mutex>
#ifndef LIBRETRO
#include "cfg/option.h"
#include "oslib/storage.h"
#include "stb_image.h"
#include <array>
#include <memory>
#include <string>
#include <vector>
#endif
#ifdef LIBRETRO
#include "vmu_xhair.h"
#endif

u32 vmu_lcd_data[8][48 * 32];
bool vmu_lcd_status[8];
u64 vmuLastChanged[8];
#ifndef LIBRETRO
static std::mutex vmuMutex;
#endif

void push_vmu_screen(int bus_id, int bus_port, u8* buffer)
{
	int vmu_id = bus_id * 2 + bus_port;
	if (vmu_id < 0 || vmu_id >= (int)std::size(vmu_lcd_data))
		return;
#ifndef LIBRETRO
	std::lock_guard<std::mutex> _(vmuMutex);
#endif
	u32 *p = &vmu_lcd_data[vmu_id][0];
	for (int i = 0; i < (int)std::size(vmu_lcd_data[vmu_id]); i++, buffer++)
#ifdef LIBRETRO
		*p++ = (*buffer != 0
				? vmu_screen_params[bus_id].vmu_pixel_on_R | (vmu_screen_params[bus_id].vmu_pixel_on_G << 8) | (vmu_screen_params[bus_id].vmu_pixel_on_B << 16)
				: vmu_screen_params[bus_id].vmu_pixel_off_R | (vmu_screen_params[bus_id].vmu_pixel_off_G << 8) | (vmu_screen_params[bus_id].vmu_pixel_off_B << 16))
				  | (vmu_screen_params[bus_id].vmu_screen_opacity << 24);
#else
		*p++ = *buffer != 0 ? 0xFFFFFFFFu : 0xFF000000u;
#endif
#ifndef LIBRETRO
	vmu_lcd_status[vmu_id] = true;
#endif
	vmuLastChanged[vmu_id] = getTimeMs();
}

#ifndef LIBRETRO
u64 getVmuScreen(int vmu_id, u32 *dst)
{
	if (vmu_id < 0 || vmu_id >= (int)std::size(vmu_lcd_data))
		return 0;
	std::lock_guard<std::mutex> _(vmuMutex);
	if (!vmu_lcd_status[vmu_id])
		return 0;
	memcpy(dst, vmu_lcd_data[vmu_id], sizeof(vmu_lcd_data[vmu_id]));
	return vmuLastChanged[vmu_id];
}
#endif

static const int lightgunCrosshairData[16 * 16] =
{
	 0, 0, 0, 0, 0, 0, 0,-1,-1, 0, 0, 0, 0, 0, 0, 0,
	 0, 0, 0, 0, 0, 0, 0,-1,-1, 0, 0, 0, 0, 0, 0, 0,
	 0, 0, 0, 0, 0, 0, 0,-1,-1, 0, 0, 0, 0, 0, 0, 0,
	 0, 0, 0, 0, 0, 0, 0,-1,-1, 0, 0, 0, 0, 0, 0, 0,
	 0, 0, 0, 0, 0, 0, 0,-1,-1, 0, 0, 0, 0, 0, 0, 0,
	 0, 0, 0, 0, 0, 0, 0,-1,-1, 0, 0, 0, 0, 0, 0, 0,
	 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
	-1,-1,-1,-1,-1,-1, 0, 0, 0, 0,-1,-1,-1,-1,-1,-1,
	-1,-1,-1,-1,-1,-1, 0, 0, 0, 0,-1,-1,-1,-1,-1,-1,
	 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
	 0, 0, 0, 0, 0, 0, 0,-1,-1, 0, 0, 0, 0, 0, 0, 0,
	 0, 0, 0, 0, 0, 0, 0,-1,-1, 0, 0, 0, 0, 0, 0, 0,
	 0, 0, 0, 0, 0, 0, 0,-1,-1, 0, 0, 0, 0, 0, 0, 0,
	 0, 0, 0, 0, 0, 0, 0,-1,-1, 0, 0, 0, 0, 0, 0, 0,
	 0, 0, 0, 0, 0, 0, 0,-1,-1, 0, 0, 0, 0, 0, 0, 0,
	 0, 0, 0, 0, 0, 0, 0,-1,-1, 0, 0, 0, 0, 0, 0, 0,
};

const u32 *getCrosshairTextureData()
{
	return (u32 *)lightgunCrosshairData;
}

#ifndef LIBRETRO
const u32 *getCrosshairTextureData(int playerNum, int& width, int& height, u64& revision, bool& custom)
{
	struct CrosshairImageCache
	{
		std::string path;
		std::vector<u32> pixels;
		int width = 16;
		int height = 16;
		u64 revision = 0;
		bool initialized = false;
		bool custom = false;
	};
	static std::array<CrosshairImageCache, 2> cache;
	static std::mutex cacheMutex;
	if (playerNum < 0 || playerNum >= (int)cache.size())
	{
		width = height = 16;
		revision = 0;
		custom = false;
		return getCrosshairTextureData();
	}

	std::lock_guard<std::mutex> lock(cacheMutex);
	CrosshairImageCache& image = cache[playerNum];
	const std::string path = config::CrosshairImage[playerNum].get();
	if (!image.initialized || image.path != path)
	{
		image.path = path;
		image.pixels.clear();
		image.width = image.height = 16;
		image.custom = false;
		image.initialized = true;
		++image.revision;
		if (!path.empty())
		{
			std::unique_ptr<hostfs::File> file(hostfs::storage().openFile(path, "rb"));
			if (file != nullptr)
			{
				const s64 fileSize = file->size();
				if (fileSize > 0 && fileSize <= 16 * 1024 * 1024)
				{
					std::vector<u8> encoded((size_t)fileSize);
					if (file->read(encoded.data(), 1, encoded.size()) == encoded.size())
					{
						int w = 0, h = 0, channels = 0;
						stbi_set_flip_vertically_on_load_thread(0);
						u8 *decoded = stbi_load_from_memory(encoded.data(), (int)encoded.size(), &w, &h, &channels, STBI_rgb_alpha);
						if (decoded != nullptr)
						{
							if (w > 0 && h > 0 && w <= 2048 && h <= 2048)
							{
								image.width = w;
								image.height = h;
								image.pixels.resize((size_t)w * h);
								memcpy(image.pixels.data(), decoded, image.pixels.size() * sizeof(u32));
								image.custom = true;
							}
							stbi_image_free(decoded);
						}
						else
							WARN_LOG(RENDERER, "Unable to decode custom crosshair PNG for player %d: %s", playerNum + 1, path.c_str());
					}
				}
			}
			if (!image.custom)
				WARN_LOG(RENDERER, "Unable to load custom crosshair PNG for player %d: %s", playerNum + 1, path.c_str());
		}
	}
	width = image.width;
	height = image.height;
	revision = image.revision;
	custom = image.custom;
	return image.custom ? image.pixels.data() : getCrosshairTextureData();
}
#endif


#ifndef LIBRETRO
#include "input/mouse.h"

std::pair<float, float> getCrosshairPosition(int playerNum)
{
	float fx = mo_x_abs[playerNum];
	float fy = mo_y_abs[playerNum];
	float width = 640.f;
	float height = 480.f;

	if (config::Rotate90)
	{
		float t = fy;
		fy = 639.f - fx;
		fx = t;
		std::swap(width, height);
	}
	float scale = height / settings.display.height;
	fy /= scale;
	scale /= config::ScreenStretching / 100.f;
	fx = fx / scale + (settings.display.width - width / scale) / 2.f;

	return std::make_pair(fx, fy);
}

#endif
