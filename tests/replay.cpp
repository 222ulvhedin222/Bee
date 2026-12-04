// Test: odtwarza prawdziwe logi walk ArcDPS (rozpakowane .zevtc) przez logike pluginu
// i sprawdza po kazdym zdarzeniu, czy liczba stackow zgadza sie z referencja.
//
//   cmake -S tests -B build-tests && cmake --build build-tests
//   ./build-tests/replay 79526 walka1.evtc walka2.evtc ...
//
// Referencja liczy stacki niezaleznie (ID stacka z nalozen/zdjec), a dodatkowo
// przy kazdym "zdjeciu wszystkich" porownuje sie z liczba zgloszona przez gre.

#include <cstdio>
#include <fstream>
#include <iterator>
#include <set>

#include "bee_core.h"

static_assert(sizeof(cbtevent) == 64, "cbtevent musi miec 64 bajty");

namespace {

struct Agent {
	std::string name;
	ag          a{};
};

struct Result {
	int events = 0, checks = 0, mismatches = 0, maxStacks = 0;
	int removeAllChecks = 0, removeAllMismatches = 0;
	int posPlayers = 0, playersWithBees = 0, beesWithoutPos = 0;
	double avgPosInterval = 0;
};

Result Replay(const std::string& path, uint32_t buff, bool bothChannels, const std::string& debugPath) {
	Result r;
	std::ifstream f(path, std::ios::binary);
	std::vector<char> data((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
	if (data.size() < 20 || std::memcmp(data.data(), "EVTC", 4) != 0) {
		std::printf("  %s: to nie jest plik EVTC\n", path.c_str());
		r.mismatches = 1;
		return r;
	}
	size_t off = 16;
	auto rd32 = [&](size_t o) { uint32_t v; std::memcpy(&v, data.data() + o, 4); return v; };

	uint32_t nag = rd32(off); off += 4;
	std::unordered_map<uint64_t, Agent> agents;
	for (uint32_t i = 0; i < nag; ++i, off += 96) {
		uint64_t addr; uint32_t prof, elite;
		std::memcpy(&addr, data.data() + off, 8);
		prof  = rd32(off + 8);
		elite = rd32(off + 12);
		Agent& A = agents[addr];
		A.name = std::string(data.data() + off + 28, strnlen(data.data() + off + 28, 64));
		A.a.id    = (uintptr_t)addr;
		A.a.prof  = prof;
		A.a.elite = elite;
	}
	for (auto& kv : agents) kv.second.a.name = const_cast<char*>(kv.second.name.c_str());

	uint32_t nsk = rd32(off); off += 4;
	std::unordered_map<uint32_t, std::string> skills;
	for (uint32_t i = 0; i < nsk; ++i, off += 68) {
		skills[rd32(off)] = std::string(data.data() + off + 4, strnlen(data.data() + off + 4, 64));
	}

	// Stan pluginu od zera.
	{
		std::lock_guard<std::mutex> lock(g_mtx);
		g_players.clear();
		g_matchedIds.clear();
		g_maxPerBuff.clear();
		g_log.clear();
		g_posEvents = 0;
		g_seenHashes.clear();
		g_seenOrder.clear();
		for (auto& st : g_stats) st = ChannelStats{};
		if (!debugPath.empty()) StartDebug(debugPath);
	}
	std::unordered_map<uint64_t, std::vector<uint64_t>> posTimes;   // gracz -> czasy pozycji
	std::set<uint64_t> hadBees;

	std::unordered_map<uint64_t, std::set<uint32_t>> ref;   // referencja: gracz -> ID stackow
	std::unordered_map<uint64_t, std::pair<uint64_t, int>> lastBurst;  // gracz -> (czas, ile zdjec w tej chwili)
	ag unknown{};

	for (; off + 64 <= data.size(); off += 64) {
		cbtevent ev;
		std::memcpy(&ev, data.data() + off, 64);
		++r.events;

		auto agOf = [&](uint64_t addr) -> ag* {
			auto it = agents.find(addr);
			return it == agents.end() ? &unknown : &it->second.a;
		};
		auto sk = skills.find(ev.skillid);
		EvCombatData d{ &ev, agOf(ev.src_agent), agOf(ev.dst_agent),
		                sk == skills.end() ? nullptr : const_cast<char*>(sk->second.c_str()), (uint64_t)r.events, 1 };

		uint64_t touched = 0;
		if (ev.is_statechange == CBTS_POSITION) posTimes[ev.src_agent].push_back(ev.time);
		if (ev.skillid == buff && ev.is_statechange == CBTS_BUFFAPPLY) hadBees.insert(ev.dst_agent);
		if (ev.skillid == buff) {
			uint32_t sid = (uint32_t)ev.pad61 | ((uint32_t)ev.pad62 << 8) | ((uint32_t)ev.pad63 << 16) | ((uint32_t)ev.pad64 << 24);
			switch (ev.is_statechange) {
			case CBTS_BUFFAPPLY:
				ref[ev.dst_agent].insert(sid); touched = ev.dst_agent; break;
			case CBTS_BUFFREMOVE: {
				ref[ev.src_agent].erase(sid); touched = ev.src_agent;
				auto& b = lastBurst[ev.src_agent];
				if (b.first + 50 >= ev.time && b.second > 0) ++b.second; else b = { ev.time, 1 };
				break;
			}
			case CBTS_BUFFREMOVEALL: {
				// Gra podaje w result, ile stackow zdjela - porownaj z liczba zdjec chwile wczesniej.
				auto& b = lastBurst[ev.src_agent];
				int removed = (b.first + 50 >= ev.time) ? b.second : 0;
				int had = removed + (int)ref[ev.src_agent].size();
				++r.removeAllChecks;
				if (had != ev.result) {
					++r.removeAllMismatches;
					std::printf("  uwaga: gra zglosila %u zdjetych, z logu wynika %d (%s)\n", ev.result, had,
					            agOf(ev.src_agent)->name ? agOf(ev.src_agent)->name : "?");
				}
				ref[ev.src_agent].clear(); touched = ev.src_agent;
				b = { 0, 0 };
				break;
			}
			default: break;
			}
		}

		OnCombatSquad(&d);
		if (bothChannels) OnCombatLocal(&d);   // to samo zdarzenie drugim kanalem - nie moze liczyc sie podwojnie

		if (touched) {
			std::lock_guard<std::mutex> lock(g_mtx);
			int want = (int)ref[touched].size();
			auto it = g_players.find((uintptr_t)touched);
			int got = it == g_players.end() ? 0 : it->second.shown;
			++r.checks;
			r.maxStacks = std::max(r.maxStacks, got);
			if (got != want) {
				if (r.mismatches < 10)
					std::printf("  BLAD: %s plugin=%d gra=%d (zdarzenie %d, typ %u)\n",
					            agOf(touched)->name ? agOf(touched)->name : "?", got, want, r.events, ev.is_statechange);
				++r.mismatches;
			}
		}
	}
	if (!debugPath.empty()) {
		std::lock_guard<std::mutex> lock(g_mtx);
		uint64_t rows = g_debugRows;
		StopDebug();
		uint64_t want = (uint64_t)r.events * (bothChannels ? 2 : 1);
		std::printf("   debug: %llu wierszy (oczekiwano %llu)\n", (unsigned long long)rows, (unsigned long long)want);
		if (rows != want) ++r.mismatches;
		std::string diag = BuildDiagnostics("test");
		if (diag.find("Kanal squad") == std::string::npos) ++r.mismatches;
	}

	// Pozycje: kazdy gracz z pszczolami musi miec pozycje, i to w miare czesto.
	{
		std::lock_guard<std::mutex> lock(g_mtx);
		double sum = 0; int cnt = 0;
		for (auto& kv : g_players) {
			if (!kv.second.hasPos) continue;
			++r.posPlayers;
			auto& t = posTimes[kv.first];
			if (t.size() > 1) { sum += (double)(t.back() - t.front()) / (t.size() - 1); ++cnt; }
		}
		r.avgPosInterval = cnt ? sum / cnt / 1000.0 : 0;
		for (uint64_t a : hadBees) {
			++r.playersWithBees;
			auto it = g_players.find((uintptr_t)a);
			if (it == g_players.end() || !it->second.hasPos) ++r.beesWithoutPos;
		}
	}
	return r;
}

} // namespace

int main(int argc, char** argv) {
	if (argc < 3) {
		std::printf("uzycie: replay <id_buffa> <log.evtc>...\n");
		return 2;
	}
	uint32_t buff = (uint32_t)std::strtoul(argv[1], nullptr, 10);
	int failed = 0;

	// Tryby: po ID buffa, po nazwie (ID = 0), oba kanaly naraz (duplikaty) z zapisem debug.
	for (int mode = 0; mode < 3; ++mode) {
		g_cfg.buffId = mode == 1 ? 0 : (int)buff;
		std::printf("== tryb: %s\n", mode == 0 ? "po ID" : mode == 1 ? "po nazwie" : "oba kanaly + debug");
		for (int i = 2; i < argc; ++i) {
			Result r = Replay(argv[i], buff, mode == 2, mode == 2 ? std::string(argv[i]) + ".debug.csv" : std::string());
			std::printf("%s: zdarzen %d, sprawdzen %d, bledow %d, max stackow %d, 'zdjecie wszystkich' zgodne %d/%d\n",
			            argv[i], r.events, r.checks, r.mismatches, r.maxStacks,
			            r.removeAllChecks - r.removeAllMismatches, r.removeAllChecks);
			std::printf("   pozycje: %d graczy, srednio co %.2fs; gracze z pszczolami bez pozycji: %d/%d\n",
			            r.posPlayers, r.avgPosInterval, r.beesWithoutPos, r.playersWithBees);
			if (r.mismatches || r.checks == 0 || r.beesWithoutPos) ++failed;
		}
	}
	std::printf(failed ? "WYNIK: BLEDY\n" : "WYNIK: OK\n");
	return failed ? 1 : 0;
}
