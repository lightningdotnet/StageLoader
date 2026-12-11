#include "nodes.h"

#include <atomic>
#include <mutex>

#include "game.h"
#include "il2cpp.h"
#include "log.h"
#include "registry.h"

namespace nodes {
namespace {

using game::MethodSpec;
using MI = const MethodInfo*;
using U = uintptr_t;

struct NativeSpan {  // RebirthCommon.IO.Native.NativeSpan<byte>
    const uint8_t* ptr;
    int32_t length;
};

Il2CppClass* g_node_class = nullptr;
int g_node_id = -1;  // SongNode.<Id>k__BackingField
std::mutex g_node_mu;

using SuppressFinalize_t = void (*)(void*, MI);
SuppressFinalize_t g_suppress_finalize = nullptr;
using StaticLoadChart_t = void* (*)(Il2CppString*, NativeSpan*, U, MI);
StaticLoadChart_t g_static_load_chart = nullptr;

registry::Song* song_of(void* node) {
    return node ? registry::find(il2cpp::at<Il2CppString*>(node, g_node_id)) : nullptr;
}

// SongManager.GetSongNode(string id): a stub node for custom IDs. Official IDs are untouched.
const MethodSpec kGetSongNode{"RebirthClient.Common.Song", "SongManager", "GetSongNode", 1, nullptr, 0x4ABD300};
using GetSongNode_t = void* (*)(void*, Il2CppString*, MI);
GetSongNode_t o_GetSongNode;
void* hk_GetSongNode(void* mgr, Il2CppString* id, MI mi) {
    if (registry::Song* s = registry::find(id)) return node_for(*s);
    return o_GetSongNode(mgr, id, mi);
}

// SongNode.LoadChart(CancellationToken), thread pool. The game's static loader parses an STSG
// container holding the compiled chart.
const MethodSpec kLoadChart{"RebirthClient.Common.Song", "SongNode", "LoadChart", 1, nullptr, 0x4ADD170};
const MethodSpec kStaticLoadChart{"RebirthClient.Common.Song", "SongNode", "LoadChart", 3, nullptr, 0x4ADCF00};
using LoadChart_t = void* (*)(void*, U, MI);
LoadChart_t o_LoadChart;
void* hk_LoadChart(void* node, U ct, MI mi) {
    registry::Song* s = song_of(node);
    if (!s) return o_LoadChart(node, ct, mi);
    const std::vector<uint8_t>* dat = registry::chart_dat(*s);  // compiled once per session
    if (!dat) return nullptr;  // logged; the game shows "Failed to load chart" and returns to the menu
    NativeSpan span{dat->data(), (int32_t)dat->size()};
    return g_static_load_chart(il2cpp::at<Il2CppString*>(node, g_node_id), &span, ct, nullptr);
}

// SongNode.LoadLipSync(CancellationToken): custom songs have none; the game substitutes empty data.
const MethodSpec kLoadLipSync{"RebirthClient.Common.Song", "SongNode", "LoadLipSync", 1, nullptr, 0x4ADD740};
using LoadLipSync_t = void* (*)(void*, U, MI);
LoadLipSync_t o_LoadLipSync;
void* hk_LoadLipSync(void* node, U ct, MI mi) {
    if (song_of(node)) return nullptr;
    return o_LoadLipSync(node, ct, mi);
}

// LipSyncController.ChartUpdate (every frame) reads _data.Visemes[_visemeIndex] without checking that
// the list has entries, so with the game's empty fallback LipSyncData it throws on every frame. With
// no visemes there is nothing to animate, so skip it.
const MethodSpec kLipSyncUpdate{"RebirthClient.Venues.Common", "LipSyncController", "ChartUpdate", 0, nullptr, 0x4C20DA0};
using LipSyncUpdate_t = void (*)(void*, MI);
LipSyncUpdate_t o_LipSyncUpdate;
int g_lsc_data = -1, g_lsd_visemes = -1;
std::atomic<int> g_list_size{-1};  // List<T>._size, resolved from the first list seen
void hk_LipSyncUpdate(void* self, MI mi) {
    if (void* data = il2cpp::at<void*>(self, g_lsc_data)) {
        if (void* list = il2cpp::at<void*>(data, g_lsd_visemes)) {
            int off = g_list_size;
            if (off < 0) g_list_size = off = il2cpp::field_offset(il2cpp::object_get_class((Il2CppObject*)list), "_size");
            if (off >= 0 && il2cpp::at<int32_t>(list, off) == 0) return;
        }
    }
    o_LipSyncUpdate(self, mi);
}

}  // namespace

void* node_for(registry::Song& s) {
    std::lock_guard<std::mutex> lk(g_node_mu);
    if (s.node)
        if (void* n = il2cpp::gchandle_get_target(s.node)) return n;
    // A bare SongNode: the real constructor wants the encrypted package stream, which custom songs
    // don't have. Every SongNode method that would touch those fields is hooked for stubs, stubs are
    // never added to SongManager._songNodes (so SongManager.Dispose never sees them), and the strong
    // handle plus SuppressFinalize keep the finalizer (ClosePackageFile) from ever running.
    il2cpp::attach_thread();
    void* node = il2cpp::object_new(g_node_class);
    if (!node) return nullptr;
    il2cpp::set_ref(node, g_node_id, il2cpp::make_string(s.meta.id));
    g_suppress_finalize(node, nullptr);
    s.node = il2cpp::gchandle_new((Il2CppObject*)node, false);
    return node;
}

void* chart_for_test(registry::Song& s) {
    void* node = node_for(s);
    return node ? hk_LoadChart(node, 0, nullptr) : nullptr;
}

bool install() {
    g_node_class = game::find_class("RebirthClient.Common.Song", "SongNode");
    if (!g_node_class) return false;
    g_node_id = game::field(g_node_class, "<Id>k__BackingField");
    g_static_load_chart = (StaticLoadChart_t)game::resolve_ptr(kStaticLoadChart);
    g_suppress_finalize = (SuppressFinalize_t)game::resolve_ptr({"System", "GC", "SuppressFinalize", 1, nullptr, 0});
    if (g_node_id < 0 || !g_static_load_chart || !g_suppress_finalize) return false;
    bool ok = game::hook(kGetSongNode, &hk_GetSongNode, &o_GetSongNode) && game::hook(kLoadChart, &hk_LoadChart, &o_LoadChart) &&
              game::hook(kLoadLipSync, &hk_LoadLipSync, &o_LoadLipSync);
    LOG(ok ? "song node hooks installed" : "song node hooks FAILED");

    // Optional: without it a song without lip sync only fills the game's log with errors.
    Il2CppClass* lsc = game::find_class("RebirthClient.Venues.Common", "LipSyncController");
    Il2CppClass* lsd = game::find_class("RebirthCommon.Parsing", "LipSyncData");
    g_lsc_data = lsc ? game::field(lsc, "_data") : -1;
    g_lsd_visemes = lsd ? game::field(lsd, "<Visemes>k__BackingField") : -1;
    if (ok && g_lsc_data >= 0 && g_lsd_visemes >= 0 && game::hook(kLipSyncUpdate, &hk_LipSyncUpdate, &o_LipSyncUpdate))
        LOG("lip sync guard installed");
    else if (ok)
        LOG("note: lip sync guard not installed; songs without lip sync will log errors while playing");
    return ok;
}

}  // namespace nodes
