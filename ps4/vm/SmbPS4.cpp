// SPDX-License-Identifier: GPL-3.0+
// (AI-assisted) SMB network share support, see SmbPS4.h. Needs proper testing on the console.
#include "SmbPS4.h"

#include "CoverDownload.h"
#include "CDVD/ThreadedFileReader.h"
#include "INISettingsInterface.h"
#include "common/Error.h"
#include "common/StringUtil.h"
#include "common/Timer.h"

#include <smb2/smb2.h>
#include <smb2/libsmb2.h>

#include <orbis/Sysmodule.h>
#include <orbis/libkernel.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <iterator>
#include <mutex>

extern void ProbeLog(const char* format, ...);

// ---------------------------------------------------------------------------------------------
// Random bytes for libsmb2 (NTLM challenges, signing keys). OpenOrbis has no libSceRandom stub, so
// sceRandomGetRandomNumber is looked up at run time; libsmb2's own PS4 call is renamed to the
// function below (see ps4_smb2 in ps4/vm/CMakeLists.txt).
// ---------------------------------------------------------------------------------------------
namespace
{
	using SceRandomFn = int32_t (*)(uint8_t*, size_t);

	SceRandomFn ResolveSceRandom()
	{
		static SceRandomFn fn = []() -> SceRandomFn {
			// The direct path is not visible to applications (PKG-25: 0x80020002), so load the module
			// through sysmodule and find its handle in the loaded-module list.
			const int32_t load = sceSysmoduleLoadModule(ORBIS_SYSMODULE_RANDOM);
			OrbisKernelModule handles[256] = {};
			size_t count = 0;
			const int32_t list = sceKernelGetModuleList(handles, std::size(handles), &count);
			for (size_t i = 0; list == 0 && i < std::min(count, std::size(handles)); i++)
			{
				OrbisKernelModuleInfo info = {};
				info.size = sizeof(info);
				if (sceKernelGetModuleInfo(handles[i], &info) != 0 || !std::strstr(info.name, "libSceRandom"))
					continue;
				void* address = nullptr;
				if (sceKernelDlsym(static_cast<int32_t>(handles[i]), "sceRandomGetRandomNumber", &address) == 0 && address)
				{
					ProbeLog("SMB: libSceRandom found (%s, handle %#x)\n", info.name, handles[i]);
					return reinterpret_cast<SceRandomFn>(address);
				}
			}
			ProbeLog("SMB: libSceRandom unavailable (sysmodule %#x, module list %#x, %zu modules); using the "
			         "fallback generator\n", load, list, count);
			return nullptr;
		}();
		return fn;
	}

	// Fallback only: SplitMix64 over the TSC, mixed with a counter. Not cryptographically strong.
	void FallbackRandom(uint8_t* buf, size_t size)
	{
		static std::atomic<u64> s_counter{0};
		u64 state = __builtin_ia32_rdtsc() ^ (s_counter.fetch_add(0x9E3779B97F4A7C15ull) + reinterpret_cast<uintptr_t>(buf));
		for (size_t i = 0; i < size; i++)
		{
			if ((i & 7) == 0)
			{
				state += 0x9E3779B97F4A7C15ull ^ __builtin_ia32_rdtsc();
				u64 z = state;
				z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
				z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
				state = z ^ (z >> 31);
			}
			buf[i] = static_cast<uint8_t>(state >> ((i & 7) * 8));
		}
	}

	int RandomProvider(void* buf, size_t size)
	{
		uint8_t* out = static_cast<uint8_t*>(buf);
		if (SceRandomFn fn = ResolveSceRandom())
		{
			while (size)
			{
				const size_t chunk = std::min<size_t>(size, 64); // the service takes at most 64 bytes per call
				if (fn(out, chunk) != 0)
					return EIO;
				out += chunk;
				size -= chunk;
			}
			return 0;
		}
		FallbackRandom(out, size);
		return 0;
	}
} // namespace

extern "C" int32_t ps4sx2_smb2_random_number(uint8_t* buf, size_t size)
{
	return RandomProvider(buf, size) == 0 ? 0 : -1;
}

namespace PS4Smb
{
	namespace
	{
		constexpr std::string_view Prefix = "smb://";
		// Same as FlatFileReader: small enough for quick seeks, read ahead one chunk at a time.
		constexpr u32 ChunkSize = 128 * 1024;

		struct Config
		{
			bool enabled = false;
			std::string server, share, folder, user, password, domain;
		};

		Config LoadConfig()
		{
			Config config;
			INISettingsInterface ini(ConfigFile);
			if (!ini.Load())
				return config;
			config.enabled = ini.GetBoolValue("SMB", "Enabled", true);
			config.server = ini.GetStringValue("SMB", "Server", "");
			config.share = ini.GetStringValue("SMB", "Share", "");
			config.folder = ini.GetStringValue("SMB", "Folder", "");
			config.user = ini.GetStringValue("SMB", "User", "");
			config.password = ini.GetStringValue("SMB", "Password", "");
			config.domain = ini.GetStringValue("SMB", "Domain", "");
			for (std::string* value : {&config.server, &config.share, &config.folder})
			{
				while (!value->empty() && (value->front() == '/' || value->front() == '\\'))
					value->erase(value->begin());
				while (!value->empty() && (value->back() == '/' || value->back() == '\\'))
					value->pop_back();
			}
			std::replace(config.folder.begin(), config.folder.end(), '\\', '/');
			return config;
		}

		// "a/b/c" -> "a\b\c" for the SMB protocol.
		std::string ToSmbPath(std::string path)
		{
			std::replace(path.begin(), path.end(), '/', '\\');
			return path;
		}

		struct Location
		{
			std::string server, share, path;
		};

		bool ParsePath(std::string_view url, Location& location)
		{
			if (!IsSmbPath(url))
				return false;
			url.remove_prefix(Prefix.size());
			const size_t server_end = url.find('/');
			if (server_end == std::string_view::npos)
				return false;
			const size_t share_end = url.find('/', server_end + 1);
			if (share_end == std::string_view::npos)
				return false;
			location.server = std::string(url.substr(0, server_end));
			location.share = std::string(url.substr(server_end + 1, share_end - server_end - 1));
			location.path = std::string(url.substr(share_end + 1));
			return !location.server.empty() && !location.share.empty() && !location.path.empty();
		}

		// One connection to one share. libsmb2 contexts are not thread-safe: one Session per thread.
		class Session
		{
		public:
			~Session() { Close(); }

			bool Connect(const std::string& server, const std::string& share, std::string& error)
			{
				Close();
				if (PS4HttpContext() < 0)
				{
					error = "PS4 network modules could not be started";
					return false;
				}
				static std::once_flag s_random_once;
				std::call_once(s_random_once, []() { smb2_set_random_provider(RandomProvider); });

				const Config config = LoadConfig();
				// Credentials belong to the configured share only.
				const bool configured = StringUtil::compareNoCase(server, config.server) &&
				                        StringUtil::compareNoCase(share, config.share);
				m_context = smb2_init_context();
				if (!m_context)
				{
					error = "smb2_init_context failed";
					return false;
				}
				smb2_set_timeout(m_context, 10);
				smb2_set_security_mode(m_context, SMB2_NEGOTIATE_SIGNING_ENABLED);
				const std::string user = configured ? config.user : std::string();
				if (!user.empty())
				{
					smb2_set_user(m_context, user.c_str());
					smb2_set_password(m_context, configured ? config.password.c_str() : "");
				}
				else
				{
					smb2_set_user(m_context, "guest");
					smb2_set_password(m_context, "");
				}
				if (configured && !config.domain.empty())
					smb2_set_domain(m_context, config.domain.c_str());

				Common::Timer timer;
				if (smb2_connect_share(m_context, server.c_str(), share.c_str(), user.empty() ? "guest" : user.c_str()) < 0)
				{
					error = smb2_get_error(m_context);
					ProbeLog("SMB: connect //%s/%s as %s failed: %s\n", server.c_str(), share.c_str(),
						user.empty() ? "guest" : user.c_str(), error.c_str());
					smb2_destroy_context(m_context);
					m_context = nullptr;
					return false;
				}
				m_connected = true;
				ProbeLog("SMB: connected //%s/%s as %s in %.0f ms (max read %u bytes)\n", server.c_str(), share.c_str(),
					user.empty() ? "guest" : user.c_str(), timer.GetTimeMilliseconds(), smb2_get_max_read_size(m_context));
				return true;
			}

			void Close()
			{
				if (!m_context)
					return;
				if (m_connected)
					smb2_disconnect_share(m_context);
				smb2_destroy_context(m_context);
				m_context = nullptr;
				m_connected = false;
			}

			smb2_context* Get() const { return m_context; }

		private:
			smb2_context* m_context = nullptr;
			bool m_connected = false;
		};

		// OPL names: "SLES_528.22.Title.iso" -> serial SLES-52822, title "Title".
		bool ParseOplName(const std::string& stem, std::string& serial, std::string& title)
		{
			if (stem.size() < 13 || stem[4] != '_' || stem[8] != '.' || stem[11] != '.')
				return false;
			for (size_t i = 0; i < 4; i++)
				if (!std::isalpha(static_cast<unsigned char>(stem[i])))
					return false;
			for (size_t i : {5u, 6u, 7u, 9u, 10u})
				if (!std::isdigit(static_cast<unsigned char>(stem[i])))
					return false;
			serial = stem.substr(0, 4) + "-" + stem.substr(5, 3) + stem.substr(9, 2);
			std::transform(serial.begin(), serial.end(), serial.begin(),
				[](unsigned char c) { return static_cast<char>(std::toupper(c)); });
			title = stem.substr(12);
			return !title.empty();
		}

		bool IsGameFile(const std::string& name)
		{
			const size_t dot = name.find_last_of('.');
			if (dot == std::string::npos || name.empty() || name[0] == '.')
				return false;
			std::string extension = name.substr(dot);
			std::transform(extension.begin(), extension.end(), extension.begin(),
				[](unsigned char c) { return static_cast<char>(std::tolower(c)); });
			// CHD needs random access through its own file layer; not supported over SMB yet.
			return extension == ".iso" || extension == ".bin";
		}

		// Lists one folder (not recursive). Returns false when the folder does not exist.
		bool ListFolder(Session& session, const Config& config, const std::string& folder, std::vector<Game>& games)
		{
			smb2dir* dir = smb2_opendir(session.Get(), ToSmbPath(folder).c_str());
			if (!dir)
				return false;
			size_t found = 0;
			while (smb2dirent* entry = smb2_readdir(session.Get(), dir))
			{
				const std::string name = entry->name ? entry->name : "";
				if (entry->st.smb2_type != SMB2_TYPE_FILE || !IsGameFile(name) || entry->st.smb2_size == 0)
					continue;
				Game game;
				game.file = name;
				game.size = entry->st.smb2_size;
				const std::string stem = name.substr(0, name.find_last_of('.'));
				if (!ParseOplName(stem, game.serial, game.title))
					game.title = stem;
				game.path = std::string(Prefix) + config.server + "/" + config.share + "/" +
				            (folder.empty() ? std::string() : folder + "/") + name;
				games.push_back(std::move(game));
				found++;
			}
			smb2_closedir(session.Get(), dir);
			ProbeLog("SMB: %zu game file(s) in '%s'\n", found, folder.empty() ? "(share root)" : folder.c_str());
			return true;
		}

		// ThreadedFileReader for smb:// paths. ReadChunk runs on the reader's own thread, Open2/Close2
		// on the caller's: never at the same time, so one Session is enough.
		class SmbFileReader final : public ThreadedFileReader
		{
		public:
			~SmbFileReader() override { Close2(); }

			bool Open2(std::string filename, Error* error) override
			{
				m_filename = std::move(filename);
				if (!ParsePath(m_filename, m_location))
				{
					Error::SetStringFmt(error, "Invalid network path '{}'", m_filename);
					return false;
				}
				std::string message;
				if (!OpenFile(message))
				{
					Error::SetStringFmt(error, "Network game unavailable: {}", message);
					m_session.Close();
					return false;
				}
				ProbeLog("SMB: opened %s (%llu bytes)\n", m_filename.c_str(), static_cast<unsigned long long>(m_size));
				return true;
			}

			Chunk ChunkForOffset(u64 offset) override
			{
				Chunk chunk = {};
				if (offset >= m_size)
				{
					chunk.chunkID = -1;
					return chunk;
				}
				chunk.chunkID = static_cast<s64>(offset / ChunkSize);
				chunk.offset = static_cast<u64>(chunk.chunkID) * ChunkSize;
				chunk.length = static_cast<u32>(std::min<u64>(m_size - chunk.offset, ChunkSize));
				return chunk;
			}

			int ReadChunk(void* dst, s64 chunk_id) override
			{
				if (chunk_id < 0)
					return -1;
				const u64 offset = static_cast<u64>(chunk_id) * ChunkSize;
				if (offset >= m_size)
					return -1;
				const u32 length = static_cast<u32>(std::min<u64>(m_size - offset, ChunkSize));
				const u64 start = Common::Timer::GetCurrentValue();
				int result = ReadFully(static_cast<u8*>(dst), length, offset);
				if (result < 0)
				{
					// The server may have dropped an idle connection (paused game): reconnect once.
					std::string message;
					ProbeLog("SMB: read at %llu failed (%s); reconnecting\n", static_cast<unsigned long long>(offset),
						m_session.Get() ? smb2_get_error(m_session.Get()) : "no connection");
					result = OpenFile(message) ? ReadFully(static_cast<u8*>(dst), length, offset) : -1;
					if (result < 0)
						ProbeLog("SMB: read at %llu failed after reconnect: %s\n", static_cast<unsigned long long>(offset),
							message.c_str());
				}
				const double ms = Common::Timer::ConvertValueToMilliseconds(Common::Timer::GetCurrentValue() - start);
				m_reads++;
				m_total_ms += ms;
				m_max_ms = std::max(m_max_ms, ms);
				if (result > 0)
					m_bytes += static_cast<u64>(result);
				if (ms >= 250.0)
					ProbeLog("SMB: slow read %.0f ms at %llu\n", ms, static_cast<unsigned long long>(offset));
				return result;
			}

			void Close2() override
			{
				if (m_reads)
				{
					ProbeLog("SMB: closed %s: %llu chunk reads, %.1f MiB, avg %.1f ms, max %.0f ms\n", m_filename.c_str(),
						static_cast<unsigned long long>(m_reads), m_bytes / (1024.0 * 1024.0), m_total_ms / m_reads, m_max_ms);
					m_reads = 0;
					m_bytes = 0;
					m_total_ms = m_max_ms = 0.0;
				}
				CloseFile();
				m_session.Close();
			}

			u32 GetBlockCount() const override { return static_cast<u32>(m_size / m_blocksize); }

		private:
			bool OpenFile(std::string& message)
			{
				CloseFile();
				if (!m_session.Connect(m_location.server, m_location.share, message))
					return false;
				m_handle = smb2_open(m_session.Get(), ToSmbPath(m_location.path).c_str(), O_RDONLY);
				if (!m_handle)
				{
					message = smb2_get_error(m_session.Get());
					ProbeLog("SMB: open '%s' failed: %s\n", m_location.path.c_str(), message.c_str());
					return false;
				}
				smb2_stat_64 st = {};
				if (smb2_fstat(m_session.Get(), m_handle, &st) < 0 || st.smb2_size == 0)
				{
					message = "could not read the file size";
					CloseFile();
					return false;
				}
				m_size = st.smb2_size;
				return true;
			}

			void CloseFile()
			{
				if (m_handle && m_session.Get())
					smb2_close(m_session.Get(), m_handle);
				m_handle = nullptr;
			}

			int ReadFully(u8* dst, u32 length, u64 offset)
			{
				if (!m_handle || !m_session.Get())
					return -1;
				const u32 max_read = std::max<u32>(smb2_get_max_read_size(m_session.Get()), 64 * 1024);
				u32 done = 0;
				while (done < length)
				{
					const u32 request = std::min(length - done, max_read);
					const int got = smb2_pread(m_session.Get(), m_handle, dst + done, request, offset + done);
					if (got < 0)
						return -1;
					if (got == 0)
						break;
					done += static_cast<u32>(got);
				}
				return static_cast<int>(done);
			}

			Location m_location;
			Session m_session;
			smb2fh* m_handle = nullptr;
			u64 m_size = 0;
			u64 m_reads = 0;
			u64 m_bytes = 0;
			double m_total_ms = 0.0;
			double m_max_ms = 0.0;
		};
	} // namespace

	bool IsSmbPath(std::string_view path)
	{
		return path.size() > Prefix.size() && StringUtil::StartsWithNoCase(path, Prefix);
	}

	ScanResult Scan()
	{
		ScanResult result;
		const Config config = LoadConfig();
		result.enabled = config.enabled && !config.server.empty() && !config.share.empty();
		if (!result.enabled)
			return result;
		result.location = "//" + config.server + "/" + config.share + (config.folder.empty() ? "" : "/" + config.folder);

		Session session;
		if (!session.Connect(config.server, config.share, result.error))
			return result;
		// OPL layout: the DVD and CD folders inside Folder (or the share root); otherwise Folder itself.
		const auto join = [&config](const char* sub) { return config.folder.empty() ? std::string(sub) : config.folder + "/" + sub; };
		const bool dvd = ListFolder(session, config, join("DVD"), result.games);
		const bool cd = ListFolder(session, config, join("CD"), result.games);
		if (!dvd && !cd && !ListFolder(session, config, config.folder, result.games))
		{
			result.error = config.folder.empty() ? std::string("Could not list the share: ") :
			                                       "Folder '" + config.folder + "' not found: ";
			result.error += smb2_get_error(session.Get());
		}
		std::sort(result.games.begin(), result.games.end(), [](const Game& a, const Game& b) { return a.title < b.title; });
		ProbeLog("SMB: %zu game(s) on %s%s%s\n", result.games.size(), result.location.c_str(),
			result.error.empty() ? "" : " - ", result.error.c_str());
		return result;
	}

	Game GameFromPath(const std::string& path)
	{
		Game game;
		game.path = path;
		const size_t slash = path.find_last_of('/');
		game.file = slash == std::string::npos ? path : path.substr(slash + 1);
		const size_t dot = game.file.find_last_of('.');
		const std::string stem = dot == std::string::npos ? game.file : game.file.substr(0, dot);
		if (!ParseOplName(stem, game.serial, game.title))
			game.title = stem;
		return game;
	}

	namespace
	{
		// Only used by the menu's artwork worker.
		std::unique_ptr<Session> s_art_session;
		std::string s_art_folder;
		bool s_art_failed = false;
		Common::Timer s_art_failed_since;
	} // namespace

	ArtFile ReadArtFile(const std::string& name, std::vector<unsigned char>& data)
	{
		// A share that is off must not cost a connection timeout for every picture.
		if (s_art_failed && s_art_failed_since.GetTimeSeconds() < 60.0)
			return ArtFile::Unavailable;
		const auto fail = []() {
			s_art_session.reset();
			s_art_failed = true;
			s_art_failed_since.Reset();
			return ArtFile::Unavailable;
		};
		// The server may have dropped an idle connection: a second round connects again.
		for (int attempt = 0; attempt < 2; attempt++)
		{
			const bool fresh = !s_art_session;
			if (fresh)
			{
				const Config config = LoadConfig();
				if (!config.enabled || config.server.empty() || config.share.empty())
					return fail();
				s_art_session = std::make_unique<Session>();
				std::string error;
				if (!s_art_session->Connect(config.server, config.share, error))
					return fail();
				s_art_folder = config.folder.empty() ? "ART/" : config.folder + "/ART/";
				s_art_failed = false;
			}
			smb2_context* const context = s_art_session->Get();
			smb2fh* const file = smb2_open(context, ToSmbPath(s_art_folder + name).c_str(), O_RDONLY);
			if (!file)
			{
				const u32 status = static_cast<u32>(smb2_get_nterror(context));
				if (status == SMB2_STATUS_OBJECT_NAME_NOT_FOUND || status == SMB2_STATUS_OBJECT_PATH_NOT_FOUND ||
					status == SMB2_STATUS_NO_SUCH_FILE)
					return ArtFile::Missing;
				ProbeLog("SMB: artwork %s: %s\n", name.c_str(), smb2_get_error(context));
				if (fresh)
					return fail();
				s_art_session.reset();
				continue;
			}
			smb2_stat_64 info = {};
			bool read = smb2_fstat(context, file, &info) >= 0;
			const bool usable = read && info.smb2_size > 0 && info.smb2_size <= MaxArtFileSize;
			if (usable)
			{
				data.resize(static_cast<size_t>(info.smb2_size));
				const u32 max_read = std::max<u32>(smb2_get_max_read_size(context), 64 * 1024);
				for (size_t done = 0; read && done < data.size();)
				{
					const u32 request = static_cast<u32>(std::min<size_t>(data.size() - done, max_read));
					const int got = smb2_pread(context, file, data.data() + done, request, done);
					read = got > 0;
					done += read ? static_cast<size_t>(got) : 0;
				}
			}
			if (read)
			{
				smb2_close(context, file);
				return usable ? ArtFile::Found : ArtFile::Missing;
			}
			ProbeLog("SMB: artwork %s could not be read: %s\n", name.c_str(), smb2_get_error(context));
			smb2_close(context, file);
			if (fresh)
				return fail();
			s_art_session.reset();
		}
		return fail();
	}

	void CloseArtSession() { s_art_session.reset(); }

	std::unique_ptr<ThreadedFileReader> CreateFileReader()
	{
		return std::make_unique<SmbFileReader>();
	}
} // namespace PS4Smb
