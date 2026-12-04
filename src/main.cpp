// BeeTracker - addon Nexus dla Guild Wars 2.
// Pokazuje graczy z pszczolami (stackami wybranego buffa) na podstawie zdarzen ArcDPS,
// a przy wlasnej postaci rysuje w swiecie gry krag pod nogami i liczbe stackow.

#include <windows.h>
#include <cfloat>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <ctime>
#include <algorithm>
#include <chrono>
#include <deque>
#include <limits>
#include <map>
#include <mutex>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "imgui.h"
#include "Nexus.h"
#include "arcdps_types.h"
#include "mumble.h"

namespace {

constexpr const char* ADDON_NAME   = "BeeTracker";
constexpr const char* KB_TOGGLE    = "KB_BEETRACKER_TOGGLE";
constexpr const char* QA_MENU      = "QAS_BEETRACKER";
constexpr const char* WINDOW_TITLE = "Pszczoly - juz nie puchne :)##BeeTracker";  // ID po ## bez zmian - okno zachowuje pozycje

AddonAPI_t*       g_api    = nullptr;
NexusLinkData_t*  g_nexus  = nullptr;
LinkedMem*        g_mumble = nullptr;

// ---------------------------------------------------------------------------------------------
// Ustawienia
// ---------------------------------------------------------------------------------------------
struct Settings {
	bool  showWindow     = true;
	bool  showWorld      = true;
	bool  showLabel      = true;
	bool  showLine       = true;
	bool  showOthers     = true;    // lista pozostalych graczy przy Twojej postaci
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

std::string SettingsPath() {
	const char* dir = g_api->Paths_GetAddonDirectory(ADDON_NAME);
	CreateDirectoryA(dir, nullptr);
	return std::string(dir) + "\\settings.ini";
}

void SaveSettings() {
	FILE* f = std::fopen(SettingsPath().c_str(), "w");
	if (!f) return;
	std::fprintf(f, "showWindow=%d\nshowWorld=%d\nshowLabel=%d\nshowLine=%d\nshowOthers=%d\nhideInMenus=%d\nflipX=%d\n",
		g_cfg.showWindow, g_cfg.showWorld, g_cfg.showLabel, g_cfg.showLine, g_cfg.showOthers, g_cfg.hideInMenus, g_cfg.flipX);
	std::fprintf(f, "buffName=%s\nbuffId=%d\ngreenMax=%d\norangeMax=%d\n",
		g_cfg.buffName, g_cfg.buffId, g_cfg.greenMax, g_cfg.orangeMax);
	std::fprintf(f, "radius=%.3f\nfootOffset=%.3f\nlabelHeight=%.3f\nlabelSize=%.1f\nlogSize=%d\n",
		g_cfg.radius, g_cfg.footOffset, g_cfg.labelHeight, g_cfg.labelSize, g_cfg.logSize);
	std::fclose(f);
}

void LoadSettings() {
	FILE* f = std::fopen(SettingsPath().c_str(), "r");
	if (!f) return;
	char line[256];
	while (std::fgets(line, sizeof(line), f)) {
		char* eq = std::strchr(line, '=');
		if (!eq) continue;
		*eq = 0;
		const char* k = line;
		char* v = eq + 1;
		v[std::strcspn(v, "\r\n")] = 0;
		auto b = [&](const char* key, bool& out) { if (!std::strcmp(k, key)) out = std::atoi(v) != 0; };
		auto i = [&](const char* key, int& out) { if (!std::strcmp(k, key)) out = std::atoi(v); };
		auto fl = [&](const char* key, float& out) { if (!std::strcmp(k, key)) out = (float)std::atof(v); };
		b("showWindow", g_cfg.showWindow); b("showWorld", g_cfg.showWorld); b("showLabel", g_cfg.showLabel);
		b("showLine", g_cfg.showLine); b("showOthers", g_cfg.showOthers); b("hideInMenus", g_cfg.hideInMenus); b("flipX", g_cfg.flipX);
		i("buffId", g_cfg.buffId); i("greenMax", g_cfg.greenMax); i("orangeMax", g_cfg.orangeMax); i("logSize", g_cfg.logSize);
		fl("radius", g_cfg.radius); fl("footOffset", g_cfg.footOffset); fl("labelHeight", g_cfg.labelHeight); fl("labelSize", g_cfg.labelSize);
		if (!std::strcmp(k, "buffName")) { std::strncpy(g_cfg.buffName, v, sizeof(g_cfg.buffName) - 1); g_cfg.buffName[sizeof(g_cfg.buffName) - 1] = 0; }
	}
	std::fclose(f);
	g_cfg.greenMax  = std::max(1, g_cfg.greenMax);
	g_cfg.orangeMax = std::max(g_cfg.greenMax, g_cfg.orangeMax);
	g_cfg.logSize   = std::clamp(g_cfg.logSize, 5, 500);
}

// ---------------------------------------------------------------------------------------------
// Kolory progow
// ---------------------------------------------------------------------------------------------
ImU32 StackColor(int n, int alpha = 255) {
	if (n <= g_cfg.greenMax)  return IM_COL32(60, 220, 70, alpha);    // zielony 1-7
	if (n <= g_cfg.orangeMax) return IM_COL32(255, 150, 20, alpha);   // pomaranczowy 8-10
	return IM_COL32(235, 40, 40, alpha);                              // czerwony 11+
}
ImVec4 StackColorV(int n) { return ImGui::ColorConvertU32ToFloat4(StackColor(n)); }

// ---------------------------------------------------------------------------------------------
// Stan graczy (wspolny dla watku ArcDPS i watku renderu)
// ---------------------------------------------------------------------------------------------
using Clock = std::chrono::steady_clock;
double Now() { return std::chrono::duration<double>(Clock::now().time_since_epoch()).count(); }
constexpr double INF = std::numeric_limits<double>::infinity();

struct Stack {
	uint32_t id;
	double   expires;
};

struct Player {
	std::string        name;
	std::string        account;
	bool               self       = false;
	std::vector<Stack> stacks;
	int                shown      = 0;   // ostatnio zgloszona liczba stackow
	double             lastChange = 0;
};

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
	localtime_s(&tmv, &t);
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
	int n = (int)p.stacks.size();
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
Player* BuffPlayer(uint64_t id, const ag* target) {
	if (!id) return nullptr;
	if (IsPlayer(target) && target->id == id) return &Touch(target);
	auto it = g_players.find(static_cast<uintptr_t>(id));
	return it != g_players.end() ? &it->second : nullptr;
}

double StackExpiry(uint32_t duration, double now) {
	if (!duration || duration >= static_cast<uint32_t>(std::numeric_limits<int32_t>::max())) return INF;
	return now + duration / 1000.0;
}

void ApplyStack(Player& p, uint32_t id, uint32_t duration, double now, bool refreshOnly = false) {
	const double expires = StackExpiry(duration, now);
	auto found = p.stacks.end();
	if (id) {
		found = std::find_if(p.stacks.begin(), p.stacks.end(), [id](const Stack& s) { return s.id == id; });
	}
	if (found != p.stacks.end()) found->expires = expires;
	else if (!refreshOnly) p.stacks.push_back({ id, expires });
	Recount(p, now);
}

void RemoveStack(Player& p, uint32_t id, bool all, double now) {
	if (all) p.stacks.clear();
	else {
		// Usuniecie nieznanego ID nie moze skasowac innego stacka.
		const auto found = id
			? std::find_if(p.stacks.begin(), p.stacks.end(), [id](const Stack& s) { return s.id == id; })
			: std::min_element(p.stacks.begin(), p.stacks.end(),
				[](const Stack& a, const Stack& b) { return a.expires < b.expires; });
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
	auto kind = ev->is_statechange;
	if (kind == CBTS_NONE) {
		if (ev->is_activation) return;
		if (ev->is_buffremove)
			kind = ev->is_buffremove == CBTB_ALL ? CBTS_BUFFREMOVE_ALL : CBTS_BUFFREMOVE_SINGLE;
		else if (ev->buff && ev->value != 0 && ev->buff_dmg == 0)
			kind = CBTS_BUFFAPPLY;
	}

	const bool applied = kind == CBTS_BUFFINITIAL || kind == CBTS_BUFFAPPLY;
	const bool refresh = kind == CBTS_BUFFCHANGE;
	const bool removed = kind == CBTS_BUFFREMOVE_SINGLE || kind == CBTS_BUFFREMOVE_ALL;
	if (!applied && !refresh && !removed) return;

	const bool tracked = IsTrackedBuff(ev->skillid, d->skillname);
	if (!tracked && !applied) return;
	// ArcDPS wskazuje odbiorce w dst podczas nakladania i w src podczas zdejmowania.
	Player* target = removed
		? BuffPlayer(ev->src_agent, d->src)
		: BuffPlayer(ev->dst_agent, d->dst);
	if (applied && target && g_seenBuffs.size() < 400) {
		SeenBuff& sb = g_seenBuffs[ev->skillid];
		if (sb.name.empty() && d->skillname) sb.name = d->skillname;
		++sb.applies;
	}
	if (!tracked || !target) return;
	++g_eventsMatched;
	const auto id = StackIdOf(ev);
	if (removed) RemoveStack(*target, id, kind == CBTS_BUFFREMOVE_ALL, now);
	else if (refresh) {
		if (!id) return;
		if (ev->overstack_value) ApplyStack(*target, id, ev->overstack_value, now, true);
		else RemoveStack(*target, id, false, now);
	} else {
		ApplyStack(*target, id, static_cast<uint32_t>(std::max(0, ev->value)), now);
	}
}

void ResetMatching() {
	std::lock_guard<std::mutex> lock(g_mtx);
	g_matchedIds.clear();
	for (auto& kv : g_players) kv.second.stacks.clear();
	double now = Now();
	for (auto& kv : g_players) Recount(kv.second, now);
}

// ---------------------------------------------------------------------------------------------
// Projekcja swiat -> ekran z MumbleLink
// ---------------------------------------------------------------------------------------------
struct V3 { float x, y, z; };
V3    operator-(V3 a, V3 b) { return { a.x - b.x, a.y - b.y, a.z - b.z }; }
float Dot(V3 a, V3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
V3    Cross(V3 a, V3 b) { return { a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x }; }
V3    Norm(V3 a) { float l = std::sqrt(Dot(a, a)); return l > 1e-6f ? V3{ a.x / l, a.y / l, a.z / l } : a; }

float CameraFov() {
	static wchar_t lastIdentity[256] = {};
	static float   fov = 1.222f;
	if (std::wmemcmp(lastIdentity, g_mumble->identity, 256) != 0) {
		std::wmemcpy(lastIdentity, g_mumble->identity, 256);
		const wchar_t* p = std::wcsstr(g_mumble->identity, L"\"fov\":");
		if (p) {
			float v = (float)std::wcstod(p + 6, nullptr);
			if (v > 0.1f && v < 3.0f) fov = v;
		}
	}
	return fov;
}

struct Camera {
	V3 pos, f, r, u;
	float tanHalf, aspect, w, h;
};

bool MakeCamera(Camera& c) {
	ImGuiIO& io = ImGui::GetIO();
	c.w = io.DisplaySize.x;
	c.h = io.DisplaySize.y;
	if (c.w < 1 || c.h < 1) return false;
	c.pos = { g_mumble->fCameraPosition[0], g_mumble->fCameraPosition[1], g_mumble->fCameraPosition[2] };
	c.f   = Norm({ g_mumble->fCameraFront[0], g_mumble->fCameraFront[1], g_mumble->fCameraFront[2] });
	c.r   = Norm(Cross({ 0, 1, 0 }, c.f));
	if (g_cfg.flipX) c.r = { -c.r.x, -c.r.y, -c.r.z };
	c.u   = Cross(c.f, c.r);
	if (g_cfg.flipX) c.u = { -c.u.x, -c.u.y, -c.u.z };
	c.tanHalf = std::tan(CameraFov() * 0.5f);
	c.aspect  = c.w / c.h;
	return true;
}

bool Project(const Camera& c, V3 p, ImVec2& out) {
	V3 d = p - c.pos;
	float z = Dot(d, c.f);
	if (z < 0.2f) return false;
	float x = Dot(d, c.r) / (z * c.tanHalf * c.aspect);
	float y = Dot(d, c.u) / (z * c.tanHalf);
	out = ImVec2((x + 1.0f) * 0.5f * c.w, (1.0f - y) * 0.5f * c.h);
	return true;
}

int SelfStacks() {
	if (g_testManual >= 0) return g_testManual;
	if (g_testRunning) {
		int n = (int)((Now() - g_testStart) / 0.8);
		if (n > g_cfg.orangeMax + 4) { g_testRunning = false; return 0; }
		return n;
	}
	for (auto& kv : g_players) if (kv.second.self) return kv.second.shown;
	return 0;
}

struct OtherRow { std::string name; int n; };

// Lista pozostalych graczy rysowana w swiecie gry, pod Twoja postacia.
void DrawOthers(ImDrawList* dl, ImVec2 anchor, const std::vector<OtherRow>& others) {
	if (others.empty()) return;
	ImFont* font  = ImGui::GetFont();
	float   size  = std::max(15.0f, g_cfg.labelSize * 0.55f);
	float   numW  = font->CalcTextSizeA(size, FLT_MAX, 0.0f, "88").x;
	float   nameW = 0;
	for (auto& o : others) nameW = std::max(nameW, font->CalcTextSizeA(size, FLT_MAX, 0.0f, o.name.c_str()).x);
	float   gap = 10, padX = 8, padY = 4, lineH = size + 2;
	float   w = padX * 2 + nameW + gap + numW;
	float   h = padY * 2 + lineH * others.size();
	ImVec2  tl = ImVec2(anchor.x - w * 0.5f, anchor.y + 24);
	dl->AddRectFilled(tl, ImVec2(tl.x + w, tl.y + h), IM_COL32(15, 20, 30, 170), 5.0f);
	float y = tl.y + padY;
	for (auto& o : others) {
		dl->AddText(font, size, ImVec2(tl.x + padX, y), IM_COL32(235, 235, 235, 255), o.name.c_str());
		char t[16];
		std::snprintf(t, sizeof(t), "%d", o.n);
		float tw = font->CalcTextSizeA(size, FLT_MAX, 0.0f, t).x;
		ImVec2 tp = ImVec2(tl.x + w - padX - tw, y);
		dl->AddText(font, size, ImVec2(tp.x + 1, tp.y + 1), IM_COL32(0, 0, 0, 200), t);
		dl->AddText(font, size, tp, StackColor(o.n), t);
		y += lineH;
	}
}

void DrawWorld(int n, const std::vector<OtherRow>& others) {
	if ((n <= 0 && others.empty()) || !g_mumble) return;
	Camera cam;
	if (!MakeCamera(cam)) return;

	ImDrawList* dl = ImGui::GetBackgroundDrawList();
	V3 feet = { g_mumble->fAvatarPosition[0], g_mumble->fAvatarPosition[1] + g_cfg.footOffset, g_mumble->fAvatarPosition[2] };

	ImVec2 feetScreen;
	if (Project(cam, feet, feetScreen)) DrawOthers(dl, feetScreen, others);
	if (n <= 0) return;

	constexpr int SEG = 48;
	ImVec2 pts[SEG];
	bool ok = true;
	for (int i = 0; i < SEG && ok; ++i) {
		float a = (float)i / SEG * 6.2831853f;
		V3 p = { feet.x + std::cos(a) * g_cfg.radius, feet.y, feet.z + std::sin(a) * g_cfg.radius };
		ok = Project(cam, p, pts[i]);
	}
	if (ok) {
		dl->AddConvexPolyFilled(pts, SEG, StackColor(n, 70));
		dl->AddPolyline(pts, SEG, StackColor(n, 230), true, 3.0f);
	}

	if (!g_cfg.showLabel) return;
	ImVec2 base, top;
	V3 head = { feet.x, feet.y + g_cfg.labelHeight, feet.z };
	if (!Project(cam, head, top)) return;
	if (g_cfg.showLine && Project(cam, feet, base)) {
		dl->AddLine(base, top, StackColor(n, 220), 2.5f);
	}

	ImFont* font = (g_nexus && g_nexus->FontBig) ? (ImFont*)g_nexus->FontBig : ImGui::GetFont();
	char txt[16];
	std::snprintf(txt, sizeof(txt), "%d", n);
	float size = g_cfg.labelSize;
	ImVec2 ts = font->CalcTextSizeA(size, FLT_MAX, 0.0f, txt);
	ImVec2 tp = ImVec2(top.x - ts.x * 0.5f, top.y - ts.y);
	ImVec2 pad = ImVec2(6, 2);
	dl->AddRectFilled(ImVec2(tp.x - pad.x, tp.y - pad.y), ImVec2(tp.x + ts.x + pad.x, tp.y + ts.y + pad.y), IM_COL32(20, 25, 35, 170), 4.0f);
	dl->AddText(font, size, ImVec2(tp.x + 2, tp.y + 2), IM_COL32(0, 0, 0, 200), txt);
	dl->AddText(font, size, tp, StackColor(n), txt);
}

// ---------------------------------------------------------------------------------------------
// Okno
// ---------------------------------------------------------------------------------------------
void DrawThresholdTest() {
	if (g_testRunning) {
		if (ImGui::Button("Zatrzymaj test")) g_testRunning = false;
		ImGui::SameLine();
		ImGui::Text("Krag pokazuje: %d", SelfStacks());
	} else if (ImGui::Button("Uruchom test progow")) {
		g_testRunning = true;
		g_testStart   = Now();
		g_testManual  = -1;
	}
	ImGui::SameLine();
	bool manual = g_testManual >= 0;
	if (ImGui::Checkbox("Podglad reczny", &manual)) g_testManual = manual ? 1 : -1;
	if (g_testManual >= 0) {
		ImGui::SetNextItemWidth(200);
		ImGui::SliderInt("##manual", &g_testManual, 0, 20, "%d stackow");
	}
	for (int n = 0; n <= g_cfg.orangeMax + 3; ++n) {
		if (n) ImGui::SameLine();
		if (n == 0) ImGui::TextDisabled("0");
		else        ImGui::TextColored(StackColorV(n), "%d", n);
	}
	ImGui::TextDisabled("0 = ukryty | 1-%d zielony | %d-%d pomaranczowy | %d+ czerwony",
		g_cfg.greenMax, g_cfg.greenMax + 1, g_cfg.orangeMax, g_cfg.orangeMax + 1);
}

// Zabawne teksty - zmieniaja sie co 20 sekund.
const char* Quip(int selfN, bool anyone) {
	static const char* calm[]   = { "Cisza przed rojem.", "Ul pusty, mozna oddychac.", "Zadnych pszczol. Na razie..." };
	static const char* others[] = { "Ktos tu brzeczy. Na szczescie nie Ty.", "Pszczoly wybraly kogos innego." };
	static const char* warm[]   = { "Bzzz... robi sie goraco.", "Lekko spuchniety, ale dzielny." };
	static const char* hot[]    = { "UCIEKAJ DO WODY!", "Juz puchniesz!" };
	int tick = (int)(Now() / 20.0);
	auto pick = [tick](const char* const* arr, int n) { return arr[tick % n]; };
	if (selfN > g_cfg.orangeMax) return pick(hot, 2);
	if (selfN > g_cfg.greenMax)  return pick(warm, 2);
	if (anyone && selfN == 0)    return pick(others, 2);
	if (!anyone)                 return pick(calm, 3);
	return nullptr;
}

void DrawWindow() {
	if (!g_cfg.showWindow) return;
	ImGui::SetNextWindowSize(ImVec2(320, 360), ImGuiCond_FirstUseEver);
	if (!ImGui::Begin(WINDOW_TITLE, &g_cfg.showWindow, ImGuiWindowFlags_NoCollapse)) {
		ImGui::End();
		return;
	}

	double now = Now();
	struct Row { std::string name; int n; bool self; double age; };
	std::vector<Row> rows;
	std::vector<LogEntry> log;
	{
		std::lock_guard<std::mutex> lock(g_mtx);
		for (auto& kv : g_players) {
			Recount(kv.second, now);
			if (kv.second.shown > 0)  // przy 0 gracz znika z listy
				rows.push_back({ kv.second.name, kv.second.shown, kv.second.self, now - kv.second.lastChange });
		}
		log.assign(g_log.begin(), g_log.end());
	}
	std::sort(rows.begin(), rows.end(), [](const Row& a, const Row& b) { return a.n != b.n ? a.n > b.n : a.name < b.name; });

	int selfN = 0;
	for (const Row& r : rows) if (r.self) selfN = r.n;
	if (g_testManual >= 0 || g_testRunning) selfN = SelfStacks();
	if (const char* q = Quip(selfN, !rows.empty())) {
		if (selfN > g_cfg.greenMax) ImGui::TextColored(StackColorV(selfN), "%s", q);
		else                        ImGui::TextDisabled("%s", q);
	}

	if (rows.empty()) {
	} else if (ImGui::BeginTable("players", 3, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp)) {
		ImGui::TableSetupColumn("Gracz", ImGuiTableColumnFlags_WidthStretch);
		ImGui::TableSetupColumn("Stacki", ImGuiTableColumnFlags_WidthFixed, 50);
		ImGui::TableSetupColumn("Zmiana", ImGuiTableColumnFlags_WidthFixed, 60);
		ImGui::TableHeadersRow();
		for (const Row& r : rows) {
			ImGui::TableNextRow();
			ImGui::TableNextColumn();
			if (r.self) ImGui::TextColored(ImVec4(1, 0.9f, 0.4f, 1), "%s (Ty)", r.name.c_str());
			else        ImGui::TextUnformatted(r.name.c_str());
			ImGui::TableNextColumn();
			ImGui::TextColored(StackColorV(r.n), "%d", r.n);
			ImGui::TableNextColumn();
			ImGui::TextDisabled("%.0fs temu", r.age);
		}
		ImGui::EndTable();
	}

	if (ImGui::CollapsingHeader("Ostatnie zmiany")) {
		ImGui::BeginChild("log", ImVec2(0, 140), true);
		for (const LogEntry& e : log) {
			ImGui::TextDisabled("%s", e.when);
			ImGui::SameLine();
			ImGui::TextUnformatted(e.name.c_str());
			ImGui::SameLine();
			if (e.from) ImGui::TextColored(StackColorV(e.from), "%d", e.from); else ImGui::TextDisabled("0");
			ImGui::SameLine(0, 4); ImGui::TextUnformatted("->"); ImGui::SameLine(0, 4);
			if (e.to) ImGui::TextColored(StackColorV(e.to), "%d", e.to); else ImGui::TextDisabled("0");
		}
		ImGui::EndChild();
		if (ImGui::SmallButton("Wyczysc log")) { std::lock_guard<std::mutex> lock(g_mtx); g_log.clear(); }
	}

	if (ImGui::CollapsingHeader("Test progow")) DrawThresholdTest();

	ImGui::End();
}

void OnRender() {
	if (!g_nexus || !g_mumble) return;

	// Zmiana mapy / instancji -> czyscimy stan.
	uint32_t mapId = g_mumble->gw2.mapId;
	if (mapId != g_lastMapId) {
		g_lastMapId = mapId;
		std::lock_guard<std::mutex> lock(g_mtx);
		for (auto& kv : g_players) kv.second.stacks.clear();
	}

	bool inGame = g_nexus->IsGameplay && !(g_mumble->gw2.uiState & UI_MAP_OPEN);

	if (g_cfg.showWorld && (inGame || !g_cfg.hideInMenus)) {
		int n;
		std::vector<OtherRow> others;
		{
			std::lock_guard<std::mutex> lock(g_mtx);
			double now = Now();
			for (auto& kv : g_players) {
				Recount(kv.second, now);
				if (g_cfg.showOthers && !kv.second.self && kv.second.shown > 0)
					others.push_back({ kv.second.name, kv.second.shown });
			}
			n = SelfStacks();
		}
		if (g_cfg.showOthers && (g_testRunning || g_testManual >= 0) && n > 0) {
			others = { { "Gracz testowy A", n + 3 }, { "Gracz testowy B", std::max(1, n - 4) } };
		}
		std::sort(others.begin(), others.end(), [](const OtherRow& a, const OtherRow& b) { return a.n != b.n ? a.n > b.n : a.name < b.name; });
		DrawWorld(n, others);
	}

	if (inGame || !g_cfg.hideInMenus) DrawWindow();
}

void OnOptions() {
	bool changed = false;
	ImGui::TextDisabled("BeeTracker");
	changed |= ImGui::Checkbox("Okno z lista graczy", &g_cfg.showWindow);
	changed |= ImGui::Checkbox("Krag pod nogami (moja postac)", &g_cfg.showWorld);
	changed |= ImGui::Checkbox("Liczba nad postacia", &g_cfg.showLabel);
	changed |= ImGui::Checkbox("Linia od stop do liczby", &g_cfg.showLine);
	changed |= ImGui::Checkbox("Stacki innych graczy pod moja postacia", &g_cfg.showOthers);
	changed |= ImGui::Checkbox("Ukryj poza rozgrywka / na mapie", &g_cfg.hideInMenus);
	changed |= ImGui::Checkbox("Odwroc os X (gdy krag ucieka w bok)", &g_cfg.flipX);

	ImGui::Separator();
	ImGui::TextUnformatted("Sledzony buff");
	ImGui::SetNextItemWidth(200);
	if (ImGui::InputText("Fragment nazwy", g_cfg.buffName, sizeof(g_cfg.buffName))) { changed = true; ResetMatching(); }
	ImGui::SetNextItemWidth(200);
	if (ImGui::InputInt("ID buffa (0 = po nazwie)", &g_cfg.buffId)) { g_cfg.buffId = std::max(0, g_cfg.buffId); changed = true; ResetMatching(); }

	if (ImGui::TreeNode("Buffy widziane na graczach (kliknij, aby wybrac)")) {
		std::vector<std::pair<uint32_t, SeenBuff>> seen;
		std::string matched;
		{
			std::lock_guard<std::mutex> lock(g_mtx);
			seen.assign(g_seenBuffs.begin(), g_seenBuffs.end());
			for (uint32_t id : g_matchedIds) matched += std::to_string(id) + " ";
		}
		ImGui::TextDisabled("Dopasowane ID: %s", matched.empty() ? "-" : matched.c_str());
		std::sort(seen.begin(), seen.end(), [](auto& a, auto& b) { return a.second.applies > b.second.applies; });
		ImGui::BeginChild("seen", ImVec2(0, 160), true);
		for (auto& s : seen) {
			char label[160];
			std::snprintf(label, sizeof(label), "%u  %s  (x%u)", s.first, s.second.name.c_str(), s.second.applies);
			if (ImGui::Selectable(label, g_cfg.buffId == (int)s.first)) {
				g_cfg.buffId = (int)s.first;
				std::strncpy(g_cfg.buffName, s.second.name.c_str(), sizeof(g_cfg.buffName) - 1);
				changed = true;
				ResetMatching();
			}
		}
		ImGui::EndChild();
		ImGui::TreePop();
	}

	ImGui::Separator();
	ImGui::TextUnformatted("Progi kolorow");
	ImGui::SetNextItemWidth(200);
	changed |= ImGui::SliderInt("Zielony do", &g_cfg.greenMax, 1, 30);
	ImGui::SetNextItemWidth(200);
	changed |= ImGui::SliderInt("Pomaranczowy do", &g_cfg.orangeMax, 1, 40);
	if (g_cfg.orangeMax < g_cfg.greenMax) g_cfg.orangeMax = g_cfg.greenMax;
	if (ImGui::Button("Przywroc 7 / 10")) { g_cfg.greenMax = 7; g_cfg.orangeMax = 10; changed = true; }

	ImGui::Separator();
	ImGui::TextUnformatted("Rysowanie w swiecie");
	ImGui::SetNextItemWidth(200);
	changed |= ImGui::SliderFloat("Promien kregu [m]", &g_cfg.radius, 0.3f, 5.0f, "%.2f");
	ImGui::SetNextItemWidth(200);
	changed |= ImGui::SliderFloat("Przesuniecie kregu w pionie", &g_cfg.footOffset, -2.0f, 2.0f, "%.2f");
	ImGui::SetNextItemWidth(200);
	changed |= ImGui::SliderFloat("Wysokosc liczby", &g_cfg.labelHeight, 0.5f, 5.0f, "%.2f");
	ImGui::SetNextItemWidth(200);
	changed |= ImGui::SliderFloat("Rozmiar liczby", &g_cfg.labelSize, 14.0f, 80.0f, "%.0f");
	ImGui::SetNextItemWidth(200);
	changed |= ImGui::SliderInt("Dlugosc logu", &g_cfg.logSize, 5, 200);

	ImGui::Separator();
	DrawThresholdTest();

	if (changed) SaveSettings();
}

void OnToggle(const char* id, bool isRelease) {
	if (isRelease || std::strcmp(id, KB_TOGGLE) != 0) return;
	g_cfg.showWindow = !g_cfg.showWindow;
	SaveSettings();
}

void OnQuickAccessMenu() {
	if (ImGui::Checkbox("Pszczoly - okno", &g_cfg.showWindow)) SaveSettings();
	if (ImGui::Checkbox("Pszczoly - krag", &g_cfg.showWorld)) SaveSettings();
}

void AddonLoad(AddonAPI_t* api) {
	g_api = api;
	ImGui::SetCurrentContext(static_cast<ImGuiContext*>(api->ImguiContext));
	ImGui::SetAllocatorFunctions(reinterpret_cast<void* (*)(size_t, void*)>(api->ImguiMalloc),
	                             reinterpret_cast<void (*)(void*, void*)>(api->ImguiFree));

	g_nexus  = static_cast<NexusLinkData_t*>(api->DataLink_Get(DL_NEXUS_LINK));
	g_mumble = static_cast<LinkedMem*>(api->DataLink_Get(DL_MUMBLE_LINK));

	LoadSettings();

	api->Events_Subscribe(EV_ARCDPS_COMBATEVENT_SQUAD_RAW, OnCombatSquad);
	api->GUI_Register(RT_Render, OnRender);
	api->GUI_Register(RT_OptionsRender, OnOptions);
	api->InputBinds_RegisterWithString(KB_TOGGLE, OnToggle, "ALT+SHIFT+B");
	api->QuickAccess_AddContextMenu(QA_MENU, nullptr, OnQuickAccessMenu);
	api->GUI_RegisterCloseOnEscape(WINDOW_TITLE, &g_cfg.showWindow);

	api->Log(LOGL_INFO, ADDON_NAME, "Zaladowano.");
}

void AddonUnload() {
	if (!g_api) return;
	g_api->GUI_DeregisterCloseOnEscape(WINDOW_TITLE);
	g_api->QuickAccess_RemoveContextMenu(QA_MENU);
	g_api->InputBinds_Deregister(KB_TOGGLE);
	g_api->GUI_Deregister(OnOptions);
	g_api->GUI_Deregister(OnRender);
	g_api->Events_Unsubscribe(EV_ARCDPS_COMBATEVENT_SQUAD_RAW, OnCombatSquad);
	SaveSettings();
	g_api    = nullptr;
	g_nexus  = nullptr;
	g_mumble = nullptr;
}

AddonDefinition_t g_def{};

} // namespace

extern "C" __declspec(dllexport) AddonDefinition_t* GetAddonDef() {
	g_def.Signature   = 0xBEE5BEE5;
	g_def.APIVersion  = NEXUS_API_VERSION;
	g_def.Name        = "Pszczoly - tylko dla wtajemniczonych";
	g_def.Version     = { 1, 2, 2, 0 };  // musi odpowiadac tagowi release na GitHubie
	g_def.Author      = "222ulvhedin222";
	g_def.Description = "Licznik pszczol: lista graczy ze stackami oraz krag i liczba przy Twojej postaci.";
	g_def.Load        = AddonLoad;
	g_def.Unload      = AddonUnload;
	g_def.Flags       = AF_None;
	g_def.Provider    = UP_GitHub;
	g_def.UpdateLink  = "https://github.com/222ulvhedin222/Bee";
	return &g_def;
}

BOOL APIENTRY DllMain(HMODULE, DWORD, LPVOID) { return TRUE; }
