// Układ pamięci MumbleLink w GW2 (udostępniany przez Nexus jako DL_MUMBLE_LINK).
#pragma once
#include <cstdint>

#pragma pack(push, 1)
struct Gw2MumbleContext {
	unsigned char serverAddress[28];
	uint32_t mapId;
	uint32_t mapType;
	uint32_t shardId;
	uint32_t instance;
	uint32_t buildId;
	uint32_t uiState;
	uint16_t compassWidth;
	uint16_t compassHeight;
	float    compassRotation;
	float    playerX;
	float    playerY;
	float    mapCenterX;
	float    mapCenterY;
	float    mapScale;
	uint32_t processId;
	uint8_t  mountIndex;
};
#pragma pack(pop)

struct LinkedMem {
	uint32_t uiVersion;
	uint32_t uiTick;
	float    fAvatarPosition[3];
	float    fAvatarFront[3];
	float    fAvatarTop[3];
	wchar_t  name[256];
	float    fCameraPosition[3];
	float    fCameraFront[3];
	float    fCameraTop[3];
	wchar_t  identity[256];
	uint32_t context_len;
	union {
		unsigned char    context[256];
		Gw2MumbleContext gw2;
	};
	wchar_t  description[2048];
};

enum : uint32_t {
	UI_MAP_OPEN       = 1u << 0,
	UI_GAME_FOCUS     = 1u << 3,
	UI_TEXTBOX_FOCUS  = 1u << 5,
	UI_IN_COMBAT      = 1u << 6,
};
