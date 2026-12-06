// SPDX-FileCopyrightText: 2002-2026 PCSX2 Dev Team
// SPDX-License-Identifier: GPL-3.0+

// (AI-assisted) PCSX2's HTTPDownloader on the PS4's own SceHttp, for RetroAchievements (rcheevos) and
// anything else that downloads through HTTPDownloader. Same native HTTPS path and context as the cover
// downloader (CoverDownload.cpp). One worker thread on the helper cores runs the requests one after the
// other: callers (the CPU thread for achievements) never wait on the network, and the worker never runs
// on an emulator core. Design follows DuckStation-PS4's http_downloader_ps4.cpp (GPL-3.0), which uses
// libcurl instead. Needs proper testing on the console.

#include "common/HTTPDownloader.h"
#include "common/Console.h"
#include "common/Timer.h"

#include "ps4/core/ThreadAffinityPS4.h"

#include <orbis/Http.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <mutex>
#include <pthread.h>
#include <string>

// CoverDownload.cpp: the process-wide SceHttp context (loads the net/SSL/HTTP modules once).
int PS4HttpContext();

// OpenOrbis leaves these declarations untyped. PS4 ABI: (id, microseconds / enabled).
extern "C" int PS4HttpSetRecvTimeOut(int, unsigned int) __asm__("sceHttpSetRecvTimeOut");
extern "C" int PS4HttpSetAutoRedirect(int, int) __asm__("sceHttpSetAutoRedirect");

namespace
{
	constexpr size_t MaxResponseBytes = 32 * 1024 * 1024;
	constexpr unsigned TimeoutUs = 15 * 1000 * 1000;

	class HTTPDownloaderPS4 final : public HTTPDownloader
	{
	public:
		explicit HTTPDownloaderPS4(std::string user_agent)
			: m_user_agent(std::move(user_agent))
		{
			pthread_attr_t attr;
			if (pthread_attr_init(&attr) == 0)
			{
				pthread_attr_setstacksize(&attr, 1024 * 1024);
				m_thread_started = pthread_create(&m_thread, &attr, &WorkerEntry, this) == 0;
				pthread_attr_destroy(&attr);
			}
			if (!m_thread_started)
				Console.Error("PS4 HTTP: worker thread could not be created");
		}

		~HTTPDownloaderPS4() override
		{
			{
				std::lock_guard<std::mutex> lock(m_queue_lock);
				m_stop = true;
				if (m_current && m_current_sce_request >= 0)
					sceHttpAbortRequest(m_current_sce_request);
			}
			m_queue_cv.notify_all();
			if (m_thread_started)
				pthread_join(m_thread, nullptr);
		}

		bool IsUsable() const { return m_thread_started; }

	protected:
		struct PS4Request final : Request
		{
			std::atomic<bool> finished{false};
			s32 result_status = HTTP_STATUS_ERROR;
			std::string result_type;
			Data result_data;
		};

		Request* InternalCreateRequest() override { return new PS4Request(); }

		// Called with the base class's request lock held.
		void InternalPollRequests() override
		{
			for (Request* base : m_pending_http_requests)
			{
				PS4Request* req = static_cast<PS4Request*>(base);
				const Request::State state = req->state.load(std::memory_order_acquire);
				if ((state != Request::State::Started && state != Request::State::Receiving) ||
					!req->finished.load(std::memory_order_acquire))
				{
					continue;
				}

				req->status_code = req->result_status;
				req->content_type = std::move(req->result_type);
				req->data = std::move(req->result_data);
				req->content_length = static_cast<u32>(req->data.size());
				req->state.store(Request::State::Complete, std::memory_order_release);
			}
		}

		bool StartRequest(Request* base) override
		{
			if (!m_thread_started)
				return false;

			PS4Request* req = static_cast<PS4Request*>(base);
			req->start_time = Common::Timer::GetCurrentValue();
			req->state.store(Request::State::Started, std::memory_order_release);
			{
				std::lock_guard<std::mutex> lock(m_queue_lock);
				m_queue.push_back(req);
			}
			m_queue_cv.notify_one();
			return true;
		}

		void CloseRequest(Request* base) override
		{
			PS4Request* req = static_cast<PS4Request*>(base);
			{
				std::unique_lock<std::mutex> lock(m_queue_lock);
				const auto it = std::find(m_queue.begin(), m_queue.end(), req);
				if (it != m_queue.end())
				{
					m_queue.erase(it);
				}
				else if (m_current == req)
				{
					// Timed out or cancelled while running: stop the transfer and wait for the worker to let go.
					m_cancel_current = true;
					if (m_current_sce_request >= 0)
						sceHttpAbortRequest(m_current_sce_request);
					m_done_cv.wait(lock, [this, req]() { return m_current != req; });
				}
			}
			delete req;
		}

	private:
		static void* WorkerEntry(void* param)
		{
			static_cast<HTTPDownloaderPS4*>(param)->WorkerLoop();
			return nullptr;
		}

		void WorkerLoop()
		{
			pthread_setname_np(pthread_self(), "PS4 HTTP");
			// Created on whatever thread made the downloader (for achievements: the EE thread's core).
			PS4ThreadAffinity::ConfineCurrentThreadToHelperCores("PS4 HTTP");

			for (;;)
			{
				PS4Request* req;
				{
					std::unique_lock<std::mutex> lock(m_queue_lock);
					m_queue_cv.wait(lock, [this]() { return m_stop || !m_queue.empty(); });
					if (m_stop)
						return;
					req = m_queue.front();
					m_queue.pop_front();
					m_current = req;
					m_cancel_current = false;
				}

				Perform(req);

				{
					std::lock_guard<std::mutex> lock(m_queue_lock);
					m_current = nullptr;
					// After this the poll may complete and delete the request: don't touch it again.
					req->finished.store(true, std::memory_order_release);
				}
				m_done_cv.notify_all();
			}
		}

		bool Cancelled()
		{
			std::lock_guard<std::mutex> lock(m_queue_lock);
			return m_cancel_current || m_stop;
		}

		static std::string FindHeader(const char* headers, size_t size, const char* name)
		{
			const size_t name_len = std::strlen(name);
			size_t pos = 0;
			while (pos < size)
			{
				size_t end = pos;
				while (end < size && headers[end] != '\n')
					end++;
				size_t line_end = end;
				if (line_end > pos && headers[line_end - 1] == '\r')
					line_end--;
				if (line_end - pos > name_len && headers[pos + name_len] == ':')
				{
					bool match = true;
					for (size_t i = 0; i < name_len && match; i++)
						match = std::tolower(static_cast<unsigned char>(headers[pos + i])) ==
						        std::tolower(static_cast<unsigned char>(name[i]));
					if (match)
					{
						size_t value = pos + name_len + 1;
						while (value < line_end && (headers[value] == ' ' || headers[value] == '\t'))
							value++;
						return std::string(headers + value, line_end - value);
					}
				}
				pos = end + 1;
			}
			return {};
		}

		void Perform(PS4Request* req)
		{
			req->result_status = HTTP_STATUS_ERROR;

			const int context = PS4HttpContext();
			if (context < 0)
			{
				Console.Error("PS4 HTTP: no SceHttp context (network modules did not load)");
				return;
			}

			struct Handles
			{
				int tmpl = -1, connection = -1, request = -1;
				~Handles()
				{
					if (request >= 0)
						sceHttpDeleteRequest(request);
					if (connection >= 0)
						sceHttpDeleteConnection(connection);
					if (tmpl >= 0)
						sceHttpDeleteTemplate(tmpl);
				}
			} h;

			const bool post = (req->type == Request::Type::Post);
			const char* const method = post ? "POST" : "GET";
			const auto fail = [&](const char* step, int rc) {
				int err = 0;
				if (h.request >= 0)
					sceHttpGetLastErrno(h.request, &err);
				Console.Warning("PS4 HTTP: %s %s failed at %s: %#x (errno %d)", method, req->url.c_str(), step, rc, err);
			};

			h.tmpl = sceHttpCreateTemplate(context, m_user_agent.c_str(), ORBIS_HTTP_VERSION_1_1, 0);
			if (h.tmpl < 0)
				return fail("template", h.tmpl);

			// Certificate checks as for the covers: server verification, host name, dates, known CA.
			for (int rc : {sceHttpsEnableOption(h.tmpl, 0xbd), sceHttpSetResolveTimeOut(h.tmpl, TimeoutUs),
					 sceHttpSetConnectTimeOut(h.tmpl, TimeoutUs), sceHttpSetSendTimeOut(h.tmpl, TimeoutUs),
					 PS4HttpSetRecvTimeOut(h.tmpl, TimeoutUs), PS4HttpSetAutoRedirect(h.tmpl, 1)})
			{
				if (rc < 0)
					return fail("options", rc);
			}

			h.connection = sceHttpCreateConnectionWithURL(h.tmpl, req->url.c_str(), true);
			if (h.connection < 0)
				return fail("connection", h.connection);

			h.request = sceHttpCreateRequestWithURL(h.connection, post ? ORBIS_METHOD_POST : ORBIS_METHOD_GET,
				req->url.c_str(), post ? req->post_data.size() : 0);
			if (h.request < 0)
				return fail("request", h.request);
			{
				std::lock_guard<std::mutex> lock(m_queue_lock);
				if (m_cancel_current || m_stop)
					return;
				m_current_sce_request = h.request;
			}
			struct ClearCurrent
			{
				HTTPDownloaderPS4* self;
				~ClearCurrent()
				{
					std::lock_guard<std::mutex> lock(self->m_queue_lock);
					self->m_current_sce_request = -1;
				}
			} clear_current{this};

			if (post)
			{
				const int rc = sceHttpAddRequestHeader(h.request, "Content-Type", "application/x-www-form-urlencoded", 0);
				if (rc < 0)
					return fail("header", rc);
			}

			int rc = sceHttpSendRequest(h.request, post ? req->post_data.data() : nullptr, post ? req->post_data.size() : 0);
			if (rc < 0)
				return Cancelled() ? void() : fail("send", rc);

			int http_status = 0;
			rc = sceHttpGetStatusCode(h.request, &http_status);
			if (rc < 0)
				return fail("status", rc);

			char* headers = nullptr;
			size_t headers_size = 0;
			if (sceHttpGetAllResponseHeaders(h.request, &headers, &headers_size) >= 0 && headers)
				req->result_type = FindHeader(headers, headers_size, "Content-Type");

			std::array<char, 16384> buffer;
			Request::Data data;
			for (;;)
			{
				if (Cancelled())
					return;
				const int count = sceHttpReadData(h.request, buffer.data(), static_cast<uint32_t>(buffer.size()));
				if (count < 0)
					return fail("read", count);
				if (count == 0)
					break;
				if (data.size() + static_cast<size_t>(count) > MaxResponseBytes)
					return fail("read (response too large)", count);
				data.insert(data.end(), buffer.data(), buffer.data() + count);
			}

			req->result_data = std::move(data);
			req->result_status = http_status;
			DevCon.WriteLn("PS4 HTTP: %s %s -> %d, %zu bytes", method, req->url.c_str(), http_status, req->result_data.size());
		}

		std::string m_user_agent;
		pthread_t m_thread{};
		bool m_thread_started = false;

		// Guards the queue, the current request and its SceHttp request id.
		std::mutex m_queue_lock;
		std::condition_variable m_queue_cv;
		std::condition_variable m_done_cv;
		std::deque<PS4Request*> m_queue;
		PS4Request* m_current = nullptr;
		int m_current_sce_request = -1;
		bool m_cancel_current = false;
		bool m_stop = false;
	};
} // namespace

std::unique_ptr<HTTPDownloader> HTTPDownloader::Create(std::string user_agent)
{
	auto downloader = std::make_unique<HTTPDownloaderPS4>(std::move(user_agent));
	if (!downloader->IsUsable())
		return nullptr;
	return downloader;
}
