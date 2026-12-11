// SPDX-License-Identifier: LicenseRef-GDE-PolyForm-NC-1.0.0-plus-terms
// Guitar Dream Engine, https://github.com/mbracali/prj-gd-engine. See LICENSE and LICENSE-ADDITIONAL-TERMS.md.
// Modified for the GH3 PS2 reimplementation (gh3-vita) on 2026-12-09: PS2 paks (.pak.ps2 / .pab.ps2,
// little-endian, optional 160-byte path after an entry); find() falls back to the entry's path;
// .img members named by the header and the pak's loader script (LoadAsset desc).
#include "data/pak.h"
#include "data/ps2_materials.h"

#include <SDL3/SDL_log.h>
#include <SDL3/SDL_stdinc.h>
#include <SDL3/SDL_timer.h>

#include <algorithm>
#include <cctype>
#include <cstring>
#include <list>
#include <mutex>
#include <stdexcept>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "data/disc.h"
#include "data/qb.h"
#include "data/qbkey.h"
#include "script/bytecode.h"

// PS2 layout [C: tools/ps2/ps2lib.py, all 884 paks]: the 360's 32-byte entry
// with its 8 fields little-endian. When flags & 0x20, a 160-byte NUL-padded
// path follows the entry ("data/songs/slowride.mid.qb.ps2"; in some paks
// only its tail fits, "cripts\zone_sizes_ps2.qb.ps2"), so the next entry
// starts 192 bytes on. The offset counts from the entry's own start. On the
// PS2 the full name key is 0 in every entry; the short name key is set.

namespace {

uint32_t le32(const uint8_t* p) { return uint32_t(p[0]) | uint32_t(p[1]) << 8 | uint32_t(p[2]) << 16 | uint32_t(p[3]) << 24; }

constexpr uint32_t kLast = qbkey::key(".last");
constexpr uint32_t kLast2 = qbkey::key("last");

// The key of `name` from the key of `name + suffix`: qbkey's CRC-32 (no final XOR) run backwards
// over the suffix. A step is c' = T[(c ^ b) & 0xFF] ^ (c >> 8); the 256 table entries have distinct
// top bytes, so c''s top byte names the entry, and c = ((c' ^ T[i]) << 8) | (i ^ b).
constexpr uint32_t keyWithoutSuffix(uint32_t k, std::string_view suffix) {
    for (size_t s = suffix.size(); s-- > 0;) {
        uint32_t i = 0;
        while (i < 256 && (qbkey::detail::kTable[i] >> 24) != (k >> 24)) ++i;
        const uint8_t b = uint8_t(qbkey::detail::lower(suffix[s]));
        k = ((k ^ qbkey::detail::kTable[i]) << 8) | ((i ^ b) & 0xFF);
    }
    return k;
}
static_assert(keyWithoutSuffix(qbkey::key("pill_128.img.ps2"), ".img.ps2") == qbkey::key("pill_128"), "CRC run backwards");
static_assert(qbkey::key("pill_128.img.ps2") == 0x21984C93u && qbkey::key("pill_128") == 0x78E291E1u, "docs/ps2-textures.md keys");

// The 2D highway's art: gd04's 360 texture key (global_gfx.tex, gd04 docs/highway.md section 5) and
// the PS2 image of the same part in images/highway [I: matched by name and part; checked by eye].
// Colours in fret order: green, red, yellow, blue, orange.
struct HighwayArt {
    uint32_t key360;
    const char* ps2;
};
constexpr HighwayArt kHighwayArt[] = {
    // Gem2D / hammer
    {0x151EE874, "button_green01"}, {0x27DD8DC4, "button_red01"}, {0x39E35D20, "button_yellow01"},
    {0xC715D48D, "button_blue01"}, {0xA5A7F110, "button_orange01"},
    {0x59C6A636, "button_green_hammer01"}, {0xD51DD55E, "button_red_hammer01"}, {0x9E1B6D3E, "button_yellow_hammer01"},
    {0xD326251A, "button_blue01_hammer"}, {0x0243B96C, "button_orange_hammer01"},
    {0x6FB9F94E, "button_starpower01"}, {0x5BDA8E6A, "button_starpower_hammer01"},
    // Star2D / hammer
    {0xC2C8127D, "star_green_01"}, {0xBDB47035, "star_red_01"}, {0xCE93E0D6, "star_yellow_01"},
    {0xC76F7566, "star_blue_01"}, {0xE8D694D6, "star_orange_01"},
    {0x22E10D71, "star_green_hammer01"}, {0x5C5C9114, "star_red_hammer01"}, {0x76D89EA6, "star_yellow_hammer01"},
    {0xB695B723, "star_blue_hammer01"}, {0xEA804AF4, "star_orange_hammer01"},
    // BattleGEM / hammer
    {0x06485C80, "battlemode_shredder01g"}, {0xAE484472, "battlemode_shredder01r"}, {0xD9987563, "battlemode_shredder01y"},
    {0xCEA8D3F0, "battlemode_shredder01b"}, {0x36381741, "battlemode_shredder01o"},
    {0x4E605076, "battlemode_shredder01g_hammer"}, {0xDADBCA9A, "battlemode_shredder01r_hammer"},
    {0xAB496E94, "battlemode_shredder01y_hammer"}, {0xD6C32766, "battlemode_shredder01b_hammer"},
    {0x486C2688, "battlemode_shredder01o_hammer"},
    // Whammy2D
    {0xB47133C1, "whammybar_green"}, {0x6C97B6C6, "whammybar_red"}, {0xEC463E7A, "whammybar_yellow"},
    {0x037E6D2C, "whammybar_blue"}, {0xCA034A7A, "whammybar_orange"},
    {0xE78E1A35, "whammybar_starpower"}, {0x2A589F46, "whammybar_dead"},
    // fretbars, sidebar, star power glow, bolt, string
    {0xC1832175, "fretbar_large01"}, {0x9C77551B, "fretbar_med01"}, {0xBB0ED6C7, "fretbar_small01"},
    {0x7F2DACD6, "sidebar01"}, {0x72B4DF7E, "starpower_sidegrade"}, {0x9D12571C, "big_lighning01"}, {0x2ED9AC77, "string"},
    // the now bar: neck; per colour head (cap), lit head (capl), lip, mid2, down
    {0x90C16FBD, "nowbar_neck"},
    {0x42B576FB, "nowbar_green_cap01"}, {0x2A2FFBB4, "nowbar_red_cap01"}, {0x043BD094, "nowbar_yellow_cap01"},
    {0xC9901DA2, "nowbar_blue_cap01"}, {0x49DED95F, "nowbar_orange_cap01"},
    {0xDF92D29E, "nowbar_green_capl01"}, {0x39991412, "nowbar_red_capl01"}, {0x02D920F1, "nowbar_yellow_capl01"},
    {0xCDAE1EA5, "nowbar_blue_capl01"}, {0x0E22DEC0, "nowbar_orange_capl01"},
    {0xCABC5F5B, "nowbar_green_lip"}, {0x46C4F2B5, "nowbar_red_lip"}, {0x6A87F755, "nowbar_yellow_lip"},
    {0x7DCDB59B, "nowbar_blue_lip"}, {0x6AA1B221, "nowbar_orange_lip"},
    {0x8DA374D1, "nowbar_green_mid02"}, {0xE539F99E, "nowbar_red_mid02"}, {0xCB2DD2BE, "nowbar_yellow_mid02"},
    {0x06861F88, "nowbar_blue_mid02"}, {0x86C8DB75, "nowbar_orange_mid02"},
    {0x31966E14, "nowbar_green_down"}, {0x8EDDCCC9, "nowbar_red_down01"}, {0xB59DF82A, "nowbar_yellow_down01"},
    {0x7AEAC67E, "nowbar_blue_down01"}, {0xB966061B, "nowbar_orange_down01"},
    // hit flames, spark, whammy hold
    {0xA38B2820, "note_hit01"}, {0x9E700D1C, "note_hit01_blue"}, {0x44E7B154, "lil_spark"}, {0x736906DE, "whammy_hold_01"},
};
constexpr uint32_t kFlagPath = 0x20;
constexpr size_t kPathBytes = 160;

// The entry's path string, or empty.
std::string_view entryPath(const uint8_t* buf, size_t bufSize, const PakEntry& e) {
    if (!(e.flags & kFlagPath) || e.pos + 32 + kPathBytes > bufSize) return {};
    const char* s = reinterpret_cast<const char*>(buf + e.pos + 32);
    return std::string_view(s, strnlen(s, kPathBytes));
}

// Whether the entry's path names `key`: the key of the path as the game
// names files ('\', no ".ps2", no leading "data\") or of any of its
// '\'-separated tails ("songs\slowride.mid.qb", "slowride.mid.qb").
bool pathMatches(std::string_view path, uint32_t key) {
    if (path.empty()) return false;
    std::string p(path);
    for (char& c : p) c = c == '/' ? '\\' : char(std::tolower(static_cast<unsigned char>(c)));
    if (p.size() > 4 && p.compare(p.size() - 4, 4, ".ps2") == 0) p.resize(p.size() - 4);
    if (qbkey::key(p) == key) return true;
    for (size_t s = p.find('\\'); s != std::string::npos; s = p.find('\\', s + 1))
        if (qbkey::key(std::string_view(p).substr(s + 1)) == key) return true;
    return false;
}

// The images a pak's loader scripts (.sqb members) name: the image header's key,
// qbkey("<file>.img.ps2"), to the `desc` key of `LoadAsset {'<dir>\<file>.img' desc = <name>}`.
// The scripts' other lines (venue scripts, .tex / .skin / .ske loads) are not for 2D images.
std::unordered_map<uint32_t, uint32_t> loaderDescs(const std::string& pakName, const Bytes& buf, const std::vector<PakEntry>& entries) {
    static constexpr uint32_t kSqb = qbkey::key(".sqb"), kLoadAsset = qbkey::key("LoadAsset"), kDesc = qbkey::key("desc");
    std::unordered_map<uint32_t, uint32_t> out;
    for (const PakEntry& e : entries) {
        if (e.type != kSqb) continue;
        try {
            const qb::File f = qb::decode(buf.data() + e.dataOffset(), e.size);
            for (const qb::Section& s : f.sections) {
                if (s.value.type != qb::Type::Script || !s.value.script) continue;
                const std::vector<qs::Token> t = qs::tokenize(s.value.script->code.data(), s.value.script->code.size());
                for (size_t i = 0; i + 1 < t.size(); ++i) {
                    if (t[i].op != qs::kName || t[i].u != kLoadAsset || !t[i + 1].st) continue;
                    const qb::Struct& args = *t[i + 1].st;
                    const qb::Value* desc = args.find(kDesc);
                    if (!desc || (desc->type != qb::Type::Key && desc->type != qb::Type::KeyPtr)) continue;
                    for (const qb::Item& it : args.items) {
                        if (it.name || it.value.type != qb::Type::String) continue;
                        std::string_view path = it.value.str;
                        const size_t slash = path.find_last_of("\\/");
                        if (slash != std::string_view::npos) path.remove_prefix(slash + 1);
                        if (path.size() > 4 && qbkey::key(path.substr(path.size() - 4)) == qbkey::key(".img"))
                            out[qbkey::key(std::string(path) + ".ps2")] = desc->key;
                        break;
                    }
                }
            }
        } catch (const std::exception& ex) {
            SDL_Log("pak %s: loader script: %s", pakName.c_str(), ex.what());
        }
    }
    return out;
}

}  // namespace

std::shared_ptr<const Pak> Pak::shared(const Disc& disc, const std::string& pakPath) {
    static std::mutex mutex;
    static std::list<std::pair<std::string, std::shared_ptr<const Pak>>> cache;  // most recent first
    static const Disc* cacheDisc = nullptr;
    // The disc's names match in any case and with either slash: one entry for all.
    std::string key = pakPath;
    for (char& c : key) c = c == '\\' ? '/' : char(std::tolower(static_cast<unsigned char>(c)));
    auto find = [&]() -> std::shared_ptr<const Pak> {
        if (cacheDisc != &disc) cache.clear(), cacheDisc = &disc;
        for (auto it = cache.begin(); it != cache.end(); ++it)
            if (it->first == key) {
                cache.splice(cache.begin(), cache, it);
                return cache.front().second;
            }
        return nullptr;
    };
    {
        std::lock_guard<std::mutex> lock(mutex);
        if (auto hit = find()) return hit;
    }
    // Read without the lock (as upstream): two readers of one pak keep the first one cached.
    auto pak = std::make_shared<const Pak>(load(disc, pakPath));
    std::lock_guard<std::mutex> lock(mutex);
    if (auto hit = find()) return hit;
    cache.emplace_front(key, pak);
    constexpr size_t kBudget = size_t(32) << 20;  // the PS2's paks are small (the largest is a few MB)
    size_t used = 0;
    for (auto it = cache.begin(); it != cache.end();) {
        const bool pinned = it->first == "zones/global/global.pak.ps2";
        used += pinned ? 0 : it->second->bytes();
        if (!pinned && it != cache.begin() && used > kBudget) it = cache.erase(it);
        else ++it;
    }
    return pak;
}

Pak Pak::load(const Disc& disc, const std::string& pakPath) {
    struct Timer {
        const std::string& p;
        uint64_t t0 = SDL_GetTicksNS();
        ~Timer() {
            static const bool on = [] { const char* v = SDL_getenv("GD04_FRAMELOG"); return v && *v && *v != '0'; }();
            if (const double ms = double(SDL_GetTicksNS() - t0) / 1e6; on && ms > 20) SDL_Log("pak: %s read in %.0f ms", p.c_str(), ms);
        }
    } timer{pakPath};
    Bytes header = disc.read(pakPath);
    const size_t headerSize = header.size();
    // The companion data file: "x.pak.ps2" -> "x.pab.ps2" (also for gd04's "x.pak.xen" names).
    if (pakPath.size() > 8) {
        std::string tail = pakPath.substr(pakPath.size() - 8);
        for (char& c : tail) c = char(std::tolower(static_cast<unsigned char>(c)));
        if (tail == ".pak.ps2" || tail == ".pak.xen") {
            std::string pab = pakPath.substr(0, pakPath.size() - 8) + ".pab" + pakPath.substr(pakPath.size() - 4);
            if (disc.exists(pab)) {
                Bytes data = disc.read(pab);
                header.insert(header.end(), data.begin(), data.end());
            }
        }
    }
    Pak p = fromBytes(std::move(header), headerSize, pakPath);
    // The PS2's 2D highway art is loose (images/highway/*.img.ps2) where the 360 has it in the global
    // zone's global_gfx.tex: added to the global zone pak as .img members under the 360 keys gd04's
    // highway asks for (kHighwayArt).
    std::string lower = pakPath;
    for (char& c : lower) c = char(std::tolower(static_cast<unsigned char>(c)));
    if (lower.size() >= 15 && lower.compare(lower.size() - 15, 15, "/global.pak.xen") == 0) {
        static constexpr uint32_t kImg = qbkey::key(".img");
        int added = 0, missing = 0;
        for (const HighwayArt& a : kHighwayArt) {
            const std::string path = std::string("images/highway/") + a.ps2 + ".img.ps2";
            if (!disc.exists(path)) {
                ++missing;
                continue;
            }
            const Bytes img = disc.read(path);
            PakEntry e;
            e.type = kImg;
            e.offset = uint32_t(p.buf_.size());  // pos 0: dataOffset() = offset
            e.size = uint32_t(img.size());
            e.fullName = a.key360;
            e.name = qbkey::key(a.ps2);
            p.buf_.insert(p.buf_.end(), img.begin(), img.end());
            p.entries_.push_back(e);
            ++added;
        }
        SDL_Log("pak: %s: %d PS2 highway images added under gd04's keys (%d missing)", pakPath.c_str(), added, missing);
    }
    // A guitarist's pak (pak/models/guitarists/<name>_<n>[_color<k>]) holds that guitarist's highway
    // image (highway_<x>_fm_01, one per pak) [C: all 82 guitarist paks]. gd04 finds the highway through
    // the 360 skin's material sys_<name>_1_highway_sys_<name>_1_highway, <name> being the musician
    // profile's, which is the pak's name [C: PS2 musician_profiles]. The link is added as our own
    // material member (data/ps2_materials.h), read by data/scene.cpp.
    {
        static constexpr uint32_t kImg = qbkey::key(".img");
        static const std::vector<uint32_t> kHighwayImages = [] {
            std::vector<uint32_t> v;
            for (const char* n : {"axel", "casey", "devil", "fowlvis", "izzy", "johnny", "judy", "lars", "midori", "robot", "slash",
                                  "tomm", "tutorial", "xavier"})
                v.push_back(qbkey::key(std::string("highway_") + n + "_fm_01"));
            return v;
        }();
        uint32_t highway = 0;
        for (const PakEntry& e : p.entries_)
            if (e.type == kImg && std::find(kHighwayImages.begin(), kHighwayImages.end(), e.fullName) != kHighwayImages.end()) highway = e.fullName;
        if (highway) {
            // The pak's file name without folders, ".pak.*", "_color<k>" and "_<n>".
            std::string stem = lower.substr(lower.find_last_of("/\\") + 1);
            stem = stem.substr(0, stem.find('.'));
            if (size_t c = stem.find("_color"); c != std::string::npos) stem.resize(c);
            if (size_t u = stem.find_last_of('_'); u != std::string::npos && u + 1 < stem.size() &&
                                                     stem.find_first_not_of("0123456789", u + 1) == std::string::npos)
                stem.resize(u);
            const uint32_t material = qbkey::key("sys_" + stem + "_1_highway_sys_" + stem + "_1_highway");
            PakEntry e;
            e.type = qbkey::key(".scn");
            e.offset = uint32_t(p.buf_.size());  // pos 0: dataOffset() = offset
            e.size = 8 + 4 + 8;
            const uint8_t* m = reinterpret_cast<const uint8_t*>(ps2mat::kMagic);
            p.buf_.insert(p.buf_.end(), m, m + 8);
            for (uint32_t w : {1u, material, highway})
                for (int b = 0; b < 4; ++b) p.buf_.push_back(uint8_t(w >> (8 * b)));
            p.entries_.push_back(e);
        }
    }
    return p;
}

Pak Pak::fromBytes(Bytes buffer, size_t headerSize, std::string name) {
    Pak p;
    p.name_ = std::move(name);
    p.buf_ = std::move(buffer);
    if (headerSize > p.buf_.size()) headerSize = p.buf_.size();
    // 180 song _gfx / _sfx paks are 47-byte text stubs (two backslashes, then "Dummy file -
    // just here to fix dependencies.") [C: data]: say so instead of reporting a broken entry.
    static constexpr char kDummy[] = "\\\\Dummy file";
    if (p.buf_.size() >= sizeof kDummy - 1 && std::memcmp(p.buf_.data(), kDummy, sizeof kDummy - 1) == 0)
        throw std::runtime_error(p.name_ + ": a dummy file, not a pak");
    size_t pos = 0;
    while (pos + 32 <= headerSize) {
        const uint8_t* e = p.buf_.data() + pos;
        PakEntry en;
        en.type = le32(e);
        if (en.type == kLast || en.type == kLast2) {
            p.ended_ = true;
            break;
        }
        en.offset = le32(e + 4);
        en.size = le32(e + 8);
        en.pakName = le32(e + 12);
        en.fullName = le32(e + 16);
        en.name = le32(e + 20);
        en.parent = le32(e + 24);
        en.flags = le32(e + 28);
        en.pos = pos;
        if (en.dataOffset() + en.size > p.buf_.size())
            throw std::runtime_error(p.name_ + ": entry " + std::to_string(p.entries_.size()) + " lies outside the data");
        p.entries_.push_back(en);
        pos += (en.flags & kFlagPath) ? 32 + kPathBytes : 32;
    }
    if (!p.ended_) throw std::runtime_error(p.name_ + ": no .last entry");
    // PS2 .img members have no names either; the image header's word at 0x04 is
    // qbkey("<name>.img.ps2") (docs/ps2-textures.md). gd04's texture cache keys an .img by its
    // fullName and short name, and the scripts ask for qbkey("<name>"): set both from the header.
    // A pak's loader script names its images for the menus: a .sqb member holding
    //   LoadAsset {'images\menuscreens\main_menu\menu_main_bg.img' desc = GH3_Main_Menu_BG}
    // per image [C: 573 of 884 paks have one; 2,130 images are named so, 879 of them with a name
    // other than the file's]. The full name is the file's, the short name the desc's.
    const std::unordered_map<uint32_t, uint32_t> descs = loaderDescs(p.name_, p.buf_, p.entries_);
    static constexpr uint32_t kImg = qbkey::key(".img");
    for (PakEntry& e : p.entries_) {
        if (e.type != kImg || e.fullName || e.name || e.size < 8) continue;
        const uint32_t key = le32(p.buf_.data() + e.dataOffset() + 4);
        e.fullName = keyWithoutSuffix(key, ".img.ps2");
        const auto d = descs.find(key);
        e.name = d != descs.end() ? d->second : e.fullName;
    }
    // PS2 fonts are ".fnc" members keyed only by pakName (docs/ps2-fonts.md). gd04's UI looks for
    // ".fnt" members by fullName, so present them that way. The PS2 scripts fall back to text_a4
    // (`missing_font`), and gd04 falls back to text_a1, which the PS2 disc lacks: text_a1 is
    // added as a second name for text_a4.
    static constexpr uint32_t kFnc = qbkey::key(".fnc"), kFnt = qbkey::key(".fnt");
    // The same for the button glyphs: the PS2 scripts' gh3_button_font is `buttonsxenon` (the
    // 360's name, kept in guitar_menu.qb) and gd04 draws "\b<n>" from buttonsxenon, but the PS2's
    // button font is buttonsps2, whose button map matches the scripts' codes (\b4..\b8 frets, \ba
    // start, \bb strum) [C: PS2 scripts add_user_control_helper, docs/ps2-fonts.md].
    static constexpr struct {
        uint32_t has, alias;
    } kFontAliases[] = {{qbkey::key("text_a4"), qbkey::key("text_a1")}, {qbkey::key("buttonsps2"), qbkey::key("buttonsxenon")}};
    for (PakEntry& e : p.entries_) {
        if (e.type != kFnc) continue;
        e.type = kFnt;
        if (!e.fullName) e.fullName = e.pakName;
    }
    for (const auto& a : kFontAliases) {
        const auto has = [&](uint32_t k) {
            return std::find_if(p.entries_.begin(), p.entries_.end(), [&](const PakEntry& e) { return e.type == kFnt && e.fullName == k; });
        };
        const auto src = has(a.has);
        if (src == p.entries_.end() || has(a.alias) != p.entries_.end()) continue;
        PakEntry alias = *src;
        alias.fullName = alias.pakName = a.alias;
        p.entries_.push_back(alias);
    }
    // A song pak's QB files (songs\<id>.mid.qb: the chart, markers and event arrays, and
    // <id>_song_scripts.qb) have pak type .mqb on the PS2, .qb on the 360. gd04 loads a song
    // pak's .qb into the globals (load_songqpak's LoadPak, the song's start) and reads the band's
    // events from them, so they are presented as .qb [C: all 90 song paks].
    static constexpr uint32_t kMqb = qbkey::key(".mqb"), kQb = qbkey::key(".qb");
    for (PakEntry& e : p.entries_)
        if (e.type == kMqb) e.type = kQb;
    return p;
}

const PakEntry* Pak::find(uint32_t key) const {
    for (const PakEntry& e : entries_)
        if (e.fullName && e.fullName == key) return &e;
    for (const PakEntry& e : entries_)
        if (e.name == key) return &e;
    for (const PakEntry& e : entries_)
        if (!e.fullName && pathMatches(entryPath(buf_.data(), buf_.size(), e), key)) return &e;
    return nullptr;
}

const PakEntry* Pak::findType(uint32_t key, uint32_t type) const {
    for (const PakEntry& e : entries_)
        if (e.type == type && ((e.fullName && e.fullName == key) || e.name == key)) return &e;
    for (const PakEntry& e : entries_)
        if (e.type == type && !e.fullName && pathMatches(entryPath(buf_.data(), buf_.size(), e), key)) return &e;
    return nullptr;
}
