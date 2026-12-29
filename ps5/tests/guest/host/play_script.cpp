// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - --play's script. See play_script.h. The slots' own source is compiled here: Cemu's precompiled header.
#undef Always
#include "frontend/StateSlots.cpp"
#include "play_script.h"

#include "input/PadSource.h"

#include "Cafe/CafeSystem.h"

#include <condition_variable>
#include <fstream>
#include <sstream>

extern void (*g_ps5BeforeOverlayHook)();   // LatteRenderTarget.cpp
extern std::atomic<uint64> g_ps5ScanPictures[2];

namespace ps5::play
{
	namespace
	{
		using Clock = std::chrono::steady_clock;

		class Pad final : public input::IPadSource
		{
		public:
			std::atomic<uint32_t> buttons{0};
			bool Frame(int slot, input::PadFrame& out) override
			{
				if (slot)
					return false;
				out = {};
				out.buttons = buttons;
				out.connected = true;
				return true;
			}
			int TakeMotion(int, input::MotionSample*, int) override { return 0; }
			void SetRumble(int, uint8_t, uint8_t) override {}
			input::TouchConfig Touch(int) const override { return {}; }
		};
		Pad s_pad;

		struct Wanted
		{
			std::mutex mutex;
			std::condition_variable there;
			bool done = false, whole = false;
			ui::Image image;
		};
		std::mutex s_wantedMutex;
		std::shared_ptr<Wanted> s_wanted;

		void BeforeOverlay()
		{
			std::shared_ptr<Wanted> wanted;
			{
				std::lock_guard lock(s_wantedMutex);
				wanted = std::exchange(s_wanted, nullptr);
			}
			frontend::PrepareStatePictures(true);
			if (wanted)
				g_renderer->RequestScreenshot([wanted](const std::vector<uint8>& rgb, int width, int height, bool) -> std::optional<std::string> {
					std::lock_guard lock(wanted->mutex);
					if (wanted->whole)
					{
						wanted->image.width = width;
						wanted->image.height = height;
						for (size_t i = 0; i < rgb.size(); ++i)
						{
							wanted->image.rgba.push_back(rgb[i]);
							if (i % 3 == 2)
								wanted->image.rgba.push_back(255);
						}
					}
					else
						wanted->image = frontend::SmallPicture(rgb, width, height);
					wanted->done = true;
					wanted->there.notify_all();
					return std::nullopt;
				});
		}

		ui::Image Take(bool whole)
		{
			const auto wanted = std::make_shared<Wanted>();
			wanted->whole = whole;
			{
				std::lock_guard lock(s_wantedMutex);
				s_wanted = wanted;
			}
			std::unique_lock lock(wanted->mutex);
			wanted->there.wait_for(lock, std::chrono::seconds(10), [&] { return wanted->done; });
			return wanted->image;
		}
	}

	struct Script::Data
	{
		struct Line
		{
			double at = 0;
			std::string word, what;
			int number = 0;
		};
		std::vector<Line> lines;
		size_t next = 0;
		frontend::StateSlots slots;
		bool ok = true, ended = false, busy = false, refused = false;
		double seconds = 0;
		Clock::time_point last{}, letGo{};
		explicit Data(uint64_t titleId) : slots(titleId, [] { return Take(false); }) {}
	};

	Script::Script(const std::string& file, uint64_t titleId) : d(std::make_unique<Data>(titleId))
	{
		std::ifstream in(file);
		for (std::string text; std::getline(in, text);)
		{
			std::istringstream words(text);
			Data::Line line;
			if (words >> line.at >> line.word)
			{
				words >> line.what >> line.number;
				d->lines.push_back(line);
			}
		}
		input::SetPadSource(&s_pad);
		g_ps5BeforeOverlayHook = BeforeOverlay;
	}

	Script::~Script()
	{
		g_ps5BeforeOverlayHook = nullptr;
		frontend::ForgetStatePictures();
	}

	bool Script::Right() const { return d->ok && d->ended; }

	bool Script::Poll()
	{
		const auto now = Clock::now();
		const double passed = d->last == Clock::time_point{} ? 0 : std::chrono::duration<double>(now - d->last).count();
		d->last = now;
		if (!g_ps5ScanPictures[0])
			return false;
		if (d->busy)
		{
			std::string says;
			ui::StateEnd end{};
			if (!d->slots.Done(says, end))
				return false;
			std::printf("play: %s\n", says.c_str());
			std::fflush(stdout);
			d->busy = false;
			if (end == ui::StateEnd::StartAgain)
				return d->ended = true; // --play-state is the start that follows
			if (says.starts_with("Not ") != d->refused)
				d->ok = false;
			CafeSystem::ResumeTitle();
			return !d->ok;
		}
		d->seconds += passed;
		if (s_pad.buttons && now >= d->letGo)
			s_pad.buttons = 0;
		if (d->next >= d->lines.size() || d->seconds < d->lines[d->next].at)
			return false;
		const Data::Line& line = d->lines[d->next++];
		if (line.word == "end")
			return d->ended = true;
		if (line.word == "press")
		{
			s_pad.buttons = 1u << std::atoi(line.what.c_str());
			d->letGo = now + std::chrono::milliseconds(line.number ? line.number : 200);
		}
		else if (line.word == "shot")
		{
			const ui::Image image = Take(true);
			const bool written = !image.Empty() && ui::WritePngFile(line.what, image);
			std::printf("play: picture %llu %s %s\n", static_cast<unsigned long long>(g_ps5ScanPictures[0].load()), written ? "is" : "is NOT", line.what.c_str());
			d->ok = d->ok && written;
		}
		else
		{
			CafeSystem::PauseTitle();
			d->busy = true;
			d->refused = line.what.ends_with('!');
			d->slots.Start(line.word == "save" ? ui::StateAction::Save : line.word == "load" ? ui::StateAction::Load : ui::StateAction::Delete, std::atoi(line.what.c_str()) - 1);
		}
		std::fflush(stdout);
		return false;
	}
}
