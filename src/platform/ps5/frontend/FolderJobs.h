// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - Settings > Folders' background jobs (FolderServices.h): a share tested, servers found, a folder
// on a share listed, a system file copied in. Each runs on a thread of its own and is polled from the
// launcher's thread. A job that is cancelled, or still running when the runner goes, is let go: its thread
// keeps the job's state alive (a shared_ptr, never a raw pointer into the runner's map), finishes its
// blocking call on its own and drops its result. Work must not reach into the runner's owner (copy what it
// needs into the closure). Header-only, so the host tests build it alone (ps5/tests/folders).
#pragma once

#include "ui/Folders.h"

#include <atomic>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <thread>
#include <utility>

namespace ps5::frontend
{
	class FolderJobRunner
	{
	public:
		// The work: what the job does, told when it has been cancelled (it may end early then).
		using Work = std::function<ps5::ui::FolderJobResult(const std::atomic<bool>& cancelled)>;

		FolderJobRunner() = default;
		FolderJobRunner(const FolderJobRunner&) = delete;
		FolderJobRunner& operator=(const FolderJobRunner&) = delete;

		~FolderJobRunner()
		{
			std::map<int, std::shared_ptr<Job>> jobs;
			{
				std::lock_guard<std::mutex> lock(m_mutex);
				jobs.swap(m_jobs);
			}
			for (auto& it : jobs)
				Release(it.second);
		}

		// A token (>= 1), or -1 when the thread could not be started.
		int Start(Work work)
		{
			auto job = std::make_shared<Job>();
			int token;
			{
				std::lock_guard<std::mutex> lock(m_mutex);
				token = m_nextToken++;
				m_jobs[token] = job;
			}
			try
			{
				job->thread = std::thread([job, work = std::move(work)]() {
					ps5::ui::FolderJobResult result = work(job->cancelled);
					if (!job->cancelled.load())
						job->result = std::move(result);
					job->done.store(true, std::memory_order_release);
				});
			}
			catch (...)
			{
				std::lock_guard<std::mutex> lock(m_mutex);
				m_jobs.erase(token);
				return -1;
			}
			return token;
		}

		// The result once, when the job is done (the token is forgotten then).
		bool Poll(int token, ps5::ui::FolderJobResult& out)
		{
			std::shared_ptr<Job> job;
			{
				std::lock_guard<std::mutex> lock(m_mutex);
				const auto it = m_jobs.find(token);
				if (it == m_jobs.end() || !it->second->done.load(std::memory_order_acquire))
					return false;
				job = it->second;
				m_jobs.erase(it);
			}
			if (job->thread.joinable())
				job->thread.join(); // done: the thread is at its end
			out = std::move(job->result);
			return true;
		}

		// The job's result is dropped; its thread is let go to finish on its own.
		void Cancel(int token)
		{
			std::shared_ptr<Job> job;
			{
				std::lock_guard<std::mutex> lock(m_mutex);
				const auto it = m_jobs.find(token);
				if (it == m_jobs.end())
					return;
				job = it->second;
				m_jobs.erase(it);
			}
			Release(job);
		}

		// Jobs not yet polled or cancelled (for the tests).
		size_t Pending()
		{
			std::lock_guard<std::mutex> lock(m_mutex);
			return m_jobs.size();
		}

	private:
		struct Job
		{
			std::thread thread;
			std::atomic<bool> done{false};
			std::atomic<bool> cancelled{false};
			ps5::ui::FolderJobResult result;
		};

		static void Release(const std::shared_ptr<Job>& job)
		{
			job->cancelled.store(true);
			if (!job->thread.joinable())
				return;
			if (job->done.load(std::memory_order_acquire))
				job->thread.join();
			else
				job->thread.detach(); // the closure holds its own shared_ptr to the job
		}

		std::mutex m_mutex;
		std::map<int, std::shared_ptr<Job>> m_jobs;
		int m_nextToken = 1;
	};
}
