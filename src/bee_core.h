// Logika liczenia stackow - bez Windows i ImGui, zeby dalo sie ja testowac
// (tests/replay.cpp odtwarza na niej prawdziwe logi walk z ArcDPS).
// Plik dolaczany do jednej jednostki kompilacji (main.cpp albo test).
#pragma once
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <ctime>
#include <deque>
#include <limits>
#include <map>
#include <mutex>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "arcdps_types.h"

namespace {

// ---------------------------------------------------------------------------------------------
// Ustawienia
// ---------------------------------------------------------------------------------------------
struct Settings {
	bool  showWindow     = true;
	bool  showWorld      = true;
	bool  showLabel      = true;
	bool  showLine       = true;
	bool  showOthers     = true;    // lista pozostalych graczy przy Twojej postaci
	bool  drawOthers     = true;    // kregi i liczby nad innymi graczami (gdy ArcDPS podaje pozycje)
	float othersMaxDist  = 80.0f;   // metry
	bool  hideInMenus    = true;
	bool  flipX          = false;
	char  buffName[64]   = "Biting Swarm";   // dopasowanie po fragmencie nazwy (bez rozrozniania wielkosci liter)
	int   buffId         = 79526;   // Biting Swarm; 0 = dopasowanie po nazwie
	int   greenMax       = 7;       // 1..greenMax       -> zielony
	int   orangeMax      = 10;      // greenMax+1..orangeMax -> pomaranczowy, wyzej czerwony
	float radius         = 1.2f;    // metry (jednostki MumbleLink)
	float footOffset     = -0.05f;  // przesuniecie kregu w pionie wzgledem pozycji postaci
	float labelHeight    = 2.6f;    // wysokosc liczby nad stopami
	float labelSize      = 34.0f;
	int   logSize        = 40;
} g_cfg;

// ---------------------------------------------------------------------------------------------
// Stan graczy (wspolny dla watku ArcDPS i watku renderu)
// ---------------------------------------------------------------------------------------------
using Clock = std::chrono::steady_clock;
double Now() { return std::chrono::duration<double>(Clock::now().time_since_epoch()).count(); }
constexpr double INF = std::numeric_limits<double>::infinity();

struct Stack {
	uint32_t buff;     // ID buffa - w grze sa dwa buffy "Biting Swarm" (79513 znacznik, 79526 stacki)
	uint32_t id;       // ID stacka z ArcDPS
	double   expires;
};

// Najwieksza liczba stackow widziana dla danego ID buffa (wymaga g_mtx).
std::map<uint32_t, int> g_maxPerBuff;

// Liczba stackow gracza (wymaga g_mtx). Przy dopasowaniu po nazwie moze pasowac kilka buffow
// ("Biting Swarm" to i znacznik 79513, i stacki 79526) - wtedy liczy sie ten, ktory naprawde
// sie stackuje, a nie suma.
int CountStacks(const std::vector<Stack>& stacks) {
	std::map<uint32_t, int> per;
	for (const Stack& s : stacks) ++per[s.buff];
	for (auto& kv : per) g_maxPerBuff[kv.first] = std::max(g_maxPerBuff[kv.first], kv.second);

	uint32_t stacking = 0;
	int      stackingMax = 1;
	for (auto& kv : g_maxPerBuff) {
		if (kv.second > stackingMax) { stacking = kv.first; stackingMax = kv.second; }
	}
	if (stacking != 0) return per.count(stacking) ? per[stacking] : 0;

	int best = 0;
	for (auto& kv : per) best = std::max(best, kv.second);
	return best;
}

struct Player {
	std::string        name;
	std::string        account;
	bool               self       = false;
	std::vector<Stack> stacks;
	int                shown      = 0;   // ostatnio zgloszona liczba stackow
	double             lastChange = 0;
	bool               hasPos     = false;
	float              pos[3]     = {};  // pozycja z ArcDPS (jednostki gry, cale)
	double             posTime    = 0;
};

// Diagnostyka pozycji (wymaga g_mtx).
uint64_t g_posEvents   = 0;
double   g_lastPosTime = 0;

struct LogEntry {
	char        when[16];
	std::string name;
	int         from;
	int         to;
};

struct SeenBuff {
	std::string name;
	uint32_t    applies = 0;
};

std::mutex                              g_mtx;
std::unordered_map<uintptr_t, Player>   g_players;
std::unordered_set<uint32_t>            g_matchedIds;   // ID buffow dopasowanych po nazwie
std::map<uint32_t, SeenBuff>            g_seenBuffs;    // do wyboru buffa w opcjach
std::deque<LogEntry>                    g_log;
uint32_t                                g_lastMapId = 0;
uint64_t                                g_eventsMatched = 0;

// Test progow
bool   g_testRunning = false;
double g_testStart   = 0;
int    g_testManual  = -1;   // -1 = wylaczony podglad reczny

void Timestamp(char (&buf)[16]) {
	std::time_t t = std::time(nullptr);
	std::tm tmv{};
#ifdef _WIN32
	localtime_s(&tmv, &t);
#else
	localtime_r(&t, &tmv);
#endif
	std::strftime(buf, sizeof(buf), "%H:%M:%S", &tmv);
}

void PushLog(const std::string& name, int from, int to) {
	LogEntry e;
	Timestamp(e.when);
	e.name = name;
	e.from = from;
	e.to   = to;
	g_log.push_front(std::move(e));
	while ((int)g_log.size() > g_cfg.logSize) g_log.pop_back();
}

// Wymaga g_mtx. Usuwa wygasle stacki i loguje zmiane liczby.
void Recount(Player& p, double now) {
	p.stacks.erase(std::remove_if(p.stacks.begin(), p.stacks.end(),
		[now](const Stack& s) { return s.expires <= now; }), p.stacks.end());
	int n = CountStacks(p.stacks);
	if (n != p.shown) {
		PushLog(p.name.empty() ? std::string("?") : p.name, p.shown, n);
		p.shown      = n;
		p.lastChange = now;
	}
}

bool IContains(const char* hay, const char* needle) {
	if (!hay || !needle || !*needle) return false;
	std::string h(hay), n(needle);
	std::transform(h.begin(), h.end(), h.begin(), ::tolower);
	std::transform(n.begin(), n.end(), n.begin(), ::tolower);
	return h.find(n) != std::string::npos;
}

// Wymaga g_mtx.
bool IsTrackedBuff(uint32_t skillId, const char* skillName) {
	if (g_cfg.buffId > 0) return skillId == (uint32_t)g_cfg.buffId;
	if (g_matchedIds.count(skillId)) return true;
	if (IContains(skillName, g_cfg.buffName)) {
		g_matchedIds.insert(skillId);
		return true;
	}
	return false;
}

bool IsPlayer(const ag* a) {
	return a && a->name && a->name[0] && a->elite != 0xFFFFFFFF && a->prof != 0;
}

// Wymaga g_mtx.
Player& Touch(const ag* a) {
	Player& p = g_players[a->id];
	if (a->name && a->name[0]) p.name = a->name;
	if (a->self) p.self = true;
	return p;
}

uint32_t StackIdOf(const cbtevent* ev) {
	return (uint32_t)ev->pad61 | ((uint32_t)ev->pad62 << 8) | ((uint32_t)ev->pad63 << 16) | ((uint32_t)ev->pad64 << 24);
}

// Wymaga g_mtx.
void ApplyStack(const ag* target, const cbtevent* ev, double now) {
	if (!IsPlayer(target)) return;
	Player& p = Touch(target);
	double  expires = (ev->value > 0) ? now + ev->value / 1000.0 : INF;
	uint32_t sid = StackIdOf(ev);
	if (sid != 0) {
		for (Stack& s : p.stacks) {
			if (s.buff == ev->skillid && s.id == sid) { s.expires = expires; Recount(p, now); return; }  // odswiezenie / przedluzenie
		}
	}
	p.stacks.push_back({ ev->skillid, sid, expires });
	Recount(p, now);
}

// Wymaga g_mtx. removeAll = zdjecie wszystkich stackow naraz.
void RemoveStack(const ag* target, const cbtevent* ev, double now, bool removeAll) {
	if (!target) return;
	auto it = g_players.find(target->id);
	if (it == g_players.end()) return;
	Player& p = it->second;
	const uint32_t buff = ev->skillid;
	if (removeAll) {
		p.stacks.erase(std::remove_if(p.stacks.begin(), p.stacks.end(),
			[buff](const Stack& s) { return s.buff == buff; }), p.stacks.end());
	} else {
		uint32_t sid = StackIdOf(ev);
		auto found = p.stacks.end();
		if (sid != 0) {
			found = std::find_if(p.stacks.begin(), p.stacks.end(),
				[sid, buff](const Stack& s) { return s.buff == buff && s.id == sid; });
		}
		if (found == p.stacks.end()) {
			// Brak ID - zdejmij stack tego buffa, ktory i tak najszybciej by wygasl.
			for (auto it = p.stacks.begin(); it != p.stacks.end(); ++it) {
				if (it->buff == buff && (found == p.stacks.end() || it->expires < found->expires)) found = it;
			}
		}
		if (found != p.stacks.end()) p.stacks.erase(found);
	}
	Recount(p, now);
}

void OnCombatSquad(void* args) {
	auto* d = static_cast<EvCombatData*>(args);
	if (!d) return;
	std::lock_guard<std::mutex> lock(g_mtx);
	double now = Now();

	// Powiadomienia o agentach (dolaczenie / opuszczenie squadu).
	if (!d->ev) {
		if (d->src && d->src->elite == 0) {
			if (d->src->prof != 0) {
				Player& p = g_players[d->src->id];
				if (d->src->name) p.name = d->src->name;
				if (d->dst) {
					if (d->dst->name) p.account = d->dst->name;
					p.self = d->dst->self != 0;
				}
			} else {
				g_players.erase(d->src->id);
			}
		}
		return;
	}

	const cbtevent* ev = d->ev;

	// Zapamietaj buffy nakladane na graczy - do wyboru w opcjach.
	auto noteSeen = [&]() {
		if (IsPlayer(d->dst) && g_seenBuffs.size() < 400) {
			SeenBuff& sb = g_seenBuffs[ev->skillid];
			if (sb.name.empty() && d->skillname) sb.name = d->skillname;
			++sb.applies;
		}
	};

	switch (ev->is_statechange) {
	// Nowy format ArcDPS: buffy jako statechange.
	case CBTS_BUFFAPPLY:      // nalozenie: dst dostaje stack, pad61-64 = ID stacka
		noteSeen();
		[[fallthrough]];
	case CBTS_BUFFINITIAL:    // stack istniejacy w chwili startu logu
		if (IsTrackedBuff(ev->skillid, d->skillname)) { ++g_eventsMatched; ApplyStack(d->dst, ev, now); }
		return;
	case CBTS_BUFFREMOVE:     // zdjecie: src traci stack o ID z pad61-64
		if (IsTrackedBuff(ev->skillid, d->skillname)) { ++g_eventsMatched; RemoveStack(d->src, ev, now, ev->is_buffremove == CBTB_ALL); }
		return;
	case CBTS_BUFFREMOVEALL:  // zdjecie wszystkich stackow z src (result = ile ich bylo)
		if (IsTrackedBuff(ev->skillid, d->skillname)) { ++g_eventsMatched; RemoveStack(d->src, ev, now, true); }
		return;
	case CBTS_POSITION:       // pozycja agenta: x,y w dst_agent (2x float), z w value (float)
		if (IsPlayer(d->src)) {
			Player& p = Touch(d->src);
			std::memcpy(p.pos, &ev->dst_agent, 8);
			std::memcpy(p.pos + 2, &ev->value, 4);
			p.hasPos  = true;
			p.posTime = now;
			++g_posEvents;
			g_lastPosTime = now;
		}
		return;
	case CBTS_NONE:
		break;
	default:
		return;
	}
	if (ev->is_activation) return;

	// Stary format ArcDPS: zwykle zdarzenia buffow.
	if (ev->is_buffremove) {
		if (IsTrackedBuff(ev->skillid, d->skillname)) { ++g_eventsMatched; RemoveStack(d->src, ev, now, ev->is_buffremove == CBTB_ALL); }
		return;
	}

	if (ev->buff && ev->value != 0 && ev->buff_dmg == 0) {
		noteSeen();
		if (IsTrackedBuff(ev->skillid, d->skillname)) { ++g_eventsMatched; ApplyStack(d->dst, ev, now); }
	}
}

void ResetMatching() {
	std::lock_guard<std::mutex> lock(g_mtx);
	g_matchedIds.clear();
	g_maxPerBuff.clear();
	for (auto& kv : g_players) kv.second.stacks.clear();
	double now = Now();
	for (auto& kv : g_players) Recount(kv.second, now);
}

} // namespace
