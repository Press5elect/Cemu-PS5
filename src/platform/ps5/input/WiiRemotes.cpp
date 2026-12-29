// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - real Wii Remotes: the places, and the thread that looks for a radio. See WiiRemotes.h.
#include "WiiRemotesInternal.h"

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <map>
#include <thread>

namespace ps5::input
{
	using namespace ps5::usb;
	using std::chrono::milliseconds;

	void WiiRemotes::Shared::Say(RadioState state, int error)
	{
		if (info.state == state && info.error == error)
			return;
		info.state = state;
		info.error = error;
		++changes;
	}

	void WiiRemotes::Shared::Came(int n)
	{
		Place& p = place[n];
		p = {};
		p.connection = ++connections;
		info.connected[n] = true;
		++changes;
		forReader.notify_all();
	}

	void WiiRemotes::Shared::Left(int n)
	{
		if (!place[n].connection)
			return;
		place[n] = {};
		info.connected[n] = false;
		++changes;
		awaitUntil = Clock::now() + milliseconds(options.consoleWait); // it may come back
		forReader.notify_all();
	}

	void WiiRemotes::Shared::LeaveAll()
	{
		for (int n = 0; n < kPlaces; ++n)
			Left(n);
	}

	void WiiRemotes::Shared::Heard(int n, const uint8_t* data, size_t length)
	{
		Place& p = place[n];
		if (!p.connection)
			return;
		if (p.in.size() >= kLine) // nobody reads: the newest are kept
			p.in.pop_front();
		std::pair<Report, uint8_t> report{};
		report.second = static_cast<uint8_t>(std::min(length, kReport));
		std::memcpy(report.first.data(), data, report.second);
		p.in.push_back(report);
	}

	void WiiRemotes::Shared::SetBonds(const std::vector<ps5::bluetooth::Bond>& bonds, const ps5::bluetooth::Address& host)
	{
		std::array<bool, 4> paired{};
		for (const auto& bond : bonds)
			if (bond.host == host && bond.place >= 0 && bond.place < kPlaces)
				paired[bond.place] = true;
		if (paired == info.paired)
			return;
		info.paired = paired;
		++changes;
	}

	void WiiRemotes::Shared::Call()
	{
		std::scoped_lock lock(callMutex);
		if (call)
			call();
	}

	void WiiRemotes::Shared::Run()
	{
		NameThread("WiiRemotes");
		struct Seen // what a node is, for as long as it is there
		{
			uint64_t identity = 0;
			Identity is;
			int error = 0;
			bool unusable = false;
			Clock::time_point again{}; // an error is looked at again
		};
		std::map<std::string, Seen> seen;
		int said = -1; // the last thing logged about having no radio
		std::unique_lock lock(mutex);
		while (!stop)
		{
			if (pause)
			{
				Say(RadioState::Resting);
				resting = true;
				forEnd.notify_all();
				forThread.wait(lock, [&] { return stop || !pause; });
				resting = false;
				seen.clear();
				continue;
			}
			const bool allowed = options.consoleRadio;
			// the console's chip is held only for something
			const bool wanted = search == 1 || (Clock::now() < awaitUntil && !options.bonds.empty());
			lock.unlock();

			std::vector<Node> nodes;
			errno = 0;
			const bool listed = bus->List(nodes);
			const int listError = listed ? nodes.empty() ? ENOENT : 0 : errno ? errno : EACCES;
			std::erase_if(seen, [&](const auto& known) {
				return std::none_of(nodes.begin(), nodes.end(), [&](const Node& node) { return node.path == known.first && node.identity == known.second.identity; });
			});
			const bool consoleThere = std::any_of(nodes.begin(), nodes.end(), [](const Node& node) { return node.path == kConsoleRadioNode; });

			Radio radio;
			RadioState state = RadioState::NoRadio;
			int error = 0;
			bool opened = false; // any node at all could be looked at
			std::string adapter;
			const auto look = [&](const Node& node, bool console) {
				auto at = seen.find(node.path);
				const auto now = Clock::now();
				std::shared_ptr<Device> device;
				if (at == seen.end() || (at->second.error && now >= at->second.again) || (console && !at->second.unusable))
				{
					const bool fresh = at == seen.end();
					Seen s;
					s.identity = node.identity;
					device = bus->Open(node, s.error);
					if (device && !device->Identify(s.is))
						s.error = errno ? errno : EIO, device.reset();
					if (s.error == EBUSY && fresh)
						Log("wii remotes: %s is in use by another program", node.path.c_str());
					if (s.error)
						s.again = now + std::chrono::seconds(10);
					else if (fresh && !IsBluetooth(s.is))
						Log("wii remotes: %s: %04x:%04x, class %02x/%02x/%02x, %s", node.path.c_str(), s.is.vendor, s.is.product, s.is.deviceClass, s.is.subclass, s.is.protocol, s.is.name.c_str());
					else if (fresh)
						Log("wii remotes: %s is a Bluetooth controller (%04x:%04x %s)", node.path.c_str(), s.is.vendor, s.is.product, s.is.name.c_str());
					at = seen.insert_or_assign(node.path, s).first;
				}
				Seen& s = at->second;
				opened = opened || !s.error;
				if (s.error)
				{
					if (console || ((s.error == EPERM || s.error == EACCES) && !error))
						error = s.error;
					if (console)
						state = s.error == EBUSY ? RadioState::Busy : RadioState::Failed;
					else if (s.error == EBUSY && IsBluetooth(s.is)) // looked at before
						state = RadioState::Busy;
					return;
				}
				if (!IsBluetooth(s.is))
				{
					if (console) // not where it was expected
						state = RadioState::Unsure;
					return;
				}
				char ids[16];
				std::snprintf(ids, sizeof(ids), "%04x:%04x", s.is.vendor, s.is.product);
				adapter = ids;
				const bool consoles = IsConsoleRadio(s.is);
				// Which is which: the console's chip is a known one at its known node. A known one elsewhere, an unknown one
				// there, or any controller while that node is missing could be either: it is not touched.
				if (console != consoles || (!console && !consoleThere))
				{
					state = RadioState::Unsure;
					if (!s.unusable)
						Log("wii remotes: %s (%s) could be the console's own Bluetooth chip or an adapter: it is left alone", node.path.c_str(), ids);
					s.unusable = true;
					return;
				}
				if (s.unusable)
				{
					state = RadioState::Failed;
					return;
				}
				if (!device)
					device = bus->Open(node, s.error);
				if (!device)
				{
					error = s.error;
					state = s.error == EBUSY ? RadioState::Busy : RadioState::Failed;
					s.again = now + std::chrono::seconds(10);
					return;
				}
				radio.console = console;
				radio.path = node.path;
				radio.name = ids;
				if (!FindEndpoints(device->Configuration(), s.is, radio))
				{
					Log("wii remotes: %s: its endpoints are not a Bluetooth controller's", node.path.c_str());
					s.unusable = true;
					state = RadioState::Failed;
					return;
				}
				radio.device = std::move(device);
			};
			// an adapter first; the console's node is not even opened for that
			RadioState adapterState = RadioState::NoRadio;
			for (const Node& node : nodes)
			{
				if (node.path == kConsoleRadioNode)
					continue;
				look(node, false);
				if (radio.device)
					break;
				if (state != RadioState::NoRadio)
					adapterState = state;
				state = RadioState::NoRadio;
			}
			state = adapterState;
			// then a DolphinBar
			bool bar = false;
			for (const Node& node : nodes)
			{
				const auto at = seen.find(node.path);
				if (radio.device || node.path == kConsoleRadioNode || at == seen.end())
					continue;
				Seen& s = at->second;
				if (IsBarInAnotherMode(s.is) && state == RadioState::NoRadio)
					state = RadioState::BarMode;
				if (!IsBar(s.is))
					continue;
				bar = true;
				state = s.error == EBUSY ? RadioState::Busy : RadioState::Failed;
				if (s.error || s.unusable)
					continue;
				radio.device = bus->Open(node, s.error);
				if (!radio.device)
				{
					error = s.error;
					state = s.error == EBUSY ? RadioState::Busy : RadioState::Failed;
					s.again = Clock::now() + std::chrono::seconds(10);
					continue;
				}
				radio.bar = true;
				radio.path = node.path;
				radio.name = "DolphinBar";
			}
			if (!radio.device && allowed && consoleThere && adapterState != RadioState::Unsure)
			{
				const char* other = options.other ? options.other() : nullptr;
				if (other)
				{
					if (said != 1000)
						Log("wii remotes: %s uses the console's Bluetooth: it is left alone", other);
					said = 1000;
					state = RadioState::Busy;
				}
				else if (!wanted)
					state = RadioState::Resting;
				else
				{
					error = 0;
					for (const Node& node : nodes)
						if (node.path == kConsoleRadioNode)
							look(node, true);
				}
			}
			if (radio.device)
			{
				said = -1;
				const std::string path = radio.path;
				{
					std::scoped_lock again(mutex);
					info.console = radio.console;
					info.bar = radio.bar;
					info.adapter = radio.name;
					Say(RadioState::Starting);
				}
				const RadioEnd end = radio.bar ? RunBar(*this, radio) : RunRadio(*this, radio);
				radio.device.reset(); // closed before anything else is looked at
				lock.lock();
				LeaveAll();
				info.search = info.search == ps5::bluetooth::RemoteHost::Progress::Searching || info.search == ps5::bluetooth::RemoteHost::Progress::Connecting ?
								  ps5::bluetooth::RemoteHost::Progress::None :
								  info.search;
				++changes;
				if (!radio.console)
					info.paired = {};
				if (end == RadioEnd::Unusable)
				{
					// An adapter: until it is plugged in again. The console's chip: until the player searches again.
					if (radio.console)
						search = -1, awaitUntil = Clock::now();
					else if (const auto at = seen.find(path); at != seen.end())
						{
						const bool busy = info.state == RadioState::Busy;
						at->second.unusable = !busy;
						at->second.error = busy ? EBUSY : 0;
						at->second.again = Clock::now() + std::chrono::seconds(10);
					}
					Wait(options.look); // its state stays for the player to see
				}
				else if (end == RadioEnd::Gone)
					seen.erase(path);
				continue;
			}
			if (state == RadioState::NoRadio && !opened)
			{
				error = listError ? listError : error;
				if (error)
					state = RadioState::NoAccess;
			}
			if (const int what = static_cast<int>(state) * 1000 + error; what != said && said != 1000)
			{
				said = what;
				if (state == RadioState::NoAccess)
					Log("wii remotes: the console's USB devices cannot be looked at (errno %d)", error);
				else if (state == RadioState::NoRadio)
					Log("wii remotes: no Bluetooth adapter and no DolphinBar (%zu USB nodes)", nodes.size());
				else if (state == RadioState::BarMode)
					Log("wii remotes: a DolphinBar in another mode than its fourth");
				else if ((state == RadioState::Busy || state == RadioState::Failed) && error)
					Log("wii remotes: the Bluetooth controller could not be opened (errno %d)%s", error, state == RadioState::Busy ? ": another program has it" : "");
			}
			if (state != RadioState::Busy)
				said = said == 1000 ? -1 : said;
			lock.lock();
			info.adapter = adapter;
			info.bar = bar;
			info.console = allowed && (state == RadioState::Resting || state == RadioState::Busy);
			// what a controller failed with says more than that it is not used now
			const bool failed = info.state == RadioState::NeedsFirmware || info.state == RadioState::Failed || info.state == RadioState::Busy;
			if (!failed || (state != RadioState::Failed && state != RadioState::Resting))
				Say(state, error);
			if (search == 1 && state != RadioState::Resting)
				search = -1; // nothing to search with
			forget = -1;
			Wait(options.look);
		}
		running = false;
		forEnd.notify_all();
	}

	void WiiRemotes::Shared::Wait(int time)
	{
		std::unique_lock lock(mutex, std::adopt_lock);
		const bool allowed = options.consoleRadio;
		const auto until = awaitUntil;
		forThread.wait_for(lock, milliseconds(time), [&] { return stop || pause || search == 1 || options.consoleRadio != allowed || awaitUntil != until; });
		lock.release();
	}

	// ------------------------------------------------------------------ the outside

	struct WiiRemotes::Thread
	{
		std::thread thread;
	};

	WiiRemotes::WiiRemotes() : m_shared(std::make_shared<Shared>()), m_thread(std::make_unique<Thread>()) {}

	WiiRemotes::~WiiRemotes()
	{
		(void)Stop(1500);
	}

	WiiRemotes& WiiRemotes::Instance()
	{
		static WiiRemotes* const remotes = new WiiRemotes; // never destroyed: other statics may still ask it
		return *remotes;
	}

	void WiiRemotes::Start(Bus* bus, Options options)
	{
		if (!bus)
			return;
		const auto shared = m_shared;
		std::scoped_lock lock(shared->mutex);
		if (shared->bus)
			return;
		shared->bus = bus;
		shared->options = std::move(options);
		shared->running = true;
		shared->awaitUntil = Shared::Clock::now() + milliseconds(shared->options.consoleWait);
		m_thread->thread = std::thread([shared] { shared->Run(); });
	}

	bool WiiRemotes::Stop(int time)
	{
		OnRemote({});
		const auto shared = m_shared;
		bool ended;
		{
			std::unique_lock lock(shared->mutex);
			if (!shared->bus || shared->stop)
				return true;
			shared->stop = true;
			shared->forThread.notify_all();
			shared->forReader.notify_all();
			ended = shared->forEnd.wait_for(lock, milliseconds(time), [&] { return !shared->running; });
			shared->LeaveAll();
			shared->Say(RadioState::Off);
		}
		if (!m_thread->thread.joinable())
			return ended;
		if (ended)
			m_thread->thread.join();
		else
		{
			m_thread->thread.detach(); // it has its share of the state, and ends when the kernel lets it
			Log("wii remotes: a USB request is still in the kernel; Cemu does not wait for it");
		}
		return ended;
	}

	RemotesInfo WiiRemotes::Info() const
	{
		std::scoped_lock lock(m_shared->mutex);
		return m_shared->info;
	}

	uint32_t WiiRemotes::Changes() const
	{
		std::scoped_lock lock(m_shared->mutex);
		return m_shared->changes;
	}

	void WiiRemotes::Search(bool on)
	{
		std::scoped_lock lock(m_shared->mutex);
		m_shared->search = on;
		m_shared->forThread.notify_all();
	}

	void WiiRemotes::Forget(int place)
	{
		std::scoped_lock lock(m_shared->mutex);
		m_shared->forget = place;
		m_shared->awaitUntil = Shared::Clock::now() + milliseconds(m_shared->options.consoleWait);
		m_shared->forThread.notify_all();
	}

	void WiiRemotes::AllowConsoleRadio(bool allow)
	{
		std::scoped_lock lock(m_shared->mutex);
		m_shared->options.consoleRadio = allow;
		if (allow)
			m_shared->awaitUntil = Shared::Clock::now() + milliseconds(m_shared->options.consoleWait);
		m_shared->forThread.notify_all();
	}

	void WiiRemotes::Await()
	{
		std::scoped_lock lock(m_shared->mutex);
		m_shared->awaitUntil = Shared::Clock::now() + milliseconds(m_shared->options.consoleWait);
		m_shared->forThread.notify_all();
	}

	void WiiRemotes::Pause(int time)
	{
		std::unique_lock lock(m_shared->mutex);
		if (!m_shared->running)
			return;
		m_shared->pause = true;
		m_shared->forThread.notify_all();
		m_shared->forEnd.wait_for(lock, milliseconds(time), [&] { return m_shared->resting || !m_shared->running; });
	}

	void WiiRemotes::Resume()
	{
		std::scoped_lock lock(m_shared->mutex);
		m_shared->pause = false;
		m_shared->awaitUntil = Shared::Clock::now() + milliseconds(m_shared->options.consoleWait);
		m_shared->forThread.notify_all();
	}

	uint32_t WiiRemotes::Connection(int place) const
	{
		if (place < 0 || place >= kPlaces)
			return 0;
		std::scoped_lock lock(m_shared->mutex);
		return m_shared->place[place].connection;
	}

	bool WiiRemotes::Send(int place, uint32_t connection, const uint8_t* data, size_t length)
	{
		if (place < 0 || place >= kPlaces || !length || length > kReport)
			return false;
		std::scoped_lock lock(m_shared->mutex);
		Shared::Place& p = m_shared->place[place];
		if (!connection || p.connection != connection)
			return false;
		if (p.out.size() >= Shared::kLine)
			p.out.pop_front();
		std::pair<Report, uint8_t> report{};
		std::memcpy(report.first.data(), data, length);
		report.second = static_cast<uint8_t>(length);
		p.out.push_back(report);
		return true;
	}

	bool WiiRemotes::Take(int place, uint32_t connection, Report& report, size_t& length)
	{
		length = 0;
		if (place < 0 || place >= kPlaces)
			return false;
		std::scoped_lock lock(m_shared->mutex);
		Shared::Place& p = m_shared->place[place];
		if (!connection || p.connection != connection)
			return false;
		p.taken = true;
		if (p.in.empty())
			return true;
		report = p.in.front().first;
		length = p.in.front().second;
		p.in.pop_front();
		return true;
	}

	void WiiRemotes::WaitForReport(int time)
	{
		const auto shared = m_shared;
		std::unique_lock lock(shared->mutex);
		const uint32_t changes = shared->changes, woken = shared->woken;
		shared->forReader.wait_for(lock, milliseconds(time), [&] {
			return shared->stop || shared->changes != changes || shared->woken != woken ||
				   std::any_of(shared->place.begin(), shared->place.end(), [](const Shared::Place& p) { return p.taken && !p.in.empty(); });
		});
	}

	void WiiRemotes::Wake()
	{
		std::scoped_lock lock(m_shared->mutex);
		++m_shared->woken;
		m_shared->forReader.notify_all();
	}

	void WiiRemotes::OnRemote(std::function<void()> call)
	{
		std::scoped_lock lock(m_shared->callMutex);
		m_shared->call = std::move(call);
	}
}
