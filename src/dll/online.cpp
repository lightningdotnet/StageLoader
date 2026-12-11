#include "online.h"

#include <atomic>
#include <cstring>

#include "game.h"
#include "log.h"

namespace online {
namespace {

using game::MethodSpec;
using game::UniTaskBool;
using game::UniTaskResult;
using game::UniTaskResultRef;
using game::UniTaskVoid;
using MI = const MethodInfo*;
using U = uintptr_t;  // an integer/pointer/by-pointer-struct argument slot, forwarded untouched

std::atomic<bool> g_custom_active{false};

template <class T>
T* fail_offline(T* ret) {
    *ret = {};
    ret->result.error = game::kApiOffline;  // a completed task holding a failed Result
    return ret;
}

// --- Which song is being played -------------------------------------------------------------

const MethodSpec kSpawnPlayers{"RebirthClient.Gameplay", "GameplayManager", "SpawnPlayers", 0, nullptr, 0x4BBEF90};
const MethodSpec kGetSong{"RebirthClient.Common.Loading", "GameplayParameters", "get_Song", 0, nullptr, 0x4961770};
int g_gm_params = -1;  // GameplayManager._gameplayParameters (embedded struct)
using GetSong_t = void* (*)(void* params, MI);
GetSong_t p_get_song;
MI mi_get_song;

using SpawnPlayers_t = void (*)(void*, MI);
SpawnPlayers_t o_SpawnPlayers;
void hk_SpawnPlayers(void* gm, MI mi) {
    void* song = p_get_song((char*)gm + g_gm_params, mi_get_song);
    bool custom = game::is_custom_entry(song);
    g_custom_active = custom;
    if (custom) LOG("custom song starting; online score stream disabled for this play");
    o_SpawnPlayers(gm, mi);
}

// --- Score submission: the tracking stream is the only path ----------------------------------

const MethodSpec kStartStream{"RebirthApiClient.Unity", "RebirthApiManager", "StartStream", 4, nullptr, 0x4893A50};
using StartStream_t = UniTaskResultRef* (*)(UniTaskResultRef*, void*, U, U, U, U, MI);
StartStream_t o_StartStream;
UniTaskResultRef* hk_StartStream(UniTaskResultRef* ret, void* self, U header, U log, U ct, U timeout, MI mi) {
    if (g_custom_active) {
        LOG("blocked tracking stream (custom song)");
        return fail_offline(ret);
    }
    return o_StartStream(ret, self, header, log, ct, timeout, mi);
}

// --- Leaderboard reads (song ID in the request) -----------------------------------------------

const MethodSpec kGetScorePage{"RebirthApiClient.Unity", "RebirthApiManager", "GetScorePage", 6, nullptr, 0x488FFC0};
using GetScorePage_t = UniTaskResultRef* (*)(UniTaskResultRef*, void*, Il2CppString*, U, U, U, U, U, MI);
GetScorePage_t o_GetScorePage;
UniTaskResultRef* hk_GetScorePage(UniTaskResultRef* r, void* s, Il2CppString* id, U a, U b, U c, U d, U ct, MI mi) {
    return game::is_custom_id(id) ? fail_offline(r) : o_GetScorePage(r, s, id, a, b, c, d, ct, mi);
}

const MethodSpec kGetScoreRanking{"RebirthApiClient.Unity", "RebirthApiManager", "GetScoreRanking", 5, nullptr, 0x4890140};
using GetScoreRanking_t = UniTaskResultRef* (*)(UniTaskResultRef*, void*, Il2CppString*, U, U, U, U, MI);
GetScoreRanking_t o_GetScoreRanking;
UniTaskResultRef* hk_GetScoreRanking(UniTaskResultRef* r, void* s, Il2CppString* id, U a, U b, U guid, U ct, MI mi) {
    return game::is_custom_id(id) ? fail_offline(r) : o_GetScoreRanking(r, s, id, a, b, guid, ct, mi);
}

const MethodSpec kGetBandScorePage{"RebirthApiClient.Unity", "RebirthApiManager", "GetBandScorePage", 4, nullptr, 0x488F5E0};
using GetBandScorePage_t = UniTaskResultRef* (*)(UniTaskResultRef*, void*, Il2CppString*, U, U, U, MI);
GetBandScorePage_t o_GetBandScorePage;
UniTaskResultRef* hk_GetBandScorePage(UniTaskResultRef* r, void* s, Il2CppString* id, U a, U b, U ct, MI mi) {
    return game::is_custom_id(id) ? fail_offline(r) : o_GetBandScorePage(r, s, id, a, b, ct, mi);
}

const MethodSpec kGetBandScoreRanking{"RebirthApiClient.Unity", "RebirthApiManager", "GetBandScoreRanking", 3, nullptr, 0x488F740};
using GetBandScoreRanking_t = UniTaskResultRef* (*)(UniTaskResultRef*, void*, Il2CppString*, U, U, MI);
GetBandScoreRanking_t o_GetBandScoreRanking;
UniTaskResultRef* hk_GetBandScoreRanking(UniTaskResultRef* r, void* s, Il2CppString* id, U guid, U ct, MI mi) {
    return game::is_custom_id(id) ? fail_offline(r) : o_GetBandScoreRanking(r, s, id, guid, ct, mi);
}

// --- Rooms: the only three ways a song ID reaches the room server -----------------------------

const MethodSpec kSetSongSelected{"RebirthApiClient.Unity.Room", "RoomHandle", "SetSongSelected", 2, nullptr, 0x49D5860};
const MethodSpec kAddSongToSetlist{"RebirthApiClient.Unity.Room", "RoomHandle", "AddSongToSetlist", 2, nullptr, 0x49D1780};
using RoomSong_t = UniTaskResult* (*)(UniTaskResult*, void*, Il2CppString*, U, MI);
RoomSong_t o_SetSongSelected, o_AddSongToSetlist;
UniTaskResult* hk_SetSongSelected(UniTaskResult* r, void* room, Il2CppString* id, U ct, MI mi) {
    if (game::is_custom_id(id)) {
        LOG("blocked room song selection (custom song)");
        return fail_offline(r);
    }
    return o_SetSongSelected(r, room, id, ct, mi);
}
UniTaskResult* hk_AddSongToSetlist(UniTaskResult* r, void* room, Il2CppString* id, U ct, MI mi) {
    if (game::is_custom_id(id)) {
        LOG("blocked room setlist add (custom song)");
        return fail_offline(r);
    }
    return o_AddSongToSetlist(r, room, id, ct, mi);
}

const MethodSpec kSelectSetlistSong{"RebirthClient.Common.Players.Network", "SocialManager", "SelectSetlistSong", 2, nullptr, 0x48D1E50};
using SelectSetlistSong_t = UniTaskBool* (*)(UniTaskBool*, void*, void*, Il2CppString*, MI);
SelectSetlistSong_t o_SelectSetlistSong;
UniTaskBool* hk_SelectSetlistSong(UniTaskBool* r, void* social, void* player, Il2CppString* id, MI mi) {
    if (game::is_custom_id(id)) {
        LOG("blocked room setlist selection (custom song)");
        *r = {};  // completed, result = false
        return r;
    }
    return o_SelectSetlistSong(r, social, player, id, mi);
}

// UI entry point: picking a custom song while in a room does nothing.
const MethodSpec kGetSocial{"RebirthClient.Common", "GlobalVariables", "get_Social", 0, nullptr, 0x4A88460};
const MethodSpec kIsInRoom{"RebirthClient.Common.Players.Network", "SocialManager", "get_IsInRoom", 0, nullptr, 0x48D8C40};
using GetSocial_t = void* (*)(MI);
using IsInRoom_t = bool (*)(void*, MI);
GetSocial_t p_get_social;
IsInRoom_t p_is_in_room;
MI mi_get_social, mi_is_in_room;
bool in_room() {
    void* social = p_get_social(mi_get_social);
    return social && p_is_in_room(social, mi_is_in_room);
}

const MethodSpec kPlayOrAddSong{"RebirthClient.Menu.MusicLibrary", "MusicLibrary", "PlayOrAddSong", 2, nullptr, 0x4B4B570};
using PlayOrAddSong_t = UniTaskVoid* (*)(UniTaskVoid*, void*, void*, void*, MI);
PlayOrAddSong_t o_PlayOrAddSong;
UniTaskVoid* hk_PlayOrAddSong(UniTaskVoid* r, void* lib, void* song, void* player, MI mi) {
    if (game::is_custom_entry(song) && in_room()) {
        LOG("custom songs can't be played in online rooms");
        *r = {};  // completed task
        return r;
    }
    return o_PlayOrAddSong(r, lib, song, player, mi);
}

// --- Achievements, cosmetics and progression (achievements reach Steam) -----------------------

const MethodSpec kAchApply{"RebirthClient.Common.Achievements", "AchievementManager", "ApplyResultStats", 3, nullptr, 0x4A410B0};
using AchApply_t = void (*)(void*, void*, void*, U, MI);
AchApply_t o_AchApply;
void hk_AchApply(void* self, void* entry, void* stats, U type, MI mi) {
    if (game::is_custom_entry(entry)) return;
    o_AchApply(self, entry, stats, type, mi);
}

const MethodSpec kCosApply{"RebirthClient.Common.Cosmetics", "CosmeticsManager", "ApplyResultStats", 2, nullptr, 0x49F1F00};
using CosApply_t = void (*)(void*, void*, void*, MI);
CosApply_t o_CosApply;
void hk_CosApply(void* self, void* entry, void* stats, MI mi) {
    if (game::is_custom_entry(entry)) return;
    o_CosApply(self, entry, stats, mi);
}

// Custom results never enter the game's progression save: it feeds XP, quests and the Steam
// QuickplayStar counter.
const MethodSpec kUpdateSongStats{"RebirthClient.Common.Progression", "ProgressionTracker", "UpdateSongStats", 3, nullptr, 0x4B12D80};
using UpdateSongStats_t = bool (*)(void*, void*, void*, U, MI);
UpdateSongStats_t o_UpdateSongStats;
bool hk_UpdateSongStats(void* self, void* song, void* stats, U type, MI mi) {
    if (game::is_custom_entry(song)) return false;
    return o_UpdateSongStats(self, song, stats, type, mi);
}

const MethodSpec kUpdateSectionStats{"RebirthClient.Common.Progression", "ProgressionTracker", "UpdateSectionStats", 2, nullptr, 0x4B12BC0};
using UpdateSectionStats_t = bool (*)(void*, void*, void*, MI);
UpdateSectionStats_t o_UpdateSectionStats;
bool hk_UpdateSectionStats(void* self, void* song, void* players, MI mi) {
    if (game::is_custom_entry(song)) return false;
    return o_UpdateSectionStats(self, song, players, mi);
}

// --- Campaign: drop custom songs from the tour candidate pool ---------------------------------

const MethodSpec kGetCandidates{"RebirthClient.Campaign.TourTimeline.SongSelection", "SongSelectionSubMenu", "GetCandidates", 2, nullptr, 0x4BF3DC0};
using GetCandidates_t = void* (*)(void*, void*, MI);
GetCandidates_t o_GetCandidates;
void* hk_GetCandidates(void* tour, void* settings, MI mi) {
    void* list = o_GetCandidates(tour, settings, mi);
    game::remove_custom_entries(list);  // List<ValueTuple<SongEntry, float>>
    return list;
}

}  // namespace

bool custom_song_active() { return g_custom_active; }

bool install() {
    // Helpers first: hooks below depend on them.
    Il2CppClass* gm = game::find_class("RebirthClient.Gameplay", "GameplayManager");
    g_gm_params = game::field(gm, "_gameplayParameters");
    mi_get_song = game::resolve(kGetSong);
    mi_get_social = game::resolve(kGetSocial);
    mi_is_in_room = game::resolve(kIsInRoom);
    if (g_gm_params < 0 || !mi_get_song || !mi_get_social || !mi_is_in_room) return false;
    p_get_song = (GetSong_t)il2cpp::method_pointer(mi_get_song);
    p_get_social = (GetSocial_t)il2cpp::method_pointer(mi_get_social);
    p_is_in_room = (IsInRoom_t)il2cpp::method_pointer(mi_is_in_room);

    bool ok = true;
    ok = ok && game::hook(kSpawnPlayers, &hk_SpawnPlayers, &o_SpawnPlayers);
    ok = ok && game::hook(kStartStream, &hk_StartStream, &o_StartStream);
    ok = ok && game::hook(kGetScorePage, &hk_GetScorePage, &o_GetScorePage);
    ok = ok && game::hook(kGetScoreRanking, &hk_GetScoreRanking, &o_GetScoreRanking);
    ok = ok && game::hook(kGetBandScorePage, &hk_GetBandScorePage, &o_GetBandScorePage);
    ok = ok && game::hook(kGetBandScoreRanking, &hk_GetBandScoreRanking, &o_GetBandScoreRanking);
    ok = ok && game::hook(kSetSongSelected, &hk_SetSongSelected, &o_SetSongSelected);
    ok = ok && game::hook(kAddSongToSetlist, &hk_AddSongToSetlist, &o_AddSongToSetlist);
    ok = ok && game::hook(kSelectSetlistSong, &hk_SelectSetlistSong, &o_SelectSetlistSong);
    ok = ok && game::hook(kPlayOrAddSong, &hk_PlayOrAddSong, &o_PlayOrAddSong);
    ok = ok && game::hook(kAchApply, &hk_AchApply, &o_AchApply);
    ok = ok && game::hook(kCosApply, &hk_CosApply, &o_CosApply);
    ok = ok && game::hook(kUpdateSongStats, &hk_UpdateSongStats, &o_UpdateSongStats);
    ok = ok && game::hook(kUpdateSectionStats, &hk_UpdateSectionStats, &o_UpdateSectionStats);
    ok = ok && game::hook(kGetCandidates, &hk_GetCandidates, &o_GetCandidates);
    LOG(ok ? "online safety hooks installed" : "online safety hooks FAILED");
    return ok;
}

}  // namespace online
