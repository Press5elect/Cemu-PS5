// Cemu-PS5 - the GamePad's Wi-Fi adapter: src/platform/ps5/gamepad/Rtl8821au.cpp with a made-up RTL8821AU
// (FakeRtl8821au.h). What it writes was compared with what Linux's driver writes when both had the same made-up chip; the sums
// at the end of Order() hold it to that.
//
// g++ -std=c++20 -O1 -I src/platform/ps5 -I src -I ps5/tests -o gamepad_radio_test ps5/tests/gamepad_radio_test.cpp
//     src/platform/ps5/gamepad/Rtl8821au.cpp src/platform/ps5/usb/UsbBus.cpp -pthread
// Exit code: 0 when everything passed, 1 otherwise.
// SPDX-FileCopyrightText: 2026 Press5elect
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
#include "gamepad/Rtl8821au.h"

#include "FakeRtl8821au.h"
#include "host_check.h"

#include <functional>
#include <random>
#include <utility>

using namespace ps5::gamepad;
using namespace ps5::test;
using std::chrono::milliseconds;
using Clock = std::chrono::steady_clock;

namespace
{
	const Mac kBurnt = {0x02, 0x11, 0x22, 0x33, 0x44, 0x55};
	const Mac kOurs = {0x02, 0xaa, 0xbb, 0xcc, 0xdd, 0xee};
	const Mac kPeer = {0x02, 0x01, 0x02, 0x03, 0x04, 0x05};

	Bytes Firmware() // made-up: a header of 32 bytes, then what the chip should get
	{
		Bytes bytes(32 + 9001);
		for (size_t i = 0; i < bytes.size(); ++i)
			bytes[i] = static_cast<uint8_t>(i * 7 + i / 251);
		return bytes;
	}

	std::array<uint8_t, 512> Description()
	{
		std::array<uint8_t, 512> map;
		map.fill(0xff);
		map[0] = 0x29;
		map[1] = 0x81;
		std::fill_n(map.begin() + 0x22, 14, uint8_t{0x26});
		map[0x30] = 0x1f; // one more for 802.11n, one less for 802.11a
		map[0xb9] = 0x22;
		map[0xba] = 0x1a;
		std::copy(kBurnt.begin(), kBurnt.end(), map.begin() + 0x107);
		return map;
	}

	bool Until(int longest, const std::function<bool()>& done)
	{
		for (const auto end = Clock::now() + milliseconds(longest); Clock::now() < end;)
		{
			if (done())
				return true;
			std::this_thread::sleep_for(milliseconds(1));
		}
		return done();
	}

	uint32_t Word(const Bytes& b, size_t i) { return b[4 * i] | b[4 * i + 1] << 8 | b[4 * i + 2] << 16 | static_cast<uint32_t>(b[4 * i + 3]) << 24; }
	bool SumIsRight(const Bytes& b)
	{
		uint16_t sum = 0;
		for (size_t i = 0; i < 32; i += 2)
			sum ^= static_cast<uint16_t>(b[i] | b[i + 1] << 8);
		return sum == 0;
	}

	struct Bench
	{
		std::shared_ptr<FakeChip> chip;
		std::shared_ptr<FakeAdapter> adapter;
		FakeWifiBus bus;
		std::string name, why;
		std::unique_ptr<Radio> radio;
		std::mutex mutex;
		std::vector<std::pair<Bytes, Received>> received;
		std::vector<std::string> lost;
		bool answers = false; // sends one frame for each it gets

		explicit Bench(int pipes = 3, FakeChip::Options options = {}, const std::array<uint8_t, 512>& map = Description())
			: chip(std::make_shared<FakeChip>(options)), adapter(std::make_shared<FakeAdapter>(chip, pipes))
		{
			chip->Describe(map);
			bus.devices.push_back({"/dev/ugen1.2", adapter});
		}
		bool Open()
		{
			radio = OpenRtl8821au(bus, name, why);
			adapter.reset(); // as on the console: the radio's own
			return radio != nullptr;
		}
		FakeAdapter& Adapter() { return *bus.devices.back().second; }
		bool Start(uint8_t channel = 36)
		{
			Radio::Setup setup;
			setup.address = kOurs;
			setup.channel = channel;
			setup.received = [this](const Received& r) {
				{
					std::scoped_lock lock(mutex);
					received.push_back({Bytes(r.frame.begin(), r.frame.end()), r});
				}
				if (answers)
				{
					Transmit t;
					t.frame = r.frame;
					radio->Send(t);
				}
			};
			setup.lost = [this](const char* text) {
				std::scoped_lock lock(mutex);
				lost.push_back(text);
			};
			return radio->Start(setup, why);
		}
		size_t Received_()
		{
			std::scoped_lock lock(mutex);
			return received.size();
		}
		std::vector<FakeChip::Write> Take()
		{
			std::scoped_lock lock(chip->mutex);
			return std::exchange(chip->writes, {});
		}
		std::vector<Bytes> Frames(uint8_t* endpoint = nullptr)
		{
			std::vector<Bytes> frames;
			for (const FakeChip::Write& write : Take())
				if (!write.bytes && write.value == 1)
				{
					frames.push_back(write.data);
					if (endpoint)
						*endpoint = static_cast<uint8_t>(write.address);
				}
			return frames;
		}
	};

	Bytes Frame(uint8_t control, size_t length, const Mac& to = kPeer, unsigned sequence = 0x123)
	{
		Bytes frame(length);
		for (size_t i = 24; i < length; ++i)
			frame[i] = static_cast<uint8_t>(i * 3);
		frame[0] = control;
		std::copy(to.begin(), to.end(), frame.begin() + 4);
		std::copy(kPeer.begin(), kPeer.end(), frame.begin() + 10);
		frame[22] = static_cast<uint8_t>(sequence << 4);
		frame[23] = static_cast<uint8_t>(sequence >> 4);
		return frame;
	}
	// As the chip hands a frame over: descriptor, report, frame and FCS, up to a multiple of 8.
	void Hand(Bytes& to, const Bytes& frame, uint8_t rate = 12, int signal = -40, uint32_t tsf = 77, uint32_t flags = 0, unsigned shift = 0)
	{
		to.resize((to.size() + 7) & ~size_t{7});
		const size_t at = to.size();
		to.resize(at + 24 + 32 + shift + frame.size() + 4);
		const auto put = [&](size_t word, uint32_t value) {
			for (size_t i = 0; i < 4; ++i)
				to[at + 4 * word + i] = static_cast<uint8_t>(value >> 8 * i);
		};
		put(0, static_cast<uint32_t>(frame.size() + 4) | 4u << 16 | shift << 24 | 1u << 26 | flags);
		put(3, rate);
		put(5, tsf);
		to[at + 24 + shift] = static_cast<uint8_t>(signal + 110);
		std::copy(frame.begin(), frame.end(), to.begin() + static_cast<std::ptrdiff_t>(at + 56 + shift));
	}

	Bytes Beacon(size_t& tim, uint8_t bits = 0)
	{
		Bytes beacon = Frame(0x80, 36, {255, 255, 255, 255, 255, 255}, 0);
		beacon.insert(beacon.end(), {0, 3, 'p', 'a', 'd', 1, 3, 0x8c, 0x98, 0xb0});
		tim = beacon.size();
		beacon.insert(beacon.end(), {5, 4, 0, 3, 0, bits});
		return beacon;
	}

	// A number for a list of writes: any other order or value has another one.
	uint32_t Sum(const std::vector<FakeChip::Write>& writes)
	{
		uint32_t hash = 2166136261u;
		const auto add = [&](uint32_t value) { hash = (hash ^ value) * 16777619u; };
		for (const FakeChip::Write& write : writes)
		{
			add(write.address);
			add(write.bytes);
			add(write.value);
			for (const uint8_t byte : write.data)
				add(byte);
		}
		return hash;
	}

	void Opening()
	{
		{
			FakeWifiBus none;
			std::string name, why;
			CHECK(!OpenRtl8821au(none, name, why) && why.find("plugged in") != std::string::npos, "%s", why.c_str());
			std::string systemWhy;
			CHECK(!OpenRadio(name, systemWhy) && !systemWhy.empty(), "a PC build has no USB");
		}
		{
			Bench bench; // the console's own radio is never opened, other devices are left alone
			auto other = std::make_shared<FakeAdapter>(bench.chip, 3);
			other->vendor = 0x057e;
			bench.bus.devices.insert(bench.bus.devices.begin(), {{ps5::usb::kConsoleRadioNode, other}, {"/dev/ugen0.3", other}});
			CHECK(bench.Open(), "%s", bench.why.c_str());
			CHECK(bench.bus.opened == std::vector<std::string>({"/dev/ugen0.3", "/dev/ugen1.2"}), "opened %zu", bench.bus.opened.size());
			CHECK(bench.name == "802.11ac NIC" && bench.radio->BurntAddress() == kBurnt, "%s", bench.name.c_str());
			CHECK(bench.chip->registers[0x34] == 0 && bench.chip->registers[0xcf] == 0, "the description's memory is closed again");
			const std::vector<FakeChip::Write> writes = bench.Take();
			CHECK(writes.size() > 60 && std::count_if(writes.end() - 10, writes.end(), [](const FakeChip::Write& w) { return w.address == 0x05; }) == 2, "off after reading");
		}
		for (const int error : {EBUSY, EIO})
		{
			Bench bench;
			bench.Adapter().openError = error;
			CHECK(!bench.Open() && (bench.why.find("holds it") != std::string::npos) == (error == EBUSY), "%d: %s", error, bench.why.c_str());
			CHECK(bench.Take().empty(), "nothing is written to an adapter somebody else has");
		}
		{
			Bench bench(1);
			CHECK(!bench.Open() && !bench.why.empty(), "one pipe out");
			Bench gone;
			gone.Adapter().Unplug();
			const auto begun = Clock::now();
			CHECK(!gone.Open() && gone.why.find("does not answer") != std::string::npos, "%s", gone.why.c_str());
			CHECK(Clock::now() - begun < milliseconds(300), "at once");
			Bench shaky;
			shaky.Adapter().controlFailures = 2;
			CHECK(shaky.Open(), "two requests that failed: asked again");
		}
		{
			Bench bench;
			for (const FirmwareAnswer answer : {FirmwareAnswer::Coming, FirmwareAnswer::Missing})
			{
				SetFirmware([answer](Bytes&) { return answer; });
				CHECK(!bench.Open() && bench.why.find("firmware") != std::string::npos && bench.Take().empty(), "%s", bench.why.c_str());
				bench.adapter = bench.bus.devices.back().second;
			}
			SetFirmware([](Bytes& bytes) { bytes = Firmware(); return FirmwareAnswer::Here; });
		}
		{
			// an empty description, and a damaged one
			std::array<uint8_t, 512> empty;
			empty.fill(0xff);
			Bench bench(3, {}, empty);
			CHECK(bench.Open() && (bench.radio->BurntAddress()[0] & 3) == 2, "a made-up address");
			CHECK(bench.Start(), "%s", bench.why.c_str());
			CHECK(bench.chip->registers[0xc24] <= 0x30, "never measured: a modest power, %02x", bench.chip->registers[0xc24]);
			Bench damaged;
			damaged.chip->cells.fill(0x70);
			CHECK(damaged.Open(), "%s", damaged.why.c_str());
		}
	}

	void Order()
	{
		FakeChip::Options options;
		options.seed = 5;
		uint32_t sums[3]{};
		for (int pipes = 2; pipes <= 4; ++pipes)
		{
			Bench bench(pipes, options);
			CHECK(bench.Open(), "%s", bench.why.c_str());
			bench.Take();
			bench.chip->options.seed = 5;
			CHECK(bench.Start(44), "%s", bench.why.c_str());
			const std::vector<FakeChip::Write> writes = bench.Take();
			sums[pipes - 2] = Sum(writes);
			FakeChip& chip = *bench.chip;
			std::scoped_lock lock(chip.mutex);

			const auto first = [&](uint16_t address, uint8_t bytes) {
				for (size_t i = 0; i < writes.size(); ++i)
					if (writes[i].address == address && writes[i].bytes == bytes)
						return i;
				return writes.size();
			};
			// power, memory's layout, firmware, MAC, baseband, gains, RF chip, channel, access point
			const size_t steps[] = {first(0x05, 1), first(0x1e0, 4), first(0x1000, 0), first(0x200, 4), first(0x81c, 4), first(0xc90, 4), first(0x608, 4), first(0x610, 1), first(0x55a, 2), first(0x618, 1)};
			for (size_t i = 1; i < std::size(steps); ++i)
				CHECK(steps[i - 1] < steps[i] && steps[i] < writes.size(), "%d pipes, step %zu at %zu after %zu", pipes, i, steps[i], steps[i - 1]);

			const Bytes firmware = Firmware();
			CHECK(chip.firmware == Bytes(firmware.begin() + 32, firmware.end()), "the firmware without its header, %zu bytes", chip.firmware.size());
			for (unsigned page = 0; page < 256; ++page)
				CHECK(chip.pages[page] == (page == 247 ? 255 : page == 255 ? 248 : page + 1), "page %u -> %u", page, chip.pages[page]);
			const uint32_t shared = chip.registers[0x202], own = chip.registers[0x200] + chip.registers[0x201] + chip.registers[0x216];
			CHECK(shared + own == 247, "pages for the queues: %u and %u", shared, own);
			CHECK(std::equal(kOurs.begin(), kOurs.end(), &chip.registers[0x610]) && std::equal(kOurs.begin(), kOurs.end(), &chip.registers[0x618]), "address and BSSID");
			CHECK((chip.registers[0x102] & 3) == 3, "an access point");
			CHECK(chip.registers[0x550] == 0x18, "the clock runs: %02x", chip.registers[0x550]);
			CHECK((chip.Get(0x608) & 0x3f) == 0x0e, "takes what is for us and for all, and nothing that is broken: %08x", chip.Get(0x608));
			CHECK(chip.registers[0x680] == 0, "decrypts nothing");
			CHECK((chip.radio[0x18] & 0xff) == 44 && (chip.radio[0x18] & 0xc00) == 0xc00, "channel 44, 20 MHz: %05x", chip.radio[0x18]);
			CHECK((chip.Get(0x440) & 0xfffff) == 0x150, "answers at 6, 12 and 24 Mb/s");
			CHECK(!(chip.registers[0x82f] & 0x80), "the baseband's first page is back");
			CHECK(chip.Get(0x500) == 0x002f3219 && chip.Get(0x504) == 0x005e4319 && chip.Get(0x508) == 0x0000642b && chip.Get(0x50c) == 0x0000a44f, "the queues' chances: %08x %08x %08x %08x",
				chip.Get(0x500), chip.Get(0x504), chip.Get(0x508), chip.Get(0x50c));
			// 0x26, with one less for 802.11a (+4 for its slow rates up to the limit of 15 dBm) and one more for 802.11n
			CHECK(chip.Get(0xc24) == 0x29292929 && chip.Get(0xc30) == 0x27292b2d, "power %08x %08x", chip.Get(0xc24), chip.Get(0xc30));
		}
		CHECK(sums[0] == 0x74d0175fu && sums[1] == 0x9fae2e9fu && sums[2] == 0x79ab22d0u, "what is written changed: 0x%08x 0x%08x 0x%08x", sums[0], sums[1], sums[2]);
	}

	void Sending()
	{
		for (int pipes = 2; pipes <= 4; ++pipes)
		{
			Bench bench(pipes);
			CHECK(bench.Open(), "%s", bench.why.c_str());
			Transmit early;
			const Bytes some = Frame(0x08, 60);
			early.frame = some;
			CHECK(!bench.radio->Send(early), "not before Start");
			CHECK(bench.Start(), "%s", bench.why.c_str());
			bench.Take();
			static constexpr uint8_t kEndpoints[3][4] = {{5, 6, 5, 5}, {5, 7, 6, 5}, {8, 7, 6, 6}};
			static constexpr uint8_t kSelect[] = {18, 0, 5, 6}, kRate[] = {4, 6, 8, 12, 13, 14, 15, 16, 17, 18, 19};
			uint64_t sent = 0;
			for (unsigned queue = 0; queue < 4; ++queue)
				for (unsigned rate = 0; rate < 11; ++rate)
				{
					const bool management = queue == 0, group = rate == 3, rts = (rate & 1) != 0;
					const Bytes frame = Frame(management ? 0x50 : 0x88, 100 + rate * 131, group ? Mac{1, 0, 0x5e, 0, 0, 1} : kPeer, 0xabc);
					Transmit transmit{frame, static_cast<Rate>(rate), static_cast<Queue>(queue), rts, 5};
					CHECK(bench.radio->Send(transmit), "queue %u rate %u", queue, rate);
					++sent;
					CHECK(Until(1000, [&] { return bench.radio->Counted().sent == sent; }), "carried");
					uint8_t endpoint = 0;
					const std::vector<Bytes> writes = bench.Frames(&endpoint);
					if (writes.size() != 1 || writes[0].size() != 40 + frame.size())
					{
						CHECK(false, "%zu writes", writes.size());
						continue;
					}
					const Bytes& w = writes[0];
					CHECK(endpoint == kEndpoints[pipes - 2][queue], "%d pipes, queue %u: pipe %u", pipes, queue, endpoint);
					CHECK(std::equal(frame.begin(), frame.end(), w.begin() + 40), "the frame as it was");
					CHECK(SumIsRight(w), "checksum");
					CHECK((Word(w, 0) & 0xffff) == frame.size() && w[2] == 40 && (w[3] & 1) == group && (w[3] & 4) && (w[3] >> 7) == management, "word 0: %08x", Word(w, 0));
					CHECK((Word(w, 1) >> 8 & 31) == kSelect[queue], "word 1: %08x", Word(w, 1));
					CHECK((Word(w, 3) & 0x1500) == (rts ? 0x1500u : 0x500u), "word 3: %08x", Word(w, 3));
					CHECK((Word(w, 4) & 0x7f) == kRate[rate] && (Word(w, 4) >> 17 & 0x7f) == (5 << 1 | 1), "word 4: %08x", Word(w, 4));
					CHECK(management ? (Word(w, 8) & 0x8000) != 0 : Word(w, 9) >> 12 == 0xabc, "the number");
				}
			for (const size_t length : {size_t{0}, size_t{23}, size_t{2401}})
			{
				const Bytes frame(length);
				Transmit transmit;
				transmit.frame = frame;
				CHECK(!bench.radio->Send(transmit), "%zu bytes", length);
			}
		}

		// many at once, from two threads: all of them, in each thread's order, and never too long a write
		Bench bench;
		CHECK(bench.Open() && bench.Start(), "%s", bench.why.c_str());
		bench.Take();
		std::atomic<unsigned> taken{0};
		const auto sender = [&](Queue queue, uint8_t mark) {
			for (unsigned i = 0; i < 2000; ++i)
			{
				Bytes frame = Frame(0x88, 60 + i % 1500, kPeer, i);
				frame[30] = mark;
				Transmit transmit{frame, Rate::Mcs7, queue};
				while (!bench.radio->Send(transmit))
					std::this_thread::sleep_for(milliseconds(1));
				++taken;
			}
		};
		std::thread other([&] { sender(Queue::Video, 1); });
		sender(Queue::BestEffort, 2);
		other.join();
		CHECK(Until(3000, [&] { return bench.radio->Counted().sent == 4000; }), "sent %llu", static_cast<unsigned long long>(bench.radio->Counted().sent));
		unsigned next[3]{};
		size_t together = 0;
		for (const Bytes& write : bench.Frames())
		{
			CHECK(write.size() <= 20480 && SumIsRight(write), "%zu bytes", write.size());
			const size_t count = std::max<size_t>(write[31], 1);
			size_t at = 0, found = 0;
			while (at + 40 < write.size())
			{
				const Bytes one(write.begin() + static_cast<std::ptrdiff_t>(at), write.end());
				CHECK(found == 0 || (SumIsRight(one) && one[31] == 0), "each one's checksum");
				const uint8_t mark = one[70];
				const unsigned number = Word(one, 9) >> 12;
				if (mark == 1 || mark == 2)
					CHECK(number == next[mark]++ % 4096, "in order: %u", number);
				else
					CHECK(false, "a frame of nobody");
				at += (40 + (Word(one, 0) & 0xffff) + 7) & ~size_t{7};
				++found;
			}
			CHECK(found == count && count <= 6, "%zu frames, said to be %zu", found, count);
			together += count > 1;
		}
		CHECK(next[1] == 2000 && next[2] == 2000, "%u and %u", next[1], next[2]);
		std::printf("  writes with several frames: %zu\n", together);
	}

	void Receiving()
	{
		Bench bench;
		bench.answers = true;
		CHECK(bench.Open() && bench.Start(), "%s", bench.why.c_str());
		CHECK(Until(1000, [&] { return bench.Adapter().Reading() == 4; }), "four reads wait");
		bench.Take();
		const Bytes one = Frame(0x40, 90, {255, 255, 255, 255, 255, 255}), two = Frame(0x88, 1501, kOurs), three = Frame(0x08, 28, kOurs);
		Bytes read;
		Hand(read, one, 4, -71, 1000);
		Hand(read, two, 19, -33, 2000, 0, 2);
		Hand(read, three, 12, -50, 3000);
		bench.Adapter().Receive(read);
		CHECK(Until(1000, [&] { return bench.Received_() == 3; }), "%zu", bench.Received_());
		if (bench.received.size() == 3)
		{
			CHECK(bench.received[0].first == one && bench.received[0].second.signal == -71 && bench.received[0].second.tsf == 1000, "%d dBm", bench.received[0].second.signal);
			CHECK(bench.received[1].first == two && bench.received[1].second.signal == -33 && bench.received[1].second.tsf == 2000, "%d dBm", bench.received[1].second.signal);
			CHECK(bench.received[2].first == three, "the third");
		}
		CHECK(Until(1000, [&] { return bench.radio->Counted().sent == 3; }), "answered from the callback");

		// What is no frame, and what cannot be: the frames before it count, and nothing outside of the read is touched.
		const auto after = [&](Bytes bytes, size_t good, const char* what) {
			const size_t before = bench.Received_();
			bench.Adapter().Receive(bytes);
			Bytes last;
			Hand(last, three);
			bench.Adapter().Receive(last);
			CHECK(Until(1000, [&] { return bench.Received_() == before + good + 1; }), "%s: %zu", what, bench.Received_() - before);
		};
		Bytes base;
		Hand(base, one);
		const auto with = [&](size_t word, uint32_t clear, uint32_t set) { // a second one with other bits, then a third
			Bytes b = base;
			b.resize((b.size() + 7) & ~size_t{7});
			const size_t at = b.size();
			Hand(b, two);
			uint32_t value = 0;
			std::memcpy(&value, &b[at + 4 * word], 4);
			value = (value & ~clear) | set;
			std::memcpy(&b[at + 4 * word], &value, 4);
			Hand(b, three);
			return b;
		};
		after(with(0, 0, 1u << 14), 2, "a wrong FCS");
		CHECK(bench.radio->Counted().badFcs == 1, "counted");
		after(with(2, 0, 1u << 28), 2, "the firmware's message");
		after(with(3, 0x7f, 84), 1, "a rate there is not");
		after(with(0, 15u << 16, 3u << 16), 1, "a report of another size");
		after(with(0, 15u << 16, 0), 1, "a report's strength without a report");
		after(with(0, 0x3fff, 0x3fff), 1, "longer than any");
		after(with(0, 0x3fff, 0x2000), 1, "longer than the read");
		after(with(0, 0x3fff, 4), 1, "nothing but an FCS");
		for (size_t cut = 0; cut < read.size(); cut += 5)
		{
			Bytes part(read.begin(), read.begin() + static_cast<std::ptrdiff_t>(cut));
			if (cut)
				bench.Adapter().Receive(part);
		}
		std::minstd_rand dice(3);
		for (int i = 0; i < 3000; ++i)
		{
			Bytes noise = i % 2 ? read : Bytes(dice() % 700 + 1);
			for (size_t n = i % 2 ? 1 + dice() % 4 : noise.size(); n; --n)
				noise[i % 2 ? dice() % 60 : n - 1] = static_cast<uint8_t>(dice());
			bench.Adapter().Receive(noise);
		}
		bench.Adapter().Receive({}); // a read that fails, then goes on
		bench.answers = false;
		Bytes last;
		Hand(last, Frame(0x08, 1234, kOurs));
		bench.Adapter().Receive(last);
		CHECK(Until(3000, [&] {
			std::scoped_lock lock(bench.mutex);
			return bench.received.back().first.size() == 1234;
		}), "goes on");
		CHECK(Until(1000, [&] { return bench.Adapter().Reading() == 4; }), "four reads wait again");
		CHECK(bench.lost.empty(), "not lost");
	}

	void BeaconAndClock()
	{
		Bench bench;
		CHECK(bench.Open() && bench.Start(), "%s", bench.why.c_str());
		bool valid = false;
		size_t tim = 0;
		Bytes beacon = Beacon(tim);
		CHECK(!bench.radio->SetBeacon(Bytes(20), 0, 100) && !bench.radio->SetBeacon(beacon, tim, 0), "no beacon");
		bench.Take();
		CHECK(bench.radio->SetBeacon(beacon, tim, 100), "taken");
		CHECK(Until(2000, [&] {
			std::scoped_lock lock(bench.chip->mutex);
			return bench.chip->beacons == 1 && (bench.chip->registers[0x422] & 0x40);
		}), "there");
		{
			std::scoped_lock lock(bench.chip->mutex);
			FakeChip& chip = *bench.chip;
			CHECK(chip.beacon == beacon, "as it was");
			CHECK(chip.registers[0x554] == 100 && chip.registers[0x5a8] == 2, "every 100 TU, a TIM's period of 3");
			CHECK((chip.Get(0x204) & 0xffff) == (0x8000 | 248), "from page 248");
			CHECK(chip.registers[0x550] == 0x18 && !(chip.registers[0x101] & 1), "the clock runs again");
			for (const FakeChip::Write& write : chip.writes)
				if (!write.bytes)
					CHECK(SumIsRight(write.data) && (write.data[5] & 31) == 16 && write.data[16] == 4 && write.address == 5, "the beacon's queue, 6 Mb/s");
		}
		// other bytes many times over: the last ones are in the end there
		for (uint8_t i = 1; i <= 100; ++i)
		{
			beacon = Beacon(tim, i);
			CHECK(bench.radio->SetBeacon(beacon, tim, 100), "%u", i);
			std::this_thread::sleep_for(std::chrono::microseconds(300));
		}
		CHECK(Until(2000, [&] {
			std::scoped_lock lock(bench.chip->mutex);
			return bench.chip->beacon == beacon;
		}), "the last one");

		// the clock goes round its low half in this time, and stood still for each beacon
		uint64_t before = 0;
		int64_t worst = 0;
		std::this_thread::sleep_for(milliseconds(20));
		for (const auto end = Clock::now() + milliseconds(1200); Clock::now() < end; std::this_thread::sleep_for(milliseconds(1)))
		{
			const uint64_t now = bench.radio->Tsf(valid);
			std::scoped_lock lock(bench.chip->mutex);
			worst = std::max(worst, std::abs(static_cast<int64_t>(bench.chip->Time() - now)));
			CHECK(valid && now + 300 >= before, "forward");
			before = now;
		}
		CHECK(before > 0xffffffffull && worst < 20000, "off by %lld us at most", static_cast<long long>(worst));
		std::printf("  the clock was off by %lld us at most\n", static_cast<long long>(worst));

		// a beacon the chip does not take is given again
		{
			std::scoped_lock lock(bench.chip->mutex);
			bench.chip->options.ignoresBeacon = true;
		}
		beacon = Beacon(tim, 200);
		bench.radio->SetBeacon(beacon, tim, 100);
		std::this_thread::sleep_for(milliseconds(250));
		{
			std::scoped_lock lock(bench.chip->mutex);
			bench.chip->options.ignoresBeacon = false;
		}
		CHECK(Until(2000, [&] {
			std::scoped_lock lock(bench.chip->mutex);
			return bench.chip->beacon == beacon;
		}), "in the end");
	}

	void Care()
	{
		Bench bench;
		CHECK(bench.Open() && bench.Start(), "%s", bench.why.c_str());
		const auto gain = [&] {
			std::scoped_lock lock(bench.chip->mutex);
			return bench.chip->registers[0xc50] & 0x7f;
		};
		{
			std::scoped_lock lock(bench.chip->mutex);
			bench.chip->Put(0xf48, 9000); // much noise is taken for frames
			bench.chip->options.thermometer = 0x22;
		}
		const int before = gain();
		uint32_t swing = 0;
		{
			std::scoped_lock lock(bench.chip->mutex);
			swing = bench.chip->Get(0xc1c) >> 21;
		}
		CHECK(Until(5000, [&] { return gain() > before; }), "hears less: %x", gain());
		CHECK(Until(5000, [&] {
			std::scoped_lock lock(bench.chip->mutex);
			return bench.chip->Get(0xc1c) >> 21 > swing;
		}), "warmer: more swing");
	}

	void Losing()
	{
		{
			Bench bench;
			CHECK(bench.Open() && bench.Start(), "%s", bench.why.c_str());
			bench.Adapter().Unplug();
			CHECK(Until(1000, [&] { std::scoped_lock lock(bench.mutex); return !bench.lost.empty(); }), "said so");
			std::this_thread::sleep_for(milliseconds(400));
			CHECK(bench.lost.size() == 1 && bench.lost[0] == "unplugged", "once: %zu", bench.lost.size());
			const Bytes frame = Frame(0x08, 60);
			Transmit transmit;
			transmit.frame = frame;
			bool valid = true;
			bench.radio->Tsf(valid);
			CHECK(!bench.radio->Send(transmit) && !valid, "nothing works any more");
			const auto begun = Clock::now();
			bench.radio.reset();
			CHECK(Clock::now() - begun < milliseconds(300), "gone quickly");
		}
		{
			Bench bench; // it stops answering, the bulk pipes do not tell
			CHECK(bench.Open() && bench.Start(), "%s", bench.why.c_str());
			bench.Adapter().controlFailures = 1000000;
			CHECK(Until(1500, [&] { std::scoped_lock lock(bench.mutex); return bench.lost.size() == 1; }), "said so");
		}
		{
			Bench bench; // it takes nothing
			CHECK(bench.Open() && bench.Start(), "%s", bench.why.c_str());
			bench.Adapter().blocked = true;
			const Bytes frame = Frame(0x08, 60);
			Transmit transmit;
			transmit.frame = frame;
			for (int i = 0; i < 200; ++i)
				bench.radio->Send(transmit);
			CHECK(Until(1500, [&] { std::scoped_lock lock(bench.mutex); return bench.lost.size() == 1; }), "said so");
		}
		{
			FakeChip::Options options;
			options.ignoresFirmware = true;
			Bench bench(3, options);
			CHECK(bench.Open() && !bench.Start() && bench.why.find("firmware") != std::string::npos, "%s", bench.why.c_str());
			Bench channel;
			CHECK(channel.Open() && !channel.Start(6) && !channel.why.empty(), "no 2.4 GHz");
			CHECK(channel.Start(149), "then another one: %s", channel.why.c_str());
			CHECK(!channel.Start(149), "once");
		}
		for (int after = 0; after < 40; ++after) // unplugged in the middle of the start
		{
			Bench bench;
			CHECK(bench.Open(), "%s", bench.why.c_str());
			std::thread hand([&] {
				std::this_thread::sleep_for(milliseconds(after * 6));
				bench.Adapter().Unplug();
			});
			const bool started = bench.Start();
			CHECK(started || !bench.why.empty(), "says why");
			hand.join();
			bench.radio.reset();
		}
	}

	void Ending()
	{
		for (int round = 0; round < 12; ++round)
		{
			Bench bench(2 + round % 3);
			CHECK(bench.Open() && bench.Start(), "%s", bench.why.c_str());
			size_t tim = 0;
			const Bytes beacon = Beacon(tim), frame = Frame(0x08, 300);
			Transmit transmit;
			transmit.frame = frame;
			bench.radio->SetBeacon(beacon, tim, 100);
			for (int i = 0; i < 50; ++i)
			{
				Bytes read;
				Hand(read, frame);
				bench.Adapter().Receive(read);
				bench.radio->Send(transmit);
			}
			std::this_thread::sleep_for(milliseconds(round));
			const auto begun = Clock::now();
			bench.radio.reset();
			CHECK(Clock::now() - begun < milliseconds(600), "in time");
			std::scoped_lock lock(bench.chip->mutex);
			CHECK(!bench.chip->writes.empty() && !bench.chip->writes.back().data.size(), "the last word is a register's");
			CHECK(bench.chip->registers[0x100] == 0 || bench.chip->registers[0x80] == 0, "off");
			CHECK(!(bench.chip->registers[0x03] & 4), "its processor is stopped");
		}
	}
}

int main()
{
	SetFirmware([](Bytes& bytes) { bytes = Firmware(); return FirmwareAnswer::Here; });
	const std::pair<const char*, void (*)()> tests[] = {{"opening", Opening}, {"order", Order}, {"sending", Sending}, {"receiving", Receiving},
		{"beacon and clock", BeaconAndClock}, {"care", Care}, {"losing", Losing}, {"ending", Ending}};
	for (const auto& [name, test] : tests)
	{
		std::printf("%s\n", name);
		test();
	}
	SetFirmware({});
	return CheckSummary("the GamePad's Wi-Fi adapter");
}
