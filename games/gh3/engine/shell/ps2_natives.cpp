// SPDX-License-Identifier: LicenseRef-GDE-PolyForm-NC-1.0.0-plus-terms
// Guitar Dream Engine, https://github.com/mbracali/prj-gd-engine. See LICENSE and LICENSE-ADDITIONAL-TERMS.md.
//
// The C functions the PS2 scripts call that the 360's do not (or name differently). gd04's
// ui/natives_flow.cpp is compiled unchanged with addFlowNatives renamed to gd04_addFlowNatives
// (engine/CMakeLists.txt); this addFlowNatives runs it, then adds these. [C: the PS2 scripts' use;
// the answers are the port's, as gd04's are for the 360.]
#include "ui/natives_flow.h"

#include <SDL3/SDL_log.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <memory>
#include <string>
#include <vector>

#include "data/qbkey.h"
#include "script/vm.h"
#include "ui/front_end.h"
#include "ui/ui_system.h"

void gd04_addFlowNatives(qs::Vm& vm, FlowState& state);

namespace {

uint32_t K(const char* s) { return qbkey::key(s); }

qb::Struct* locals(qs::ScriptRun& run) {
    if (run.frames.empty()) return nullptr;
    if (!run.frames.back().locals) run.frames.back().locals = std::make_shared<qb::Struct>();
    return run.frames.back().locals.get();
}

void setLocal(qs::ScriptRun& run, const char* name, qb::Value v) {
    if (qb::Struct* l = locals(run)) qs::Vm::set(*l, K(name), std::move(v));
}

uint32_t keyOf(const qb::Value* v) {
    if (!v) return 0;
    if (v->type == qb::Type::String || v->type == qb::Type::WString) return K(v->str.c_str());
    return v->type == qb::Type::Key || v->type == qb::Type::KeyPtr ? v->key : 0;
}

std::string upper(std::string s) {
    for (char& c : s) c = char(std::toupper(static_cast<unsigned char>(c)));
    return s;
}

qb::Value emptyArray() {
    qb::Value a;
    a.type = qb::Type::Array;
    a.arr = std::make_shared<qb::Array>();
    return a;
}

// The guitar select's lists, which the PS2 builds in C and the 360 in scripts of the same names
// (get_musician_instrument_struct's order: musician_instrument, then download_musician_instrument).
// Each is called with gs_available_instruments, the name of a global array of instrument ids
// (guitar_select_available_guitar_array) [C: 360 scripts select_guitar_build_brand_array,
// select_guitar_build_finish_array; PS2 scripts create_select_guitar_menu, select_guitar_create_finish_menu].
struct Instruments {
    std::vector<const qb::Struct*> all;
    std::vector<uint32_t> available;  // the ids offered, in order

    Instruments(qs::Vm& v, const qb::Struct& p) {
        for (const char* n : {"musician_instrument", "download_musician_instrument"})
            if (const qb::Value* a = v.global(K(n)); a && a->type == qb::Type::Array && a->arr)
                for (const qb::Value& e : a->arr->values)
                    if (e.st) all.push_back(e.st.get());
        const qb::Value* list = qs::Vm::param(p, K("gs_available_instruments"));
        if (list && (list->type == qb::Type::Key || list->type == qb::Type::KeyPtr)) list = v.global(list->key);
        if (list && list->type == qb::Type::Array && list->arr)
            for (const qb::Value& e : list->arr->values) available.push_back(keyOf(&e));
    }
    // The instruments offered, in the offered order, each with its struct.
    template <class F> void each(F&& f) const {
        for (uint32_t id : available)
            for (const qb::Struct* s : all)
                if (keyOf(s->find(K("desc_id"))) == id) f(id, *s);
    }
};

}  // namespace

void addFlowNatives(qs::Vm& vm, FlowState& st) {
    gd04_addFlowNatives(vm, st);
    using qs::ScriptRun;
    using qs::Vm;
    auto yes = [](Vm&, ScriptRun&, qb::Struct&) { return true; };

    // The platform is the PS2 the scripts were built for (gd04 answers Xenon). The PS2 scripts
    // keep the 360's branches, which then stay off: guitar_startup's `switch platform` picks
    // ButtonsPS2 and the PS2 heap sizes, and memcard_choose_storage_device returns before the 360's
    // CHECKING popup (it stayed up, focused, after the boot save) [C: PS2 scripts].
    vm.addNative("GetPlatform", [](Vm&, ScriptRun& run, qb::Struct&) {
        setLocal(run, "platform", Vm::makeKey(K("ps2")));
        return true;
    });
    vm.addNative("IsXenon", [](Vm&, ScriptRun&, qb::Struct&) { return false; });
    vm.addNative("IsPS2", yes);

    // WaitOneGameFrame: the PS2 scripts' one-frame wait (wait_for_legal_timer and the
    // memory card loops), as gd04's `Wait 1 gameframe`.
    vm.addNative("WaitOneGameFrame", [](Vm&, ScriptRun& run, qb::Struct&) {
        run.waitFrames = 1;
        return true;
    });

    // The memory card, PS2 style (memcard_using_new_save_system = 0): the save is gd04's save
    // file (game/save.h), so the card is always in, has room, and holds the save when it exists.
    vm.addNative("ShowStorageSelector", yes);
    // The same card stays in and is formatted (ps2_memcard_save_check_status: new_memcard /
    // not_formatted otherwise) [C: PS2 scripts].
    vm.addNative("CardIsNew", [](Vm&, ScriptRun&, qb::Struct&) { return false; });
    vm.addNative("CardIsFormatted", yes);
    vm.addNative("SetSaveFileName", yes);  // the save is gd04's file, whatever the card name
    // GetMemCardDirectoryListing FileType = progress -> totalthps4filesoncard (1: a save to load)
    // [C: memcard_check_for_existing_save].
    vm.addNative("GetMemCardDirectoryListing", [&st](Vm&, ScriptRun& run, qb::Struct&) {
        setLocal(run, "totalthps4filesoncard", Vm::makeInt(st.saveExists ? 1 : 0));
        return true;
    });
    // The save's stamp, globaltag_checksum: ps2_memcard_load compares it before and after a load, and
    // takes a save whose stamp differs for another version's (no save, and the tags cleared). Saves
    // made before the engine could work the stamp out have none: they take the running one.
    qs::Native gd04Load = vm.native(K("LoadFromMemoryCard"));
    vm.addNative("LoadFromMemoryCard", [gd04Load](Vm& v, ScriptRun& run, qb::Struct& p) {
        const uint32_t tag = K("globaltag_checksum");
        const qb::Struct running = v.globalTags[tag];
        v.globalTags[tag] = {};
        const bool ok = gd04Load && gd04Load(v, run, p);
        qb::Struct& now = v.globalTags[tag];
        const qb::Value* stamp = now.find(tag);
        if (!ok) now = running;
        else if (!stamp || stamp->type != qb::Type::Key) {
            SDL_Log("save: loaded, from before the save stamp: kept");
            now = running;
        } else {
            SDL_Log("save: loaded");
        }
        return ok;
    });
    vm.addNative("ClearGlobalTags", [](Vm& v, ScriptRun&, qb::Struct&) {
        SDL_Log("save: the tags cleared (ClearGlobalTags)");
        v.globalTags.clear();
        v.globalTagSections.clear();
        return true;
    });
    // GetMemCardSpaceRequired / Available -> SpaceRequired / SpaceAvailable [C: ps2_memcard_check_for_space].
    vm.addNative("GetMemCardSpaceRequired", [](Vm&, ScriptRun& run, qb::Struct&) {
        setLocal(run, "SpaceRequired", Vm::makeInt(1));
        return true;
    });
    vm.addNative("GetMemCardSpaceAvailable", [](Vm&, ScriptRun& run, qb::Struct&) {
        setLocal(run, "SpaceAvailable", Vm::makeInt(1 << 20));
        return true;
    });

    // HACK_ps2_set/get_saveload_successor_checksum: the flow state a save or load screen goes
    // on to, kept for start_flow_manager and ui_flow_manager_respond_to_action, which replace the
    // flow state HACK_ps2_saveload_successor with it (None when there is none) [C: PS2 scripts].
    // The state comes as an unnamed key (`<arg> state`, `$None`), which Vm::positional skips as a flag.
    static uint32_t successor = K("None");
    vm.addNative("HACK_ps2_set_saveload_successor_checksum", [](Vm&, ScriptRun&, qb::Struct& p) {
        successor = K("None");
        for (const qb::Item& it : p.items)
            if (it.name == 0 && (it.value.type == qb::Type::Key || it.value.type == qb::Type::KeyPtr)) {
                successor = it.value.key;
                break;
            }
        return true;
    });
    vm.addNative("HACK_ps2_get_saveload_successor_checksum", [](Vm&, ScriptRun& run, qb::Struct&) {
        setLocal(run, "ps2_saveload_successor_checksum", Vm::makeKey(successor));
        return true;
    });

    // PS2 loaders and setup whose work the port does elsewhere (fonts: data/font.cpp decompresses
    // them; sound: shell/ps2_sound.cpp; anims, node flags, lighting: P4). Answered yes, listed once
    // in the log so they stay visible.
    for (const char* n : {"AllocateDecompressedFontBuffers", "DecompressFonts", "LoadStreamHeader",
                          "ReloadSFX", "LoadAnim", "create_node_flags", "LightShow_UpdateLightingTweaks", "Randomize",
                          "MoviePlayerAllowController2", "ClearSceneGraph", "HackSetReverbPlease", "memdeleteheap"})
        vm.addNative(n, yes);
    // GetLanguage -> language: the USA disc's English (create_loading_screen's default branch picks
    // the English loading text) [C: PS2 scripts].
    vm.addNative("GetLanguage", [](Vm&, ScriptRun& run, qb::Struct&) {
        setLocal(run, "language", Vm::makeKey(K("LANGUAGE_ENGLISH")));
        return true;
    });
    // GetHeapSize <heap> -> size: pre_movie_cleanup keeps the PS2 heaps' sizes to rebuild them
    // after a movie; the port has no such heaps.
    vm.addNative("GetHeapSize", [](Vm&, ScriptRun& run, qb::Struct&) {
        setLocal(run, "size", Vm::makeInt(0));
        return true;
    });
    // select_guitar_build_brand_array gs_available_instruments Player -> gs_available_brands: the
    // offered instruments' models (`Name`), each once, in order; gs_selected_brand_p<Player> = the
    // index of the model of the player's instrument (player<n>_status.instrument_id).
    vm.addNative("select_guitar_build_brand_array", [](Vm& v, ScriptRun& run, qb::Struct& p) {
        const int player = int(Vm::number(Vm::param(p, K("Player")), 1));
        uint32_t current = 0;
        if (const qb::Value* ps = v.global(K(player == 2 ? "player2_status" : "player1_status")); ps && ps->st)
            current = keyOf(ps->st->find(K("instrument_id")));
        qb::Value brands = emptyArray();
        brands.arr->type = qb::Type::String;
        Instruments(v, p).each([&](uint32_t id, const qb::Struct& s) {
            const qb::Value* name = s.find(K("Name"));
            if (!name) return;
            auto& vals = brands.arr->values;
            auto it = std::find_if(vals.begin(), vals.end(), [&](const qb::Value& b) { return b.str == name->str; });
            const int index = int(it - vals.begin());
            if (it == vals.end()) vals.push_back(*name);
            if (id == current) v.setGlobal(K(player == 2 ? "gs_selected_brand_p2" : "gs_selected_brand_p1"), Vm::makeInt(index));
        });
        setLocal(run, "gs_available_brands", brands);
        return true;
    });
    // select_guitar_build_finish_array brand gs_available_instruments -> gs_available_finishes: the
    // ids of the offered instruments of that model (brand: get_instrument_brand_and_finish's
    // upper-case instrument_brand, the model's Name).
    vm.addNative("select_guitar_build_finish_array", [](Vm& v, ScriptRun& run, qb::Struct& p) {
        const qb::Value* brand = Vm::param(p, K("brand"));
        const std::string want = brand ? upper(brand->str) : std::string();
        qb::Value finishes = emptyArray();
        finishes.arr->type = qb::Type::Key;
        Instruments(v, p).each([&](uint32_t id, const qb::Struct& s) {
            const qb::Value* name = s.find(K("Name"));
            if (name && upper(name->str) == want) finishes.arr->values.push_back(Vm::makeKey(id));
        });
        if (finishes.arr->values.empty()) v.logOnce("select_guitar_build_finish_array: no instrument of model " + want);
        setLocal(run, "gs_available_finishes", finishes);
        return true;
    });
    // proj_gh3c_build_gs_available_guitar_array_last_loop guitar_select_available_instruments ->
    // array: each offered instrument's index in the instrument list (the 360 script
    // build_gs_available_guitar_array's last loop; the PS2 script stores it in
    // guitar_select_guitar_indeces / _bass_indeces).
    vm.addNative("proj_gh3c_build_gs_available_guitar_array_last_loop", [](Vm& v, ScriptRun& run, qb::Struct& p) {
        qb::Struct q;
        if (const qb::Value* a = Vm::param(p, K("guitar_select_available_instruments"))) Vm::set(q, K("gs_available_instruments"), *a);
        const Instruments ins(v, q);
        qb::Value out = emptyArray();
        out.arr->type = qb::Type::Int;
        for (uint32_t id : ins.available)
            for (size_t j = 0; j < ins.all.size(); ++j)
                if (keyOf(ins.all[j]->find(K("desc_id"))) == id) {
                    out.arr->values.push_back(Vm::makeInt(int32_t(j)));
                    break;
                }
        setLocal(run, "array", out);
        return true;
    });
    // store_prune_guitar_finishes guitar_array -> guitar_array: the store's finishes without those
    // whose model the player has no guitar or bass of: the models (`guitar` / `bass` fields) of
    // Free_Guitars, Free_Basses and the unlocked Bonus_Guitars / Bonus_Basses (360 script of the
    // same name, in C on the PS2).
    vm.addNative("store_prune_guitar_finishes", [](Vm& v, ScriptRun& run, qb::Struct& p) {
        const qb::Value* in = Vm::param(p, K("guitar_array"));
        if (!in || in->type != qb::Type::Array || !in->arr) return false;
        const Instruments ins(v, qb::Struct{});
        auto info = [&](uint32_t id) -> const qb::Struct* {
            for (const qb::Struct* s : ins.all)
                if (keyOf(s->find(K("desc_id"))) == id) return s;
            return nullptr;
        };
        auto unlocked = [&](uint32_t id) {
            auto t = v.globalTags.find(id);
            return t != v.globalTags.end() && Vm::number(Vm::param(t->second, K("unlocked")), 0) != 0;
        };
        std::vector<uint32_t> models;
        auto add = [&](const qb::Struct* s, const char* field) {
            if (const qb::Value* m = s ? s->find(K(field)) : nullptr) models.push_back(keyOf(m));
        };
        for (const char* list : {"Free_Guitars", "Free_Basses"})
            if (const qb::Value* a = v.global(K(list)); a && a->arr)
                for (const qb::Value& e : a->arr->values) add(info(keyOf(&e)), list[5] == 'G' ? "guitar" : "bass");
        for (const char* list : {"Bonus_Basses", "Bonus_Guitars"})
            if (const qb::Value* a = v.global(K(list)); a && a->arr)
                for (const qb::Value& e : a->arr->values) {
                    const uint32_t id = e.st ? keyOf(e.st->find(K("id"))) : 0;
                    if (!id || !unlocked(id)) continue;
                    const qb::Struct* s = info(id);
                    add(s, s && keyOf(s->find(K("Type"))) == K("guitar") ? "guitar" : "bass");
                }
        qb::Value out = *in;
        out.arr = std::make_shared<qb::Array>(*in->arr);
        auto& vals = out.arr->values;
        vals.erase(std::remove_if(vals.begin(), vals.end(),
                                  [&](const qb::Value& e) {
                                      const qb::Struct* s = info(e.st ? keyOf(e.st->find(K("id"))) : 0);
                                      const qb::Value* m = s ? s->find(K("guitar")) : nullptr;
                                      if (!m && s) m = s->find(K("bass"));
                                      return std::find(models.begin(), models.end(), keyOf(m)) == models.end();
                                  }),
                   vals.end());
        setLocal(run, "guitar_array", out);
        return true;
    });
    // get_song_rhythm_track_cfunc song -> rhythm_track: gh3_songlist_props.<song>.rhythm_track
    // (the 360 script get_song_rhythm_track; it asserts on an unknown song).
    vm.addNative("get_song_rhythm_track_cfunc", [](Vm& v, ScriptRun& run, qb::Struct& p) {
        const uint32_t song = keyOf(Vm::param(p, K("song")));
        const qb::Value* props = v.global(K("gh3_songlist_props"));
        const qb::Value* s = props && props->st ? props->st->find(song) : nullptr;
        const qb::Value* rt = s && s->st ? s->st->find(K("rhythm_track")) : nullptr;
        if (!rt) {
            v.logOnce("get_song_rhythm_track_cfunc: no rhythm_track for " + qbkey::name(song));
            return false;
        }
        setLocal(run, "rhythm_track", *rt);
        return true;
    });
    // PS2 names of calls gd04 answers as it does the 360's: update_guitar_volume_cfunc is the 360's
    // UpdateGuitarVolume (gd04's song core sets the guitar volume itself); SetNoteMappings registers
    // the note mappings that gd04 reads from the globals (CameraCuts_NoteMapping, LightShow_NoteMapping).
    for (const char* n : {"update_guitar_volume_cfunc", "SetNoteMappings"}) vm.addNative(n, yes);
    // PS2 rendering and sound housekeeping with nothing to do yet (shadows and depth of field: P4).
    for (const char* n : {"ShowStencilShadow", "HideStencilShadow", "SetPS2DOFZ", "BCSND_UpdateSound"}) vm.addNative(n, yes);
    // Obj_GetID (should_display_debug_info, a debug overlay's check): no object, so no overlay.
    vm.addNative("Obj_GetID", [](Vm&, ScriptRun&, qb::Struct&) { return false; });
    // start_gem_scroller: gd04 replaces the script with its native song start, which skips the PS2
    // script's loads: LoadPak 'pak/oogame/oogame.pak' and the mode's HUD art, a pak of the
    // guitar_hud map (pak/guitar_hud/<pak>/: the rock meter, score counter, star power tubes; on
    // the 360 they are in the global zone). The pak: coop_career for p2_career / p2_coop, faceoff
    // for p2_faceoff (and p2_pro_faceoff: the PS2 script's test for it lacks its `$` and is never
    // true, which would leave the two-player meter without its art; gd04 shows it), battle for
    // p2_battle or a boss battle, career otherwise [C: PS2 script start_gem_scroller].
    qs::Native gd04Start = vm.native(K("start_gem_scroller"));
    vm.addNative("start_gem_scroller", [gd04Start](Vm& v, ScriptRun& run, qb::Struct& p) {
        const qb::Value* gm = v.global(K("game_mode"));
        const uint32_t mode = gm ? keyOf(gm) : 0;
        const char* hud = "career";
        if (mode == K("p2_career") || mode == K("p2_coop")) hud = "coop_career";
        else if (mode == K("p2_faceoff") || mode == K("p2_pro_faceoff")) hud = "faceoff";
        else if (mode == K("p2_battle") || Vm::number(v.global(K("boss_battle")), 0) == 1) hud = "battle";
        qb::Struct oogame;
        oogame.items.push_back(qb::Item{0, Vm::makeString("pak/oogame/oogame.pak")});
        v.run(K("LoadPak"), oogame);
        qb::Struct block;
        Vm::set(block, K("map"), Vm::makeKey(K("guitar_hud")));
        Vm::set(block, K("pak"), Vm::makeKey(K(hud)));
        v.run(K("SetPakManCurrentBlock"), block);
        return gd04Start ? gd04Start(v, run, p) : false;
    });
    SDL_Log("ps2: natives added (memory card, flow successor, PS2 loaders as stubs)");
}

// GetScreenElementPosition ... absolute: the element's corner on the screen (upstream docs/ui.md
// section 2, as UiSystem::draw places it), which gd04 leaves out: it gives the parent-local pos.
// The PS2's memory card warnings put their YES / NO box and highlights with it, and the audio
// settings and multiplayer mode menus use it too [C: PS2 scripts].
void addPs2UiNatives(qs::Vm& vm, FrontEnd& fe) {
    qs::Native gd04Position = vm.native(K("GetScreenElementPosition"));
    vm.addNative("GetScreenElementPosition", [gd04Position, &fe](qs::Vm& v, qs::ScriptRun& run, qb::Struct& p) {
        const qb::Value* id = qs::Vm::param(p, K("id"));
        const ui::Element* e = id && id->type == qb::Type::Key && qs::Vm::flag(p, K("absolute")) ? fe.ui().find(id->key) : nullptr;
        if (!e) return gd04Position ? gd04Position(v, run, p) : false;
        std::vector<const ui::Element*> path;
        for (; e && e->parent; e = e->parent) path.push_back(e);
        float cx = 0, cy = 0, sx = 1, sy = 1, rot = 0;  // the parent's corner, world scale and rotation (radians)
        for (size_t i = path.size(); i-- > 0;) {
            const ui::Element& c = *path[i];
            const ui::Element& up = *c.parent;
            const float ox = ((up.anchorX + 1) / 2 * up.w + c.x) * sx, oy = ((up.anchorY + 1) / 2 * up.h + c.y) * sy;
            const float wx = cx + ox * std::cos(rot) - oy * std::sin(rot), wy = cy + ox * std::sin(rot) + oy * std::cos(rot);
            sx *= c.sx, sy *= c.sy;
            rot = (c.preserveOrientation ? 0 : rot) + c.rot * 3.14159265f / 180;
            const float jx = (c.justX + 1) / 2 * c.w * sx, jy = (c.justY + 1) / 2 * c.h * sy;
            cx = wx - (jx * std::cos(rot) - jy * std::sin(rot)), cy = wy - (jx * std::sin(rot) + jy * std::cos(rot));
        }
        qb::Value pos;
        pos.type = qb::Type::Pair;
        pos.f[0] = cx, pos.f[1] = cy;
        setLocal(run, "ScreenElementPos", pos);
        return true;
    });
}
