// SPDX-License-Identifier: LicenseRef-GDE-PolyForm-NC-1.0.0-plus-terms
// Guitar Dream Engine, https://github.com/mbracali/prj-gd-engine. See LICENSE and LICENSE-ADDITIONAL-TERMS.md.
//
// Phase P1's own highway and HUD, drawn with SDL's 2D renderer at the Vita's 960x544 (no disc art
// yet: Phase P2 brings GH3's gems, highway texture and HUD from the PS2 disc).
#pragma once

struct SDL_Renderer;
class Session;

void drawHighway(SDL_Renderer* r, const Session& s);
void drawHud(SDL_Renderer* r, const Session& s);
void drawText(SDL_Renderer* r, float x, float y, float scale, const char* text, unsigned rgba = 0xffffffff);
