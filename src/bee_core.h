// Logika liczenia stackow - bez Windows i ImGui, zeby dalo sie ja testowac
// (tests/replay.cpp odtwarza na niej prawdziwe logi walk z ArcDPS).
// Plik dolaczany do jednej jednostki kompilacji (main.cpp albo test).
#pragma once
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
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

// Wymaga g_mtx. Na zywo ArcDPS nie zawsze podaje nazwe agenta, wiec nazwa nie jest wymagana.
bool IsPlayer(const ag* a) {
	if (!a || a->id == 0) return false;
	if (g_players.count(a->id)) return true;               // znany ze squadu / wczesniejszych zdarzen
	return a->elite != 0xFFFFFFFF && a->prof != 0;          // gracze maja elite != 0xFFFFFFFF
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
		if (found == p.stacks.end() && sid == 0) {
			// Brak ID - zdejmij stack tego buffa, ktory i tak najszybciej by wygasl.
			// (Gdy ID jest, a stacka nie ma, to duplikat z drugiego kanalu - nic nie zdejmujemy.)
			for (auto it = p.stacks.begin(); it != p.stacks.end(); ++it) {
				if (it->buff == buff && (found == p.stacks.end() || it->expires < found->expires)) found = it;
			}
		}
		if (found != p.stacks.end()) p.stacks.erase(found);
	}
	Recount(p, now);
}

// ---------------------------------------------------------------------------------------------
// Diagnostyka i tryb debug
// ---------------------------------------------------------------------------------------------
enum Channel { CH_SQUAD = 0, CH_LOCAL = 1 };
const char* ChannelName(int ch) { return ch == CH_LOCAL ? "local" : "squad"; }

struct ChannelStats {
	uint64_t total = 0, agentNotes = 0, dups = 0, bees = 0;
	uint64_t statechange[256] = {};
	uint64_t buffremove[4] = {};
	uint64_t legacyApply = 0;
};
ChannelStats g_stats[2];

struct BeeEvent {
	int      channel;
	double   when;
	cbtevent ev;
	std::string src, dst, skill;
	bool     dup;
};
std::deque<BeeEvent> g_beeEvents;   // ostatnie zdarzenia sledzonego buffa (oba kanaly)

// Duplikaty: to samo zdarzenie moze przyjsc kanalem squad i local.
std::unordered_set<uint64_t> g_seenHashes;
std::deque<uint64_t>         g_seenOrder;

uint64_t EventHash(const cbtevent* ev) {
	const unsigned char* b = reinterpret_cast<const unsigned char*>(ev);
	uint64_t h = 1469598103934665603ull;
	for (size_t i = 0; i < sizeof(cbtevent); ++i) { h ^= b[i]; h *= 1099511628211ull; }
	return h;
}

// Wymaga g_mtx. true = to zdarzenie juz bylo (z drugiego kanalu).
bool IsDuplicate(const cbtevent* ev) {
	uint64_t h = EventHash(ev);
	if (g_seenHashes.count(h)) return true;
	g_seenHashes.insert(h);
	g_seenOrder.push_back(h);
	if (g_seenOrder.size() > 8192) { g_seenHashes.erase(g_seenOrder.front()); g_seenOrder.pop_front(); }
	return false;
}

// Tryb debug: kazde zdarzenie z obu kanalow do pliku CSV.
std::FILE*  g_debugFile = nullptr;
std::string g_debugPath;
uint64_t    g_debugRows = 0;
double      g_debugStart = 0;

std::string CsvStr(const char* s) {
	std::string out = "\"";
	if (s) for (const char* c = s; *c; ++c) { if (*c == '"') out += '"'; out += *c; }
	out += '"';
	return out;
}

void CsvAgent(std::string& line, const ag* a) {
	char buf[96];
	if (!a) { line += ",,,,,,"; return; }
	std::snprintf(buf, sizeof(buf), ",%llu,", (unsigned long long)a->id);
	line += buf;
	line += CsvStr(a->name);
	std::snprintf(buf, sizeof(buf), ",%u,%u,%u,%u", a->prof, a->elite, a->self, (unsigned)a->team);
	line += buf;
}

// Wymaga g_mtx.
void DebugWrite(const EvCombatData* d, int channel, double now, bool dup) {
	if (!g_debugFile) return;
	char buf[512];
	std::string line;
	std::snprintf(buf, sizeof(buf), "%s,%.3f,%llu,%llu,%d", ChannelName(channel), now - g_debugStart,
	              (unsigned long long)d->id, (unsigned long long)d->revision, dup ? 1 : 0);
	line += buf;
	if (const cbtevent* e = d->ev) {
		std::snprintf(buf, sizeof(buf),
			",%llu,%llu,%llu,%d,%d" ",%u,%u,%u,%u,%u,%u" ",%u,%u,%u,%u,%u,%u,%u,%u,%u,%u,%u,%u" ",%u,%u,%u,%u",
			(unsigned long long)e->time, (unsigned long long)e->src_agent, (unsigned long long)e->dst_agent,
			e->value, e->buff_dmg, e->overstack_value, e->skillid, e->src_instid, e->dst_instid,
			e->src_master_instid, e->dst_master_instid, e->iff, e->buff, e->result, e->is_activation,
			e->is_buffremove, e->is_ninety, e->is_fifty, e->is_moving, e->is_statechange, e->is_flanking,
			e->is_shields, e->is_offcycle, e->pad61, e->pad62, e->pad63, e->pad64);
		line += buf;
	} else {
		line += ",agent,,,,,,,,,,,,,,,,,,,,,,,,,,";
	}
	CsvAgent(line, d->src);
	CsvAgent(line, d->dst);
	line += ',';
	line += CsvStr(d->skillname);
	line += '\n';
	std::fwrite(line.data(), 1, line.size(), g_debugFile);
	++g_debugRows;
}

// Wymaga g_mtx.
bool StartDebug(const std::string& path) {
	if (g_debugFile) return true;
	g_debugFile = std::fopen(path.c_str(), "w");
	if (!g_debugFile) return false;
	std::setvbuf(g_debugFile, nullptr, _IOFBF, 1 << 20);
	g_debugPath  = path;
	g_debugRows  = 0;
	g_debugStart = Now();
	std::fputs("kanal,czas_s,id,revision,duplikat,time,src_agent,dst_agent,value,buff_dmg,overstack_value,skillid,"
	           "src_instid,dst_instid,src_master_instid,dst_master_instid,iff,buff,result,is_activation,is_buffremove,"
	           "is_ninety,is_fifty,is_moving,is_statechange,is_flanking,is_shields,is_offcycle,pad61,pad62,pad63,pad64,"
	           "src_id,src_name,src_prof,src_elite,src_self,src_team,dst_id,dst_name,dst_prof,dst_elite,dst_self,dst_team,skillname\n",
	           g_debugFile);
	return true;
}

// Wymaga g_mtx.
void StopDebug() {
	if (!g_debugFile) return;
	std::fclose(g_debugFile);
	g_debugFile = nullptr;
}

void OnCombat(EvCombatData* d, int channel);

void OnCombatSquad(void* args) { OnCombat(static_cast<EvCombatData*>(args), CH_SQUAD); }
void OnCombatLocal(void* args) { OnCombat(static_cast<EvCombatData*>(args), CH_LOCAL); }

void OnCombat(EvCombatData* d, int channel) {
	if (!d) return;
	std::lock_guard<std::mutex> lock(g_mtx);
	double now = Now();
	ChannelStats& st = g_stats[channel];
	++st.total;

	bool dup = d->ev && IsDuplicate(d->ev);
	DebugWrite(d, channel, now, dup);
	if (d->ev) {
		if (d->ev->is_statechange) ++st.statechange[d->ev->is_statechange];
		else if (d->ev->is_buffremove) ++st.buffremove[d->ev->is_buffremove & 3];
		else if (d->ev->buff && d->ev->value != 0 && d->ev->buff_dmg == 0) ++st.legacyApply;
		if (IsTrackedBuff(d->ev->skillid, d->skillname)) {
			++st.bees;
			g_beeEvents.push_back({ channel, now, *d->ev,
				d->src && d->src->name ? d->src->name : "", d->dst && d->dst->name ? d->dst->name : "",
				d->skillname ? d->skillname : "", dup });
			if (g_beeEvents.size() > 60) g_beeEvents.pop_front();
		}
	} else {
		++st.agentNotes;
	}
	if (dup) { ++st.dups; return; }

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

// Wymaga g_mtx. Podsumowanie do pliku diagnostyka.txt / schowka.
std::string BuildDiagnostics(const char* version) {
	std::string o;
	char b[512];
	double now = Now();
	auto line = [&](const char* fmt, auto... a) { std::snprintf(b, sizeof(b), fmt, a...); o += b; o += '\n'; };

	line("Pszczoly - diagnostyka, wersja %s", version);
	line("Ustawienia: buffId=%d buffName=\"%s\" progi=%d/%d", g_cfg.buffId, g_cfg.buffName, g_cfg.greenMax, g_cfg.orangeMax);
	line("Debug: %s, wierszy %llu, plik %s", g_debugFile ? "WLACZONY" : "wylaczony", (unsigned long long)g_debugRows,
	     g_debugPath.empty() ? "-" : g_debugPath.c_str());
	std::string ids;
	for (uint32_t id : g_matchedIds) ids += std::to_string(id) + " ";
	line("Dopasowane ID buffa: %s", ids.empty() ? "-" : ids.c_str());
	o += '\n';

	for (int ch = 0; ch < 2; ++ch) {
		const ChannelStats& st = g_stats[ch];
		line("Kanal %s: zdarzen %llu, agentow %llu, duplikatow %llu, sledzony buff %llu, nalozen (stary format) %llu",
		     ChannelName(ch), (unsigned long long)st.total, (unsigned long long)st.agentNotes, (unsigned long long)st.dups,
		     (unsigned long long)st.bees, (unsigned long long)st.legacyApply);
		line("  buffremove: none=%llu all=%llu single=%llu manual=%llu", (unsigned long long)st.buffremove[0],
		     (unsigned long long)st.buffremove[1], (unsigned long long)st.buffremove[2], (unsigned long long)st.buffremove[3]);
		std::string sc;
		for (int i = 1; i < 256; ++i) if (st.statechange[i]) sc += std::to_string(i) + ":" + std::to_string(st.statechange[i]) + " ";
		line("  statechange: %s", sc.empty() ? "-" : sc.c_str());
	}
	o += '\n';

	line("Gracze (%zu):", g_players.size());
	for (auto& kv : g_players) {
		const Player& p = kv.second;
		line("  id=%llu \"%s\" konto=\"%s\" self=%d stacki=%d pozycja=%s", (unsigned long long)kv.first, p.name.c_str(),
		     p.account.c_str(), p.self ? 1 : 0, p.shown, p.hasPos ? "tak" : "nie");
	}
	o += '\n';

	line("Ostatnie zdarzenia sledzonego buffa (%zu):", g_beeEvents.size());
	for (const BeeEvent& e : g_beeEvents) {
		const cbtevent& v = e.ev;
		line("  %.1fs temu %s%s sc=%u rem=%u buff=%u val=%d bdmg=%d skill=%u stack=%u src=\"%s\" dst=\"%s\" skillname=\"%s\"",
		     now - e.when, ChannelName(e.channel), e.dup ? " (dup)" : "", v.is_statechange, v.is_buffremove, v.buff, v.value,
		     v.buff_dmg, v.skillid, (unsigned)(v.pad61 | (v.pad62 << 8) | (v.pad63 << 16) | (v.pad64 << 24)),
		     e.src.c_str(), e.dst.c_str(), e.skill.c_str());
	}
	o += '\n';

	std::vector<std::pair<uint32_t, SeenBuff>> seen(g_seenBuffs.begin(), g_seenBuffs.end());
	std::sort(seen.begin(), seen.end(), [](auto& a, auto& b) { return a.second.applies > b.second.applies; });
	line("Buffy widziane na graczach (%zu):", seen.size());
	for (auto& sb : seen) line("  %u\t%s\tx%u", sb.first, sb.second.name.c_str(), sb.second.applies);
	return o;
}

} // namespace
