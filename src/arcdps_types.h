// Struktury ArcDPS przekazywane przez Nexus (addon "ArcDPS Integration").
#pragma once
#include <cstdint>

struct cbtevent {
	uint64_t time;
	uint64_t src_agent;
	uint64_t dst_agent;
	int32_t  value;
	int32_t  buff_dmg;
	uint32_t overstack_value;
	uint32_t skillid;
	uint16_t src_instid;
	uint16_t dst_instid;
	uint16_t src_master_instid;
	uint16_t dst_master_instid;
	uint8_t  iff;
	uint8_t  buff;
	uint8_t  result;
	uint8_t  is_activation;
	uint8_t  is_buffremove;
	uint8_t  is_ninety;
	uint8_t  is_fifty;
	uint8_t  is_moving;
	uint8_t  is_statechange;
	uint8_t  is_flanking;
	uint8_t  is_shields;
	uint8_t  is_offcycle;
	uint8_t  pad61;
	uint8_t  pad62;
	uint8_t  pad63;
	uint8_t  pad64;
};

struct ag {
	char*     name;
	uintptr_t id;
	uint32_t  prof;
	uint32_t  elite;
	uint32_t  self;
	uint16_t  team;
};

struct EvCombatData {
	cbtevent* ev;
	ag*       src;
	ag*       dst;
	char*     skillname;
	uint64_t  id;
	uint64_t  revision;
};

#define EV_ARCDPS_COMBATEVENT_SQUAD_RAW "EV_ARCDPS_COMBATEVENT_SQUAD_RAW"
#define EV_ARCDPS_COMBATEVENT_LOCAL_RAW "EV_ARCDPS_COMBATEVENT_LOCAL_RAW"

enum : uint8_t {
	CBTB_NONE   = 0,
	CBTB_ALL    = 1,
	CBTB_SINGLE = 2,
	CBTB_MANUAL = 3,
};

enum : uint8_t {
	CBTS_NONE        = 0,
	CBTS_EXITCOMBAT  = 2,
	CBTS_CHANGEDEAD  = 5,
	CBTS_DESPAWN     = 8,
	CBTS_BUFFINITIAL = 18,
	CBTS_POSITION    = 19,  // src = agent, x/y w dst_agent (float[2]), z w value (float)
	CBTS_STACKACTIVE = 27,
	CBTS_STACKRESET  = 28,
	// Nowy format buffow - ustalony z logow walk (grudzien 2026):
	CBTS_BUFFAPPLY     = 69,  // dst dostaje stack, pad61-64 = ID stacka, value = czas trwania
	CBTS_BUFFREMOVE    = 71,  // src traci jeden stack, pad61-64 = ID stacka
	CBTS_BUFFREMOVEALL = 72,  // src traci wszystkie stacki, result = ile ich bylo
};
