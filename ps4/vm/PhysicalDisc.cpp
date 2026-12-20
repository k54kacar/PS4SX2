// SPDX-License-Identifier: GPL-3.0+
// (AI-assisted) PS4 CAM discovery follows Al-Azif/ps-disc-detect (see DISC_SUPPORT.md).
#include "PhysicalDisc.h"
#include "DiscCamABI.h"
#include <algorithm>
#include <array>
#include <cerrno>
#include <chrono>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <mutex>
#include <sys/ioctl.h>
#include <unistd.h>
#include <vector>

extern void ProbeLog(const char* format, ...);

namespace PS4Disc
{
	namespace
	{
		uint32_t BE32(const uint8_t* p) { return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3]; }
		uint32_t LE32(const uint8_t* p) { return uint32_t(p[3]) << 24 | uint32_t(p[2]) << 16 | uint32_t(p[1]) << 8 | p[0]; }
		void PutBE32(uint8_t* p, uint32_t n)
		{
			p[0] = n >> 24;
			p[1] = n >> 16;
			p[2] = n >> 8;
			p[3] = n;
		}
		bool DVDProfile(uint16_t profile)
		{
			switch (profile)
			{
				case 0xff61:
				case 0x10:
				case 0x11:
				case 0x12:
				case 0x13:
				case 0x14:
				case 0x15:
				case 0x16:
				case 0x1a:
				case 0x1b:
				case 0x2a:
				case 0x2b:
					return true;
				default:
					return false;
			}
		}
	} // namespace

	struct Reader::Impl
	{
		int fd = -1;
		uint32_t path = 0, target = 0, lun = 0, sense = 0;
		uint32_t cam_status = 0;
		uint64_t sectors_read = 0, read_retries = 0;
		Info info;
		std::string error;
		std::mutex mutex;
		bool failed = false;
		// Play-time read cache: two chunks, least recently used one is replaced. One chunk is
		// what the game is reading, the other is the read-ahead. Needs proper testing on the
		// physical PS4 drive.
		static constexpr uint32_t MaxChunk = 32;
		struct CacheSlot
		{
			std::vector<uint8_t> data = std::vector<uint8_t>(MaxChunk * 2048);
			uint32_t start = 0, count = 0;
			uint64_t used = 0;
		};
		std::array<CacheSlot, 2> slots;
		uint64_t use_clock = 0;
		uint32_t chunk = 16;
		bool multi_sector = true;
		uint32_t multi_failures = 0, prefetch_failures = 0;
		uint64_t chunk_reads = 0, cache_hits = 0, prefetches = 0;
		std::string drive; // INQUIRY vendor, product, revision
		bool speed_changed = false; // Sony's speed command was sent: 2.0x goes back at close
		~Impl()
		{
			if (fd >= 0 && speed_changed)
			{
				const uint8_t normal[12]{0xdb, 0, 0x00, 0x20};
				ProbeLog("Physical disc: drive speed back to 2.0x (%s)\n", Command(normal, sizeof(normal), nullptr, 0, true, 0, 10000) ? "ok" : "refused");
			}
			if (fd >= 0)
			{
				ProbeLog("Physical disc: closing handle sectors_read=%llu read_retries=%llu failed=%d "
						 "chunk=%u multi_sector=%d chunk_reads=%llu cache_hits=%llu prefetches=%llu\n",
					static_cast<unsigned long long>(sectors_read), static_cast<unsigned long long>(read_retries), failed,
					chunk, multi_sector, static_cast<unsigned long long>(chunk_reads),
					static_cast<unsigned long long>(cache_hits), static_cast<unsigned long long>(prefetches));
				close(fd);
			}
		}

		bool SystemError(const char* operation)
		{
			const int code = errno;
			error = code == EACCES || code == EPERM  ? "Drive access denied by the system." :
			        code == ENOENT || code == ENODEV ? "Optical drive device is unavailable." :
			                                           "Optical drive I/O failed. Check the log.";
			ProbeLog("Physical disc: %s errno=%d (%s)\n", operation, code, std::strerror(code));
			return false;
		}

		bool Connect()
		{
			const int xpt = open("/dev/xpt0", O_RDWR);
			if (xpt < 0)
				return SystemError("open /dev/xpt0");
			CAM::CCB ccb;
			ccb.Set<uint32_t>(CAM::Function, 3); // XPT_GDEVLIST
			std::memcpy(ccb.bytes + CAM::PeriphName, "cd", 3);
			const int result = ioctl(xpt, CAM::GetPassthrough, &ccb);
			const int saved_errno = errno;
			close(xpt);
			errno = saved_errno;
			if (result < 0)
				return SystemError("CAMGETPASSTHRU cd0");
			if (ccb.Get<uint32_t>(CAM::DeviceStatus) == 3 ||
				std::memcmp(ccb.bytes + CAM::PeriphName, "pass\0", 5) != 0)
			{
				error = "The optical drive has no CAM pass device.";
				return false;
			}
			char device[64];
			std::snprintf(device, sizeof(device), "/dev/pass%u", ccb.Get<uint32_t>(CAM::Unit));
			fd = open(device, O_RDWR);
			if (fd < 0)
				return SystemError(device);
			ccb = {};
			ccb.Set<uint32_t>(CAM::Function, 3);
			if (ioctl(fd, CAM::GetPassthrough, &ccb) < 0)
				return SystemError("CAMGETPASSTHRU pass");
			if (ccb.Get<uint32_t>(CAM::DeviceStatus) == 3)
			{
				error = "Could not resolve the optical drive address.";
				return false;
			}
			path = ccb.Get<uint32_t>(CAM::Path);
			target = ccb.Get<uint32_t>(CAM::Target);
			lun = ccb.Get<uint32_t>(CAM::Lun);
			ProbeLog("Physical disc: cd0 -> %s path=%u target=%u lun=%u\n", device, path, target, lun);
			return true;
		}

		bool Command(const uint8_t* cdb, uint8_t length, void* data, uint32_t bytes, bool exact = true, uint32_t minimum = 0, uint32_t timeout_ms = 2000)
		{
			CAM::CCB ccb;
			ccb.Set<uint32_t>(CAM::Retry, 0);
			ccb.Set<uint32_t>(CAM::Function, 0x901); // XPT_SCSI_IO
			ccb.Set<uint32_t>(CAM::Path, path);
			ccb.Set<uint32_t>(CAM::Target, target);
			ccb.Set<uint32_t>(CAM::Lun, lun);
			// CAM_DEV_QFRZDIS: a failed request must not intentionally leave the device queue frozen.
			ccb.Set<uint32_t>(CAM::Flags, (bytes ? 0x40 : 0xc0) | 0x400); // DATA IN / no data; never DATA OUT
			ccb.Set<uint32_t>(CAM::Timeout, timeout_ms);
			ccb.Set<void*>(CAM::Data, data);
			ccb.Set<uint32_t>(CAM::DataSize, bytes);
			ccb.bytes[CAM::SenseSize] = 252;
			ccb.bytes[CAM::CdbSize] = length;
			ccb.bytes[CAM::Tag] = 0x20;
			std::memcpy(ccb.bytes + CAM::Cdb, cdb, length);
			sense = 0;
			cam_status = 0;
			const auto begin = std::chrono::steady_clock::now();
			const int result = ioctl(fd, CAM::Command, &ccb);
			const int saved_errno = errno;
			const double elapsed_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - begin).count();
			if (result < 0)
			{
				ProbeLog("Physical disc: ioctl failed opcode=%02x bytes=%u timeout_ms=%u elapsed_ms=%.2f\n", cdb[0], bytes, timeout_ms, elapsed_ms);
				errno = saved_errno;
				return SystemError("CAMIOCOMMAND");
			}
			const uint32_t status = cam_status = ccb.Get<uint32_t>(CAM::Status);
			const uint32_t residual = ccb.Get<uint32_t>(CAM::Residual);
			if ((status & 0x3f) == 1 && residual <= bytes && bytes - residual >= minimum && (!exact || residual == 0))
			{
				error.clear();
				return true;
			}
			if ((status & 0xbf) == 0x8c && ccb.bytes[CAM::ScsiStatus] == 2)
			{
				const uint8_t* s = ccb.bytes + CAM::Sense;
				if ((s[0] & 0x7e) == 0x72)
					sense = (s[1] & 15) << 16 | s[2] << 8 | s[3];
				else
					sense = (s[2] & 15) << 16 | (s[7] >= 5 ? s[12] << 8 : 0) | (s[7] >= 6 ? s[13] : 0);
			}
			error = (status & 0x3f) == 0x0b        ? "The optical drive timed out. Wait, then refresh Disc." :
			        (sense & 0xffff00) == 0x023a00 ? "No disc inserted. Insert a PS2 DVD and refresh." :
			        (sense >> 16) == 6             ? "Disc changed. Refresh the Disc panel." :
			        (sense & 0xffff00) == 0x020400 ? "Drive is becoming ready. Refresh in a few seconds." :
			        (sense & 0xffff00) == 0x023000 ? "The drive cannot read this disc format." :
			                                         "Disc command failed. Check the log and refresh.";
			ProbeLog("Physical disc: opcode=%02x CAM=%08x SCSI=%02x sense=%06x residual=%u/%u timeout_ms=%u elapsed_ms=%.2f queue_frozen=%d (%s)\n",
				cdb[0], status, ccb.bytes[CAM::ScsiStatus], sense, residual, bytes, timeout_ms, elapsed_ms, (status & 0x40) != 0, error.c_str());
			return false;
		}

		bool Ready()
		{
			const uint8_t cdb[6]{}; // TEST UNIT READY; do not swallow media changes during play.
			return Command(cdb, sizeof(cdb), nullptr, 0, true, 0, 5000);
		}

		bool Read(uint32_t sector, uint32_t count, uint8_t* data)
		{
			if (!count || count > MaxChunk || sector >= info.sectors || count > info.sectors - sector)
				return false;
			// v0.95 identified Iron Man with 2 KiB reads, then timed out prefetching
			// 32 KiB at LBA 16. Use the same single-sector transfer for probe and VM.
			// The fallback still needs proper testing on the physical PS4 drive.
			std::array<uint8_t, 2048> buffer{};
			for (uint32_t i = 0; i < count; ++i)
			{
				uint8_t cdb[12]{0xa8};
				PutBE32(cdb + 2, sector + i);
				PutBE32(cdb + 6, 1);
				if (!Command(cdb, sizeof(cdb), buffer.data(), buffer.size(), true, 0, 5000))
				{
					ProbeLog("Physical disc: single-sector read failed LBA=%u\n", sector + i);
					// Only retry a transport timeout once, after confirming that the same
					// media is still ready. Never swallow Unit Attention or retry removal.
					if ((cam_status & 0x3f) != 0x0b || !Ready())
						return false;
					++read_retries;
					ProbeLog("Physical disc: retry LBA=%u count=1 timeout_ms=8000\n", sector + i);
					if (!Command(cdb, sizeof(cdb), buffer.data(), buffer.size(), true, 0, 8000))
						return false;
					ProbeLog("Physical disc: recovered read LBA=%u\n", sector + i);
				}
				std::memcpy(data + i * 2048, buffer.data(), buffer.size());
				++sectors_read;
				if (sectors_read <= 8 || sectors_read % 1024 == 0)
					ProbeLog("Physical disc: read OK LBA=%u count=1 total_sectors=%llu\n", sector + i, static_cast<unsigned long long>(sectors_read));
			}
			return true;
		}

		// (AI-assisted) Play-time reads: one READ(12) for the whole chunk instead of one command
		// per 2 KiB sector. Detection keeps the single-sector path above (the Iron Man 32 KiB
		// timeout at LBA 16 happened there). Any multi-sector failure falls back to that path for
		// this chunk; two failures turn multi-sector reads off for the session. A media change or
		// removal is never retried. Needs proper testing on the physical PS4 drive.
		bool ReadChunk(uint32_t sector, uint32_t count, uint8_t* data)
		{
			if (count > 1 && multi_sector)
			{
				uint8_t cdb[12]{0xa8};
				PutBE32(cdb + 2, sector);
				PutBE32(cdb + 6, count);
				if (Command(cdb, sizeof(cdb), data, count * 2048, true, 0, 5000))
				{
					sectors_read += count;
					++chunk_reads;
					if (chunk_reads <= 4 || chunk_reads % 512 == 0)
						ProbeLog("Physical disc: chunk read OK LBA=%u count=%u chunk_reads=%llu\n", sector, count,
							static_cast<unsigned long long>(chunk_reads));
					return true;
				}
				if ((sense >> 16) == 6 || (sense & 0xffff00) == 0x023a00)
					return false;
				++multi_failures;
				ProbeLog("Physical disc: chunk read failed LBA=%u count=%u failures=%u; single-sector fallback\n",
					sector, count, multi_failures);
				if (multi_failures >= 2)
				{
					multi_sector = false;
					ProbeLog("Physical disc: multi-sector reads disabled for this disc\n");
				}
				if ((cam_status & 0x3f) == 0x0b && !Ready())
					return false;
			}
			return Read(sector, count, data);
		}

		CacheSlot* Find(uint32_t sector)
		{
			for (CacheSlot& slot : slots)
			{
				if (slot.count && sector >= slot.start && sector - slot.start < slot.count)
					return &slot;
			}
			return nullptr;
		}

		// Fills the least recently used slot with the chunk starting at sector. Caller holds mutex.
		CacheSlot* Fill(uint32_t sector, bool prefetch, bool single = false)
		{
			CacheSlot& slot = slots[0].used <= slots[1].used ? slots[0] : slots[1];
			slot.count = 0;
			const uint32_t count = single ? 1u : std::min(chunk, info.sectors - sector);
			if (!Ready() || !ReadChunk(sector, count, slot.data.data()))
			{
				if (prefetch)
				{
					++prefetch_failures;
					ProbeLog("Physical disc: prefetch failed LBA=%u failures=%u\n", sector, prefetch_failures);
					return nullptr;
				}
				failed = true; // Never return stale sectors or silently switch media after removal.
				ProbeLog("Physical disc: read stopped at LBA=%u; leave the game and refresh Disc\n", sector);
				return nullptr;
			}
			slot.start = sector;
			slot.count = count;
			slot.used = ++use_clock;
			return &slot;
		}

		bool ReadAhead() const { return chunk > 1 && prefetch_failures < 3; }

		bool Identify()
		{
			if (!Connect())
				return false;
			{
				// (AI-assisted) INQUIRY: the drive's name, for the log and for Sony's speed command (PS-SYSTEM drives only).
				std::array<uint8_t, 96> inquiry{};
				const uint8_t cdb[6]{0x12, 0, 0, 0, 96, 0};
				if (Command(cdb, sizeof(cdb), inquiry.data(), inquiry.size(), false, 36))
				{
					auto field = [&](size_t from, size_t to) {
						std::string text(reinterpret_cast<const char*>(inquiry.data() + from), to - from);
						while (!text.empty() && (text.back() == ' ' || text.back() == '\0'))
							text.pop_back();
						return text;
					};
					drive = field(8, 16) + " | " + field(16, 32) + " | " + field(32, 36);
					ProbeLog("Physical disc: drive %s\n", drive.c_str());
				}
			}
			if (!Ready())
			{
				if ((sense >> 16) != 6 && (cam_status & 0x3f) != 0x0b)
					return false;
				ProbeLog("Physical disc: initial readiness retry CAM=%08x sense=%06x\n", cam_status, sense);
				if (!Ready())
					return false;
			}
			ProbeLog("Physical disc: drive ready; querying DVD profile\n");
			std::array<uint8_t, 2052> response{};
			const uint8_t config[10]{0x46, 0, 0, 0, 0, 0, 0, 8, 4, 0};
			if (!Command(config, sizeof(config), response.data(), response.size(), false, 8))
				return false;
			const uint16_t profile = uint16_t(response[6]) << 8 | response[7];
			ProbeLog("Physical disc: current profile=%04x\n", profile);
			if (!DVDProfile(profile))
			{
				error = profile == 0 ? "No disc inserted." : "Unsupported media. This build supports PS2 DVDs only.";
				return false;
			}
			response.fill(0);
			const uint8_t capacity[10]{0x25};
			if (!Command(capacity, sizeof(capacity), response.data(), 8))
				return false;
			const uint32_t last = BE32(response.data());
			if (BE32(response.data() + 4) != 2048 || last < 16 || last >= 0x800000)
			{
				error = "Unsupported DVD sector size or capacity.";
				return false;
			}
			info.sectors = last + 1;
			response.fill(0);
			const uint8_t physical[12]{0xad, 0, 0, 0, 0, 0, 0, 0, 8, 4, 0, 0};
			if (!Command(physical, sizeof(physical), response.data(), response.size(), false, 20))
				return false;
			if ((unsigned(response[0]) << 8 | response[1]) < 18)
			{
				error = "Incomplete DVD physical descriptor.";
				return false;
			}
			const unsigned layers = (response[6] >> 5) & 3;
			if (layers > 1)
			{
				error = "Unsupported DVD layer layout.";
				return false;
			}
			if (layers)
			{
				info.dual_type = (response[6] & 0x10) ? 2 : 1;
				const uint32_t first = BE32(response.data() + 8) & 0xffffff;
				const uint32_t end = BE32(response.data() + (info.dual_type == 2 ? 16 : 12)) & 0xffffff;
				if (end < first || end - first + 1 >= info.sectors)
				{
					error = "Invalid DVD layer break.";
					return false;
				}
				info.layer1_start = end - first + 1;
			}
			// Bounded ISO9660 root traversal. No dependency on the running VM's global CDVD.
			std::array<uint8_t, 2048> pvd{};
			if (!Read(16, 1, pvd.data()))
				return false;
			if (pvd[0] != 1 || std::memcmp(pvd.data() + 1, "CD001\1", 6) != 0 ||
				pvd[128] != 0 || pvd[129] != 8 || pvd[156] < 34)
			{
				error = "No supported ISO9660 filesystem on this DVD.";
				return false;
			}
			const uint32_t root = LE32(pvd.data() + 158), root_size = LE32(pvd.data() + 166);
			if (!root_size || root_size > 65536 || root != BE32(pvd.data() + 162) || root_size != BE32(pvd.data() + 170))
			{
				error = "Unsupported DVD root directory.";
				return false;
			}
			const uint32_t blocks = (root_size + 2047) / 2048;
			if (root >= info.sectors || blocks > info.sectors - root)
				return false;
			std::vector<uint8_t> directory(blocks * 2048);
			for (uint32_t i = 0; i < blocks; i += 16)
				if (!Read(root + i, std::min(16u, blocks - i), directory.data() + i * 2048))
					return false;
			for (size_t offset = 0; offset < root_size;)
			{
				const uint8_t* record = directory.data() + offset;
				const unsigned length = record[0];
				if (!length)
				{
					offset = (offset / 2048 + 1) * 2048;
					continue;
				}
				if (length < 34 || length > root_size - offset || length > 2048 - offset % 2048 || record[32] > length - 33)
					break;
				std::string name(reinterpret_cast<const char*>(record + 33), record[32]);
				for (char& c : name)
					c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
				if ((name == "SYSTEM.CNF;1" || name == "SYSTEM.CNF") && !(record[25] & 0x82))
				{
					const uint32_t extent = LE32(record + 2), size = LE32(record + 10);
					if (!size || size > 32768 || extent != BE32(record + 6) || size != BE32(record + 14))
						break;
					std::vector<uint8_t> cnf(((size + 2047) / 2048) * 2048);
					if (!Read(extent, static_cast<uint32_t>(cnf.size() / 2048), cnf.data()))
						return false;
					std::string text(reinterpret_cast<const char*>(cnf.data()), size);
					for (char& c : text)
						c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
					size_t pos = 0;
					while (pos < text.size())
					{
						const size_t end = text.find_first_of("\r\n", pos);
						std::string line = text.substr(pos, end == std::string::npos ? end : end - pos);
						line.erase(0, line.find_first_not_of(" \t"));
						if (line.compare(0, 5, "BOOT2") == 0)
						{
							const size_t eq = line.find_first_not_of(" \t", 5);
							const size_t colon = line.find(':', eq);
							if (eq != std::string::npos && line[eq] == '=' && colon != std::string::npos && line.find("CDROM", eq) < colon)
							{
								const size_t first = line.find_first_not_of("\\/ \t", colon + 1);
								if (first != std::string::npos)
								{
									std::string serial = line.substr(first, line.find_first_of("; \t", first) - first);
									const size_t slash = serial.find_last_of("\\/");
									if (slash != std::string::npos)
										serial.erase(0, slash + 1);
									serial.erase(std::remove(serial.begin(), serial.end(), '.'), serial.end());
									std::replace(serial.begin(), serial.end(), '_', '-');
									if (!serial.empty() && serial.size() <= 64)
									{
										info.serial = serial;
										ProbeLog("Physical disc: PS2 DVD %s sectors=%u dual=%d layer1=%u\n", serial.c_str(), info.sectors, info.dual_type, info.layer1_start);
										return true;
									}
								}
							}
						}
						if (end == std::string::npos)
							break;
						pos = end + 1;
					}
					break;
				}
				offset += length;
			}
			error = "No PS2 BOOT2 entry found in SYSTEM.CNF.";
			return false;
		}
	};

	Reader::Reader()
		: m_impl(std::make_unique<Impl>())
	{
	}
	Reader::~Reader() = default;
	std::unique_ptr<Reader> Reader::Open(std::string& error)
	{
		ProbeLog("Physical disc: detection started (single-sector read profile)\n");
		auto reader = std::unique_ptr<Reader>(new Reader());
		if (!reader->m_impl->Identify())
		{
			error = reader->m_impl->error.empty() ? "Invalid disc metadata." : reader->m_impl->error;
			ProbeLog("Physical disc: probe failed: %s\n", error.c_str());
			return {};
		}
		// (AI-assisted) Play-time chunk size. Markers in /data/PS4SX2/:
		// vm-disc-single-sector = the old one-sector-per-command reads, no read-ahead;
		// vm-disc-chunk-32 = 64 KiB chunks instead of the default 32 KiB.
		auto& impl = *reader->m_impl;
		if (access("/data/PS4SX2/vm-disc-single-sector", F_OK) == 0)
			impl.chunk = 1;
		else if (access("/data/PS4SX2/vm-disc-chunk-32", F_OK) == 0)
			impl.chunk = 32;
		ProbeLog("Physical disc: play reads chunk=%u sectors, read-ahead %s\n", impl.chunk,
			impl.ReadAhead() ? "on" : "off");
		error.clear();
		return reader;
	}
	const Info& Reader::GetInfo() const { return m_impl->info; }
	bool Reader::CheckMedia()
	{
		std::lock_guard<std::mutex> lock(m_impl->mutex);
		if (m_impl->failed)
			return false;
		if (!m_impl->Ready())
			m_impl->failed = true;
		return !m_impl->failed;
	}
	bool Reader::ReadSector(uint32_t sector, uint8_t* buffer, bool single)
	{
		auto& r = *m_impl;
		std::lock_guard<std::mutex> lock(r.mutex);
		if (r.failed || sector >= r.info.sectors)
			return false;
		Impl::CacheSlot* slot = r.Find(sector);
		if (slot)
			++r.cache_hits;
		else if (!(slot = r.Fill(sector, false, single)))
			return false;
		slot->used = ++r.use_clock;
		std::memcpy(buffer, slot->data.data() + (sector - slot->start) * 2048, 2048);
		return true;
	}
	const std::string& Reader::DriveName() const { return m_impl->drive; }
	bool Reader::SetSpeed(uint8_t rotation, uint16_t speed)
	{
		auto& r = *m_impl;
		std::lock_guard<std::mutex> lock(r.mutex);
		if (r.drive.find("PS-SYSTEM") == std::string::npos)
		{
			ProbeLog("Physical disc: speed command not sent: drive '%s' is not a Sony PS-SYSTEM drive\n", r.drive.c_str());
			return false;
		}
		const uint8_t cdb[12]{0xdb, static_cast<uint8_t>(rotation & 3), static_cast<uint8_t>(speed >> 8), static_cast<uint8_t>(speed & 0xff)};
		const bool ok = r.Command(cdb, sizeof(cdb), nullptr, 0, true, 0, 10000);
		ProbeLog("Physical disc: Sony speed command rotation %u speed %u.%ux (DB %02x %02x %02x): %s sense=%06x\n", rotation & 3,
			(speed >> 4) & 15, speed & 15, rotation & 3, speed >> 8, speed & 0xff, ok ? "accepted" : "refused", ok ? 0u : r.sense);
		if (ok)
			r.speed_changed = !(rotation == 0 && speed == 0x20);
		return ok;
	}
	bool Reader::UseFasterSpeed()
	{
		return SetSpeed(1, 0x80) || SetSpeed(0, 0x32);
	}
	double Reader::TimeReads(uint32_t first, uint32_t mib)
	{
		auto& r = *m_impl;
		const uint32_t chunk = std::max<uint32_t>(1, std::min<uint32_t>(r.chunk, Impl::MaxChunk));
		const uint32_t warm = 1024, timed = mib * 512; // 2 MiB warm-up, then `mib` MiB
		if (first >= r.info.sectors || warm + timed > r.info.sectors - first)
			return 0.0;
		std::vector<uint8_t> buffer(chunk * 2048);
		std::lock_guard<std::mutex> lock(r.mutex);
		for (uint32_t s = first; s < first + warm; s += chunk)
			if (!r.ReadChunk(s, std::min(chunk, first + warm - s), buffer.data()))
				return 0.0;
		const auto begin = std::chrono::steady_clock::now();
		for (uint32_t s = first + warm; s < first + warm + timed; s += chunk)
			if (!r.ReadChunk(s, std::min(chunk, first + warm + timed - s), buffer.data()))
				return 0.0;
		const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - begin).count();
		return seconds > 0.0 ? static_cast<double>(timed) * 2048.0 / (1024.0 * 1024.0) / seconds : 0.0;
	}
	uint32_t Reader::CopyChunk() const
	{
		// Same transfer size as play-time reads (markers vm-disc-single-sector / vm-disc-chunk-32 apply).
		return std::max<uint32_t>(1, m_impl->chunk);
	}
	bool Reader::ReadForCopy(uint32_t sector, uint32_t count, uint8_t* buffer, uint32_t* bad_sector, std::string& error)
	{
		auto& r = *m_impl;
		std::lock_guard<std::mutex> lock(r.mutex);
		if (!count || count > Impl::MaxChunk || sector >= r.info.sectors || count > r.info.sectors - sector)
		{
			error = "Read outside the disc.";
			*bad_sector = sector;
			return false;
		}
		if (r.ReadChunk(sector, count, buffer))
			return true;
		// The chunk (and its single-sector fallback) failed: retry sector by sector to find the bad one.
		for (uint32_t i = 0; i < count; ++i)
		{
			bool ok = false;
			for (int attempt = 0; attempt < 3 && !ok; ++attempt)
			{
				const bool removed = (r.sense & 0xffff00) == 0x023a00 || (r.sense >> 16) == 6;
				if (removed && attempt > 0)
					break; // never retry a removed or changed disc
				ok = r.Read(sector + i, 1, buffer + i * 2048);
				if (!ok)
					ProbeLog("Physical disc: copy read failed LBA=%u attempt=%d sense=%06x CAM=%08x\n", sector + i, attempt + 1,
						r.sense, r.cam_status);
			}
			if (!ok)
			{
				*bad_sector = sector + i;
				const uint32_t key = r.sense >> 16;
				error = (r.sense & 0xffff00) == 0x023a00 ? "The disc was removed." :
				        key == 6                         ? "The disc was changed during the copy." :
				        key == 3                         ? "The disc cannot be read here: it may be scratched, dirty or damaged." :
				        (r.cam_status & 0x3f) == 0x0b    ? "The drive stopped answering (timeout)." :
				                                           (r.error.empty() ? "Read error." : r.error);
				return false;
			}
		}
		return true;
	}
	bool Eject(std::string& error)
	{
		Reader::Impl drive;
		if (!drive.Connect())
		{
			error = drive.error;
			return false;
		}
		// PREVENT ALLOW MEDIUM REMOVAL (allow); a drive that does not lock ignores it.
		const uint8_t allow[6]{0x1e, 0, 0, 0, 0, 0};
		if (!drive.Command(allow, sizeof(allow), nullptr, 0, true, 0, 5000))
			ProbeLog("Physical disc: allow medium removal refused (continuing)\n");
		// START STOP UNIT: LoEj=1, Start=0 -> eject.
		const uint8_t eject[6]{0x1b, 0, 0, 0, 0x02, 0};
		if (!drive.Command(eject, sizeof(eject), nullptr, 0, true, 0, 15000))
		{
			error = (drive.sense & 0xffff00) == 0x023a00 ? "No disc to eject." :
			        (drive.sense >> 16) == 5              ? "The drive refused the eject command. Use the eject button on the console." :
			                                                ("Eject failed: " + drive.error);
			ProbeLog("Physical disc: eject failed sense=%06x CAM=%08x\n", drive.sense, drive.cam_status);
			return false;
		}
		ProbeLog("Physical disc: eject command accepted\n");
		error.clear();
		return true;
	}
	bool Reader::TryReadCached(uint32_t sector, uint8_t* buffer, bool* want_prefetch)
	{
		auto& r = *m_impl;
		std::unique_lock<std::mutex> lock(r.mutex, std::try_to_lock);
		if (!lock.owns_lock() || r.failed || sector >= r.info.sectors)
			return false;
		Impl::CacheSlot* slot = r.Find(sector);
		if (!slot)
			return false;
		++r.cache_hits;
		slot->used = ++r.use_clock;
		std::memcpy(buffer, slot->data.data() + (sector - slot->start) * 2048, 2048);
		const uint32_t next = slot->start + slot->count;
		*want_prefetch = r.ReadAhead() && next < r.info.sectors && !r.Find(next);
		return true;
	}
	void Reader::PrefetchAfter(uint32_t sector)
	{
		auto& r = *m_impl;
		std::lock_guard<std::mutex> lock(r.mutex);
		if (r.failed || !r.ReadAhead())
			return;
		const Impl::CacheSlot* slot = r.Find(sector);
		if (!slot)
			return;
		const uint32_t next = slot->start + slot->count;
		if (next >= r.info.sectors || r.Find(next))
			return;
		if (r.Fill(next, true))
			++r.prefetches;
	}
} // namespace PS4Disc
