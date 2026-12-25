// SPDX-License-Identifier: GPL-3.0+
// (AI-assisted) See MenuArtPS4.h. Needs proper testing on the console.
#include "MenuArtPS4.h"
#include "SmbPS4.h"

#include "GS/GS.h"
#include "GS/Renderers/Common/GSDevice.h"
#include "ps4/core/ThreadAffinityPS4.h"
#include "imgui_internal.h" // UnregisterUserTexture
#include "stb_image.h"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <deque>
#include <mutex>
#include <pthread.h>
#include <string>
#include <sys/stat.h>
#include <utility>
#include <vector>

extern void ProbeLog(const char* format, ...);

namespace PS4MenuArt
{
	namespace
	{
		constexpr const char* ArtDirectory = "/data/PS4SX2/art";
		std::atomic<bool> s_allow_share{false};

		// SLES-51156 -> SLES_511.56. Empty when the serial has another form.
		std::string OplName(const std::string& serial)
		{
			if (serial.size() != 10 || serial[4] != '-' || serial.find_first_of("/\\.") != std::string::npos)
				return {};
			return serial.substr(0, 4) + "_" + serial.substr(5, 3) + "." + serial.substr(8, 2);
		}

		bool ReadLocalFile(const std::string& path, std::vector<unsigned char>& data)
		{
			struct stat info{};
			if (stat(path.c_str(), &info) != 0 || !S_ISREG(info.st_mode) || info.st_size <= 0 ||
				static_cast<unsigned long long>(info.st_size) > PS4Smb::MaxArtFileSize)
				return false;
			FILE* file = std::fopen(path.c_str(), "rb");
			if (!file)
				return false;
			data.resize(static_cast<size_t>(info.st_size));
			const bool read = std::fread(data.data(), 1, data.size(), file) == data.size();
			std::fclose(file);
			return read;
		}

		void KeepLocalCopy(const std::string& name, const std::vector<unsigned char>& data)
		{
			mkdir(ArtDirectory, 0777);
			const std::string path = std::string(ArtDirectory) + "/" + name;
			const std::string temporary = path + ".tmp";
			FILE* file = std::fopen(temporary.c_str(), "wb");
			if (!file)
				return;
			const bool written = std::fwrite(data.data(), 1, data.size(), file) == data.size();
			if (std::fclose(file) != 0 || !written || std::rename(temporary.c_str(), path.c_str()) != 0)
				std::remove(temporary.c_str());
		}

		bool Decode(const std::vector<unsigned char>& data, PS4Theme::ArtResult& result)
		{
			int width = 0, height = 0, channels = 0;
			// Look at the size first: a huge picture must not be decoded at all.
			if (!stbi_info_from_memory(data.data(), static_cast<int>(data.size()), &width, &height, &channels) || width <= 0 ||
				height <= 0 || static_cast<size_t>(width) * static_cast<size_t>(height) > 8 * 1024 * 1024)
				return false;
			unsigned char* pixels = stbi_load_from_memory(data.data(), static_cast<int>(data.size()), &width, &height, &channels, 4);
			if (!pixels)
				return false;
			result.width = width;
			result.height = height;
			result.pixels.assign(pixels, pixels + static_cast<size_t>(width) * static_cast<size_t>(height) * 4);
			stbi_image_free(pixels);
			return true;
		}

		PS4Theme::ArtResult Load(const PS4Theme::ArtRequest& request)
		{
			PS4Theme::ArtResult result;
			result.key = request.key;
			std::vector<unsigned char> data;
			if (request.kind == PS4Theme::Art::Cover)
			{
				if (!ReadLocalFile(request.file, data) || !Decode(data, result))
					ProbeLog("Menu art: unreadable cover %s\n", request.file.c_str());
			}
			else if (request.kind == PS4Theme::Art::SaveState)
			{
				const std::string file = request.file.substr(0, request.file.rfind('?'));
				if (!ReadLocalFile(file, data) || !Decode(data, result))
					ProbeLog("Menu art: unreadable save state picture %s\n", file.c_str());
			}
			else if (const std::string base = OplName(request.serial); !base.empty())
			{
				const char* suffix = request.kind == PS4Theme::Art::Background ? "_BG" :
				                     request.kind == PS4Theme::Art::Logo       ? "_LGO" :
				                     request.kind == PS4Theme::Art::Screenshot ? "_SCR" :
				                                                                 "_SCR2";
				constexpr const char* extensions[] = {".png", ".jpg"};
				bool found = false;
				for (const char* extension : extensions)
				{
					if (ReadLocalFile(std::string(ArtDirectory) + "/" + base + suffix + extension, data) && Decode(data, result))
					{
						found = true;
						break;
					}
				}
				for (const char* extension : extensions)
				{
					if (found || result.retry)
						break;
					if (!s_allow_share.load(std::memory_order_relaxed))
					{
						result.retry = true;
						break;
					}
					const std::string name = base + suffix + extension;
					const PS4Smb::ArtFile state = PS4Smb::ReadArtFile(name, data);
					result.retry = state == PS4Smb::ArtFile::Unavailable;
					if (state == PS4Smb::ArtFile::Found && Decode(data, result))
					{
						KeepLocalCopy(name, data);
						found = true;
					}
				}
			}
			if (result.width > 0)
				PS4Theme::ScaleDown(result, request.height);
			return result;
		}

		class Worker final : public PS4Theme::ArtSource
		{
		public:
			void Request(PS4Theme::ArtRequest request) override
			{
				std::lock_guard<std::mutex> lock(m_lock);
				m_requests.push_front(std::move(request)); // newest first: that is what is on screen
				if (m_running)
				{
					m_wake.notify_one();
					return;
				}
				pthread_attr_t attr;
				pthread_attr_init(&attr);
				pthread_attr_setstacksize(&attr, 1024 * 1024);
				pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
				pthread_t thread{};
				m_running = pthread_create(&thread, &attr, [](void* context) -> void* {
					static_cast<Worker*>(context)->Run();
					return nullptr;
				}, this) == 0;
				pthread_attr_destroy(&attr);
				if (!m_running)
				{
					ProbeLog("Menu art: could not start the worker\n");
					Fail();
				}
			}

			bool Take(PS4Theme::ArtResult& result) override
			{
				std::lock_guard<std::mutex> lock(m_lock);
				if (m_results.empty())
					return false;
				result = std::move(m_results.front());
				m_results.pop_front();
				return true;
			}

			void Forget() override
			{
				std::lock_guard<std::mutex> lock(m_lock);
				m_requests.clear();
			}

			void Destroy(ImTextureData* texture) override
			{
				if (GSTexture* backend = static_cast<GSTexture*>(texture->BackendUserData); backend && g_gs_device)
					g_gs_device->Recycle(backend);
				if (ImGui::GetCurrentContext())
				{
					ImGui::UnregisterUserTexture(texture);
					// The list of the last frame is still used when the graphics device closes.
					ImGui::GetPlatformIO().Textures.find_erase(texture);
				}
				delete texture;
			}

		private:
			void Fail() // with m_lock held
			{
				for (const PS4Theme::ArtRequest& request : m_requests)
				{
					PS4Theme::ArtResult result;
					result.key = request.key;
					result.retry = true;
					m_results.push_back(std::move(result));
				}
				m_requests.clear();
			}

			void Run()
			{
				PS4ThreadAffinity::ConfineCurrentThreadToHelperCores("PS4 menu art");
				std::unique_lock<std::mutex> lock(m_lock);
				for (;;)
				{
					if (m_requests.empty())
					{
						// Nothing for a while: end, so no thread or connection stays behind during a game.
						if (m_wake.wait_for(lock, std::chrono::seconds(5)) == std::cv_status::timeout && m_requests.empty())
						{
							lock.unlock();
							PS4Smb::CloseArtSession();
							lock.lock();
							if (m_requests.empty())
							{
								m_running = false;
								return;
							}
						}
						continue;
					}
					const PS4Theme::ArtRequest request = std::move(m_requests.front());
					m_requests.pop_front();
					lock.unlock();
					PS4Theme::ArtResult result = Load(request);
					lock.lock();
					m_results.push_back(std::move(result));
				}
			}

			std::mutex m_lock;
			std::condition_variable m_wake;
			std::deque<PS4Theme::ArtRequest> m_requests;
			std::deque<PS4Theme::ArtResult> m_results;
			bool m_running = false;
		};
	} // namespace

	PS4Theme::ArtSource& Source()
	{
		// Never destroyed: the worker may still run while the process ends.
		static Worker* const worker = new Worker();
		return *worker;
	}

	void AllowShare(bool allow) { s_allow_share.store(allow, std::memory_order_relaxed); }
} // namespace PS4MenuArt
