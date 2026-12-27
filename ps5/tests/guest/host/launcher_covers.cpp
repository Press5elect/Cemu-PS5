// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - cemu-guest-host --covers-test: the library's covers with the games of --games (a folder, archives and disc
// images): from the games the first time, from the covers folder after that, and the game's again when anything is wrong.
#undef Always
#include <unistd.h>
#include "frontend/CemuLibrary.cpp"

int CoversTest()
{
	using ps5::frontend::CemuLibrary;
	using ps5::ui::ArtKind;
	using ps5::ui::Image;
	int failed = 0;
	const auto check = [&](bool ok, const char* what) {
		std::printf("covers: %s   %s\n", ok ? "ok" : "FAILED", what);
		failed += !ok;
	};
	const fs::path folder = ActiveSettings::GetUserDataPath("covers");
	const auto files = [&] {
		std::map<fs::path, fs::file_time_type> found;
		std::error_code ec;
		for (const auto& entry : fs::directory_iterator(folder, ec))
			found[entry.path()] = entry.last_write_time();
		return found;
	};
	fs::remove_all(folder);
	CafeTitleList::JoinRefresh();
	std::vector<TitleId> games;
	for (const TitleId id : CafeTitleList::GetAllTitleIds())
		if ((id >> 32) == 0x00050000)
			games.push_back(id);
	CemuLibrary library; // not started: LoadArt needs the title list only
	const auto read = [&](std::map<TitleId, Image>& covers) {
		const auto start = std::chrono::steady_clock::now();
		for (const TitleId id : games)
			if (Image image; library.LoadArt(id, ArtKind::Icon, image))
				covers[id] = std::move(image);
		return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
	};
	const auto same = [](const std::map<TitleId, Image>& a, const std::map<TitleId, Image>& b) {
		return a.size() == b.size() && std::ranges::equal(a, b, [](const auto& x, const auto& y) { return x.first == y.first && x.second.rgba == y.second.rgba; });
	};
	std::map<TitleId, Image> first, second, third;
	const double cold = read(first);
	const auto kept = files();
	check(!first.empty() && kept.size() == first.size(), "each cover is read from its game and kept");
	const double warm = read(second);
	check(same(first, second), "the second time they are the same");
	check(files() == kept, "and nothing is written again");
	std::printf("covers:      %zu games: %.1f ms from the games, %.1f ms from the covers folder\n", first.size(), cold, warm);
	if (!kept.empty())
	{
		fs::resize_file(kept.begin()->first, 1000);
		if (kept.size() > 1)
			fs::remove(std::next(kept.begin())->first);
		read(third);
		check(same(first, third) && files().size() == kept.size() && fs::file_size(kept.begin()->first) > 1000, "a damaged cover and a removed one are the game's again");
	}
	const ps5::frontend::CoverCache cache(folder);
	const std::vector<uint8_t> picture(100, 1);
	std::vector<uint8_t> got;
	check(cache.Keep(1, 10, picture) && cache.Keep(2, 10, picture) && cache.Keep(1, 11, picture) && !cache.Load(1, 10, got) && cache.Load(1, 11, got) && got == picture && cache.Load(2, 10, got),
		  "another version's cover takes the place of the one before, that game's alone");
	const fs::path game = folder / "game.wua";
	std::ofstream(game) << "one";
	const uint64_t of = ps5::frontend::CoverCache::Of(game, 0, true);
	const bool steady = of == ps5::frontend::CoverCache::Of(game, 0, true) && of != ps5::frontend::CoverCache::Of(game, 16, true);
	std::ofstream(game) << "other";
	check(steady && of != ps5::frontend::CoverCache::Of(game, 0, true), "a game's file that changed, or its version, is another cover");
	const fs::path blocked = folder / "blocked";
	std::ofstream(blocked) << "a file";
	check(!ps5::frontend::CoverCache(blocked).Keep(1, 1, picture), "a folder that cannot be made: not kept, no harm");
	std::printf("covers: %d failed\n", failed);
	std::fflush(stdout);
	_exit(failed ? 1 : 0);
}
