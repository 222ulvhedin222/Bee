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
#include "bee_core.h"

namespace {

constexpr const char* ADDON_NAME   = "BeeTracker";
constexpr const char* KB_TOGGLE    = "KB_BEETRACKER_TOGGLE";
constexpr const char* QA_MENU      = "QAS_BEETRACKER";
constexpr const char* VERSION_STR  = "1.0.3";
constexpr const char* WINDOW_TITLE = "Pszczoly - juz nie puchne :)##BeeTracker";  // ID po ## bez zmian - okno zachowuje pozycje

AddonAPI_t*       g_api    = nullptr;
NexusLinkData_t*  g_nexus  = nullptr;
LinkedMem*        g_mumble = nullptr;


std::string SettingsPath() {
	const char* dir = g_api->Paths_GetAddonDirectory(ADDON_NAME);
	CreateDirectoryA(dir, nullptr);
	return std::string(dir) + "\\settings.ini";
}

void SaveSettings() {
	FILE* f = std::fopen(SettingsPath().c_str(), "w");
	if (!f) return;
	std::fprintf(f, "showWindow=%d\nshowWorld=%d\nshowLabel=%d\nshowLine=%d\nshowOthers=%d\ndrawOthers=%d\nothersMaxDist=%.1f\nhideInMenus=%d\nflipX=%d\n",
		g_cfg.showWindow, g_cfg.showWorld, g_cfg.showLabel, g_cfg.showLine, g_cfg.showOthers, g_cfg.drawOthers, g_cfg.othersMaxDist, g_cfg.hideInMenus, g_cfg.flipX);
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
		b("showLine", g_cfg.showLine); b("showOthers", g_cfg.showOthers); b("drawOthers", g_cfg.drawOthers); fl("othersMaxDist", g_cfg.othersMaxDist); b("hideInMenus", g_cfg.hideInMenus); b("flipX", g_cfg.flipX);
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

// ---------------------------------------------------------------------------------------------
// Pozycje innych graczy: ArcDPS (cale, osie gry) -> MumbleLink (metry, os Y w gore).
// Uklad osi wykrywany automatycznie: z 16 mozliwosci wybierana ta, przy ktorej Twoja pozycja
// z ArcDPS pokrywa sie z pozycja z MumbleLink.
// ---------------------------------------------------------------------------------------------
constexpr float INCH_PER_M = 39.3701f;
constexpr int   MAP_COUNT  = 16;

V3 ArcToMumble(const float* p, int m) {
	int   ax = (m & 1) ? 1 : 0;           // os gry -> mumble X
	int   az = (m & 1) ? 0 : 1;           // os gry -> mumble Z
	float sx = (m & 2) ? -1.0f : 1.0f;
	float sz = (m & 4) ? -1.0f : 1.0f;
	float sy = (m & 8) ? 1.0f : -1.0f;    // w grze Z rosnie w dol
	return { sx * p[ax] / INCH_PER_M, sy * p[2] / INCH_PER_M, sz * p[az] / INCH_PER_M };
}

struct Calibration {
	float  err[MAP_COUNT] = {};
	bool   init     = false;
	int    best     = 0;
	V3     offset   = { 0, 0, 0 };
	float  mismatch = -1;   // metry; -1 = brak danych
	double lastSelfPos = 0;
} g_calib;

float Len(V3 a) { return std::sqrt(Dot(a, a)); }

// Wymaga g_mtx.
void UpdateCalibration(const Player& self) {
	if (!self.hasPos || self.posTime == g_calib.lastSelfPos || !g_mumble) return;
	g_calib.lastSelfPos = self.posTime;
	V3 mum = { g_mumble->fAvatarPosition[0], g_mumble->fAvatarPosition[1], g_mumble->fAvatarPosition[2] };
	for (int m = 0; m < MAP_COUNT; ++m) {
		float e = Len(mum - ArcToMumble(self.pos, m));
		g_calib.err[m] = g_calib.init ? g_calib.err[m] * 0.8f + e * 0.2f : e;
	}
	g_calib.init = true;
	int best = 0;
	for (int m = 1; m < MAP_COUNT; ++m) if (g_calib.err[m] < g_calib.err[best]) best = m;
	g_calib.best = best;
	V3 off = mum - ArcToMumble(self.pos, best);
	g_calib.offset = { g_calib.offset.x * 0.8f + off.x * 0.2f, g_calib.offset.y * 0.8f + off.y * 0.2f, g_calib.offset.z * 0.8f + off.z * 0.2f };
	g_calib.mismatch = Len(g_calib.offset);
}

V3 OtherFeet(const Player& p) {
	V3 f = ArcToMumble(p.pos, g_calib.best);
	if (g_calib.mismatch >= 0 && g_calib.mismatch < 5.0f) f = { f.x + g_calib.offset.x, f.y + g_calib.offset.y, f.z + g_calib.offset.z };
	return f;
}

struct WorldMark { uintptr_t id; V3 feet; int n; };
std::unordered_map<uintptr_t, V3> g_smooth;   // wygladzanie ruchu (pozycje z ArcDPS przychodza co ~0,3 s)

void DrawMarker(const Camera& cam, ImDrawList* dl, V3 feet, int n) {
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

void DrawWorld(int n, const std::vector<OtherRow>& others, const std::vector<WorldMark>& marks) {
	if ((n <= 0 && others.empty() && marks.empty()) || !g_mumble) return;
	Camera cam;
	if (!MakeCamera(cam)) return;

	ImDrawList* dl = ImGui::GetBackgroundDrawList();
	V3 feet = { g_mumble->fAvatarPosition[0], g_mumble->fAvatarPosition[1] + g_cfg.footOffset, g_mumble->fAvatarPosition[2] };

	// Inni gracze: od najdalszego, zeby blizsze kregi byly na wierzchu.
	std::vector<WorldMark> sorted = marks;
	std::sort(sorted.begin(), sorted.end(), [&](const WorldMark& a, const WorldMark& b) {
		return Len(a.feet - cam.pos) > Len(b.feet - cam.pos);
	});
	for (const WorldMark& m : sorted) {
		DrawMarker(cam, dl, { m.feet.x, m.feet.y + g_cfg.footOffset, m.feet.z }, m.n);
	}

	ImVec2 feetScreen;
	if (Project(cam, feet, feetScreen)) DrawOthers(dl, feetScreen, others);
	if (n > 0) DrawMarker(cam, dl, feet, n);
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

std::string g_exportMsg;

void ExportDiagnostics() {
	std::string text;
	{
		std::lock_guard<std::mutex> lock(g_mtx);
		if (g_debugFile) std::fflush(g_debugFile);
		text = BuildDiagnostics(VERSION_STR);
	}
	std::string dir = g_api->Paths_GetAddonDirectory(ADDON_NAME);
	CreateDirectoryA(dir.c_str(), nullptr);
	std::string path = dir + "\\diagnostyka.txt";
	if (FILE* f = std::fopen(path.c_str(), "w")) {
		std::fwrite(text.data(), 1, text.size(), f);
		std::fclose(f);
		ImGui::SetClipboardText(text.c_str());
		g_exportMsg = "Zapisano " + path + " i skopiowano do schowka.";
	} else {
		g_exportMsg = "Nie mozna zapisac " + path;
	}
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

	// Diagnostyka: czy ArcDPS podaje pozycje graczy na zywo.
	{
		int fresh = 0;
		double last;
		uint64_t total;
		{
			std::lock_guard<std::mutex> lock(g_mtx);
			for (auto& kv : g_players) if (kv.second.hasPos && now - kv.second.posTime < 60.0) ++fresh;
			last  = g_lastPosTime;
			total = g_posEvents;
		}
		if (total == 0) {
			ImGui::TextDisabled("Pozycje z ArcDPS: brak (kregi tylko pod Toba)");
		} else {
			ImGui::TextDisabled("Pozycje z ArcDPS: %d graczy, ostatnia %.1fs temu", fresh, now - last);
			if (g_calib.mismatch >= 0) {
				ImGui::SameLine();
				if (g_calib.mismatch < 5.0f) ImGui::TextDisabled("| kalibracja %.1fm", g_calib.mismatch);
				else                         ImGui::TextColored(ImVec4(1, 0.6f, 0.2f, 1), "| kalibracja %.0fm - zle!", g_calib.mismatch);
			}
		}
	}

	// Zdarzenia z ArcDPS, tryb debug i eksport.
	{
		uint64_t sq, lo, bees, rowsDbg;
		bool dbg;
		std::string dbgPath;
		{
			std::lock_guard<std::mutex> lock(g_mtx);
			sq = g_stats[CH_SQUAD].total; lo = g_stats[CH_LOCAL].total;
			bees = g_stats[CH_SQUAD].bees + g_stats[CH_LOCAL].bees;
			dbg = g_debugFile != nullptr; rowsDbg = g_debugRows; dbgPath = g_debugPath;
		}
		ImGui::TextDisabled("Zdarzenia ArcDPS: squad %llu | local %llu | pszczoly %llu",
		                    (unsigned long long)sq, (unsigned long long)lo, (unsigned long long)bees);
		if (ImGui::Checkbox("Tryb debug (zapis wszystkich zdarzen)", &dbg)) {
			std::lock_guard<std::mutex> lock(g_mtx);
			if (dbg) {
				char name[64];
				std::time_t t = std::time(nullptr);
				std::tm tmv{};
				localtime_s(&tmv, &t);
				std::strftime(name, sizeof(name), "\\debug-%Y%m%d-%H%M%S.csv", &tmv);
				std::string dir = g_api->Paths_GetAddonDirectory(ADDON_NAME);
				CreateDirectoryA(dir.c_str(), nullptr);
				if (!StartDebug(dir + name)) g_exportMsg = "Nie mozna utworzyc pliku debug.";
			} else {
				StopDebug();
			}
		}
		if (dbg) ImGui::TextColored(ImVec4(1, 0.6f, 0.2f, 1), "DEBUG: %llu wierszy", (unsigned long long)rowsDbg);
		else if (!dbgPath.empty()) ImGui::TextDisabled("Ostatni debug: %s", dbgPath.c_str());
		if (ImGui::Button("Eksportuj diagnostyke")) ExportDiagnostics();
		if (!g_exportMsg.empty()) ImGui::TextDisabled("%s", g_exportMsg.c_str());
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
		for (auto& kv : g_players) { kv.second.stacks.clear(); kv.second.hasPos = false; }
		g_smooth.clear();
		g_calib = Calibration{};
	}

	bool inGame = g_nexus->IsGameplay && !(g_mumble->gw2.uiState & UI_MAP_OPEN);

	if (g_cfg.showWorld && (inGame || !g_cfg.hideInMenus)) {
		int n;
		std::vector<OtherRow>  others;
		std::vector<WorldMark> marks;
		double now = Now();
		V3 avatar = { g_mumble->fAvatarPosition[0], g_mumble->fAvatarPosition[1], g_mumble->fAvatarPosition[2] };
		{
			std::lock_guard<std::mutex> lock(g_mtx);
			for (auto& kv : g_players) {
				Recount(kv.second, now);
				if (kv.second.self) UpdateCalibration(kv.second);
			}
			for (auto& kv : g_players) {
				const Player& p = kv.second;
				if (p.self || p.shown <= 0) continue;
				// Krag nad graczem, gdy znamy jego pozycje z ArcDPS (stojacy gracze nie wysylaja jej nawet przez ~20 s).
				bool fresh = g_cfg.drawOthers && p.hasPos && now - p.posTime < 60.0 && g_calib.init;
				if (fresh) {
					V3 target = OtherFeet(p);
					if (Len(target - avatar) <= g_cfg.othersMaxDist) {
						auto it = g_smooth.find(kv.first);
						if (it == g_smooth.end() || Len(it->second - target) > 10.0f) it = g_smooth.insert_or_assign(kv.first, target).first;
						V3& sm = it->second;
						sm = { sm.x + (target.x - sm.x) * 0.25f, sm.y + (target.y - sm.y) * 0.25f, sm.z + (target.z - sm.z) * 0.25f };
						marks.push_back({ kv.first, sm, p.shown });
						continue;
					}
				}
				if (g_cfg.showOthers) others.push_back({ p.name, p.shown });
			}
			n = SelfStacks();
		}
		if ((g_testRunning || g_testManual >= 0) && n > 0) {
			// Podglad: dwaj gracze testowi obok Ciebie.
			if (g_cfg.drawOthers) {
				marks = { { 1, { avatar.x + 3.0f, avatar.y, avatar.z }, n + 3 }, { 2, { avatar.x - 3.0f, avatar.y, avatar.z + 2.0f }, std::max(1, n - 4) } };
				others.clear();
			} else if (g_cfg.showOthers) {
				others = { { "Gracz testowy A", n + 3 }, { "Gracz testowy B", std::max(1, n - 4) } };
			}
		}
		std::sort(others.begin(), others.end(), [](const OtherRow& a, const OtherRow& b) { return a.n != b.n ? a.n > b.n : a.name < b.name; });
		DrawWorld(n, others, marks);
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
	changed |= ImGui::Checkbox("Kregi i liczby nad innymi graczami", &g_cfg.drawOthers);
	ImGui::SetNextItemWidth(200);
	changed |= ImGui::SliderFloat("Maks. odleglosc innych [m]", &g_cfg.othersMaxDist, 10.0f, 200.0f, "%.0f");
	changed |= ImGui::Checkbox("Tabelka pod moja postacia (gracze bez pozycji)", &g_cfg.showOthers);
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
	api->Events_Subscribe(EV_ARCDPS_COMBATEVENT_LOCAL_RAW, OnCombatLocal);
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
	g_api->Events_Unsubscribe(EV_ARCDPS_COMBATEVENT_LOCAL_RAW, OnCombatLocal);
	{ std::lock_guard<std::mutex> lock(g_mtx); StopDebug(); }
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
	g_def.Version     = { 1, 0, 3, 0 };  // musi odpowiadac tagowi release na GitHubie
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
