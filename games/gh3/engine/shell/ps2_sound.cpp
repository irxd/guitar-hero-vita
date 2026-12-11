// SPDX-License-Identifier: LicenseRef-GDE-PolyForm-NC-1.0.0-plus-terms
// Guitar Dream Engine, https://github.com/mbracali/prj-gd-engine. See LICENSE and LICENSE-ADDITIONAL-TERMS.md.
//
// The PS2 scripts' sound calls. gd04's ui/natives_sound.cpp and ui/song_preview.cpp are compiled
// unchanged with their entry points renamed (engine/CMakeLists.txt); the wrappers here run them,
// then add what the PS2 scripts call [C: PS2 scripts init_sfx_wad_header, Menu_Music_On,
// Menu_music_Checking, PreloadRandomMenuSong, setlist_songpreview_monitor]:
//   - AddSfxHeader {Name samplerate stereo start length}: a sound of SOUNDS/SFX.WAD (558 of them);
//   - streams: PreloadSoundStream filename = 'OTHER\MENMUSIC\MENPAINT' (STREAMS/<filename>.ISF,
//     the menu music) and PreLoadChecksumStream <song> (MUSIC/<X>/<key>.ISF, the setlist preview)
//     give a unique_id; StartPreLoadedStream, IsSoundStreamPlaying and StopSoundStream take it.
// The streams play through Sfx::playStream (decoded as they play), on the busses the 360's sound
// events use: Music_FrontEnd (Menu_Music_SE_struct) and Music_Setlist (the 360's preview).
#include "ui/natives_sound.h"
#include "ui/song_preview.h"

#include <SDL3/SDL_log.h>

#include <algorithm>
#include <cstdio>
#include <map>
#include <memory>
#include <string>

#include "audio/sfx.h"
#include "data/disc.h"
#include "data/qbkey.h"
#include "script/vm.h"

void gd04_addSoundNatives(qs::Vm& vm, Sfx& sfx, const Disc& disc);
void gd04_addSongPreviewNatives(qs::Vm& vm, FrontEnd& fe, Mixer& mixer, const Disc& disc);
void addPs2UiNatives(qs::Vm& vm, FrontEnd& fe);  // ps2_natives.cpp

namespace {

uint32_t K(const char* s) { return qbkey::key(s); }

const qb::Value* firstUnnamed(const qb::Struct& p) {
    for (const qb::Item& it : p.items)
        if (it.name == 0) return &it.value;
    return nullptr;
}

void setLocal(qs::ScriptRun& run, const char* name, qb::Value v) {
    if (run.frames.empty()) return;
    if (!run.frames.back().locals) run.frames.back().locals = std::make_shared<qb::Struct>();
    qs::Vm::set(*run.frames.back().locals, K(name), std::move(v));
}

// An integer parameter read exactly (a float would round the WAD offsets past 16 MB).
uint64_t integer(const qb::Value* v) {
    if (!v) return 0;
    return v->type == qb::Type::Int ? uint64_t(uint32_t(v->i)) : uint64_t(std::max(0.0f, v->number()));
}

bool truthy(const qb::Value* v) {
    if (!v) return false;
    if (v->type == qb::Type::Key || v->type == qb::Type::KeyPtr) return v->key == K("true");
    return v->number() != 0;
}

// A preloaded stream: its file, level and buss; its voice once started.
struct Stream {
    std::string path;
    float volume = 1;
    uint32_t buss = 0;
    uint32_t voice = 0;
};

struct Streams {
    Sfx* sfx = nullptr;
    const Disc* disc = nullptr;
    std::map<int32_t, Stream> byId;
    int32_t nextId = 0x7000;  // apart from gd04's song preview ids (0x5000 on)

    Stream* find(const qb::Value* id) {
        if (!id) return nullptr;
        auto it = byId.find(int32_t(id->number()));
        return it == byId.end() ? nullptr : &it->second;
    }
    int32_t add(std::string path, float volume, uint32_t buss) {
        const int32_t id = nextId++;
        byId[id] = Stream{std::move(path), volume, buss, 0};
        return id;
    }
};

Streams& streams() {
    static Streams s;
    return s;
}

// StartPreLoadedStream <id>: a stream of ours starts; any other id goes on to `prev` (gd04's
// StartPreloadedStream, the practice section preview: the same key).
qs::Native startNative(qs::Native prev) {
    return [prev](qs::Vm& v, qs::ScriptRun& run, qb::Struct& p) {
        Streams& st = streams();
        Stream* s = st.find(firstUnnamed(p));
        if (!s) return prev ? prev(v, run, p) : false;
        if (!s->voice && st.sfx && st.disc) s->voice = st.sfx->playStream(*st.disc, s->path, s->volume, s->buss);
        return s->voice != 0;
    };
}

}  // namespace

void addSoundNatives(qs::Vm& vm, Sfx& sfx, const Disc& disc) {
    gd04_addSoundNatives(vm, sfx, disc);
    using qs::ScriptRun;
    using qs::Vm;
    Streams& st = streams();
    st.sfx = &sfx, st.disc = &disc;

    vm.addNative("AddSfxHeader", [&sfx, &disc](Vm&, ScriptRun&, qb::Struct& p) {
        const qb::Value* name = Vm::param(p, K("Name"));
        if (!name) return false;
        sfx.addWad(disc, name->key, int(Vm::number(Vm::param(p, K("samplerate")), 11025)), truthy(Vm::param(p, K("stereo"))),
                   integer(Vm::param(p, K("start"))), uint32_t(integer(Vm::param(p, K("length")))));
        return true;
    });

    // PreloadSoundStream filename = 'OTHER\MENMUSIC\MENPAINT' samplerate = 22050 stereo = true
    // menumusic -> unique_id.
    vm.addNative("PreloadSoundStream", [](Vm& v, ScriptRun& run, qb::Struct& p) {
        const qb::Value* f = Vm::param(p, K("filename"));
        if (!f || f->str.empty()) return false;
        const std::string path = "STREAMS/" + f->str + ".ISF";
        if (!streams().disc->exists(path)) {
            v.logOnce("PreloadSoundStream: no " + path);
            return false;
        }
        const uint32_t buss = Vm::flag(p, K("menumusic")) ? K("Music_FrontEnd") : K("default");
        setLocal(run, "unique_id", Vm::makeInt(streams().add(path, 1.0f, buss)));
        return true;
    });
    // PreLoadChecksumStream <song> samplerate = 33075 stereo = true vol -> unique_id: the song's
    // preview, MUSIC/<first hex digit>/<key>.ISF (docs/ps2-survey.md). The practice speeds'
    // streams (practice = true: the pre-slowed MUSIC/<speed>/*.MSV) are not played yet.
    vm.addNative("PreLoadChecksumStream", [](Vm& v, ScriptRun& run, qb::Struct& p) {
        if (Vm::flag(p, K("practice")) || truthy(Vm::param(p, K("practice")))) {
            v.logOnce("PreLoadChecksumStream: practice-speed streams not played yet");
            return false;
        }
        const qb::Value* song = firstUnnamed(p);
        if (!song || (song->type != qb::Type::Key && song->type != qb::Type::KeyPtr)) return false;
        char name[16];
        std::snprintf(name, sizeof name, "%08X", unsigned(song->key));
        const std::string path = std::string("MUSIC/") + name[0] + "/" + name + ".ISF";
        if (!streams().disc->exists(path)) {
            v.logOnce("PreLoadChecksumStream: no " + path + " (" + qbkey::name(song->key) + ")");
            return false;
        }
        // `vol` (Preview_Master_Volume: the band volume setting / 11) is left out: Music_Setlist
        // is under User_Band, which the same setting turns down (menu_audio_settings_update_band_volume).
        setLocal(run, "unique_id", Vm::makeInt(streams().add(path, 1.0f, K("Music_Setlist"))));
        return true;
    });
    // SongLoadFSB song_prefix = p: the PS2's practice section preview (preload_song) asks whether
    // the song's audio is there (MUSIC/<X>/<key>.IMF); false runs DownloadContentLost. Nothing
    // is loaded ahead: the preview's stream reads the IMF as it plays.
    vm.addNative("SongLoadFSB", [](Vm& v, ScriptRun&, qb::Struct& p) {
        const qb::Value* pre = Vm::param(p, K("song_prefix"));
        if (!pre) return false;
        const std::string name = pre->type == qb::Type::String || pre->type == qb::Type::WString ? pre->str : qbkey::name(pre->key);
        char key[16];
        std::snprintf(key, sizeof key, "%08X", unsigned(qbkey::key(name)));
        const std::string path = std::string("MUSIC/") + key[0] + "/" + key + ".IMF";
        if (streams().disc->exists(path)) return true;
        v.logOnce("SongLoadFSB: no " + path + " (" + name + ")");
        return false;
    });
    // SetMenuMusicVolume vol (0..11): the PS2 sets its menu stream's level; here the menu music
    // plays on Music_FrontEnd, under User_Band, which the same script sets from the same value.
    vm.addNative("SetMenuMusicVolume", [](Vm&, ScriptRun&, qb::Struct&) { return true; });
    vm.addNative("StartPreLoadedStream", startNative(vm.native(K("StartPreLoadedStream"))));
    vm.addNative("IsSoundStreamPlaying", [](Vm&, ScriptRun&, qb::Struct& p) {
        Stream* s = streams().find(firstUnnamed(p));
        return s && s->voice && streams().sfx->playing(s->voice);
    });
    // StopSoundStream unique_id: a stream of ours stops. An id of gd04's practice preview (its
    // streams count from 0x5000, ours from 0x7000) stops the preview: once a slower practice
    // speed is set, the PS2's end_song stops only player 1's stream this way, which at that
    // speed is its one stream [C: PS2 script end_song].
    vm.addNative("StopSoundStream", [](Vm& v, ScriptRun& run, qb::Struct& p) {
        const qb::Value* id = Vm::param(p, K("unique_id"));
        if (!id) id = firstUnnamed(p);
        if (Stream* s = streams().find(id)) {
            if (s->voice) streams().sfx->stop(s->voice);
            streams().byId.erase(int32_t(id->number()));
        } else if (qs::Native stop = v.native(K("StopStream")); stop && id && id->number() >= 0x5000 && id->number() < 0x7000) {
            qb::Struct all;  // no unique_id and no name: every stream (StopAudioStreams)
            stop(v, run, all);
        }
        return true;
    });
    // Menu_music_Checking, while a menu song plays: LoadMoreMenuMusic false would preload the next
    // song ahead and MenuMusicPreloaded true start it. The port reads its streams as they play, so
    // there is nothing to load ahead: the song plays out, Menu_Music_On stops it, waits a second
    // and preloads the next (the scripts' own path when a song ends).
    vm.addNative("LoadMoreMenuMusic", [](Vm&, ScriptRun&, qb::Struct&) { return true; });
    vm.addNative("MenuMusicPreloaded", [](Vm&, ScriptRun&, qb::Struct&) { return false; });
    // EnableMenuMusic [disable]: whether the menu music may play (false makes Menu_Music_On turn
    // it off again); always yes.
    vm.addNative("EnableMenuMusic", [](Vm&, ScriptRun&, qb::Struct&) { return true; });
    // GetRandomArrayElement <array> -> element, index (PreloadRandomMenuSong).
    vm.addNative("GetRandomArrayElement", [](Vm& v, ScriptRun& run, qb::Struct& p) {
        const qb::Value* a = firstUnnamed(p);
        if (a && (a->type == qb::Type::Key || a->type == qb::Type::KeyPtr)) a = v.global(a->key);
        if (!a || a->type != qb::Type::Array || !a->arr || a->arr->values.empty()) return false;
        const size_t i = size_t(v.rng()() % a->arr->values.size());
        setLocal(run, "element", a->arr->values[i]);
        setLocal(run, "index", Vm::makeInt(int32_t(i)));
        return true;
    });
    SDL_Log("ps2: sound natives added (SFX.WAD headers, menu music and preview streams)");
}

void addSongPreviewNatives(qs::Vm& vm, FrontEnd& fe, Mixer& mixer, const Disc& disc) {
    gd04_addSongPreviewNatives(vm, fe, mixer, disc);
    addPs2UiNatives(vm, fe);  // here because this one is given the front end
    // gd04's StartPreloadedStream replaced ours (one key): ours again, with gd04's behind it.
    // The PS2's begin_song starts the preloaded streams (startpreloadpaused_song) and has no
    // PauseSound pause = 0 after it as the 360's has, so a stream gd04's preview started is also
    // unpaused here (its PauseSound passes over any id but the preview's song stream)
    // [C: PS2 scripts begin_song, startpreloadpaused_song].
    qs::Native gd04Start = vm.native(K("StartPreLoadedStream"));
    qs::Native pause = vm.native(K("PauseSound"));
    qs::Native start = [gd04Start, pause](qs::Vm& v, qs::ScriptRun& run, qb::Struct& p) {
        const bool ok = gd04Start ? gd04Start(v, run, p) : true;
        if (const qb::Value* id = firstUnnamed(p); id && pause) {
            qb::Struct q;
            qs::Vm::set(q, K("unique_id"), qs::Vm::makeInt(int32_t(id->number())));
            qs::Vm::set(q, K("pause"), qs::Vm::makeInt(0));
            pause(v, run, q);
        }
        return ok;
    };
    vm.addNative("StartPreLoadedStream", startNative(start));
}
