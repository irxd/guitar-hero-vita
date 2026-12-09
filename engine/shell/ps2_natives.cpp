// SPDX-License-Identifier: LicenseRef-GDE-PolyForm-NC-1.0.0-plus-terms
// Guitar Dream Engine, https://github.com/mbracali/prj-gd-engine. See LICENSE and LICENSE-ADDITIONAL-TERMS.md.
//
// The C functions the PS2 scripts call that the 360's do not (or name differently). gd04's
// ui/natives_flow.cpp is compiled unchanged with addFlowNatives renamed to gd04_addFlowNatives
// (engine/CMakeLists.txt); this addFlowNatives runs it, then adds these. [C: the PS2 scripts' use;
// the answers are the port's, as gd04's are for the 360.]
#include "ui/natives_flow.h"

#include <SDL3/SDL_log.h>

#include <memory>

#include "data/qbkey.h"
#include "script/vm.h"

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
    SDL_Log("ps2: natives added (memory card, flow successor, PS2 loaders as stubs)");
}
