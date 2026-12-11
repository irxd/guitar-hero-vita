// SPDX-License-Identifier: LicenseRef-GDE-PolyForm-NC-1.0.0-plus-terms
// Guitar Dream Engine, https://github.com/mbracali/prj-gd-engine. See LICENSE and LICENSE-ADDITIONAL-TERMS.md.
// Modified for the GH3 PS2 reimplementation (gh3-vita) on 2026-12-09: Vita build. The Vita has no MIDI input
// (gd04 reads MIDI drum kits and keyboards through RtMidi): no ports, nothing to take.
#include "input/midi_in.h"

struct MidiIn::Impl {};

MidiIn::MidiIn() : impl_(std::make_unique<Impl>()) {}
MidiIn::~MidiIn() = default;
bool MidiIn::available() const { return false; }
std::string MidiIn::backend() const { return "none (PS Vita)"; }
void MidiIn::refresh() {}
std::vector<std::string> MidiIn::ports() const { return {}; }
std::vector<MidiIn::Event> MidiIn::take() { return {}; }
