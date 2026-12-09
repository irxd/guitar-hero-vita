// SPDX-License-Identifier: LicenseRef-GDE-PolyForm-NC-1.0.0-plus-terms
// Guitar Dream Engine, https://github.com/mbracali/prj-gd-engine. See LICENSE and LICENSE-ADDITIONAL-TERMS.md.
//
// PS Vita input settings shared by the Vita copies of gd04's files.
#pragma once

namespace vita {

// Enhanced > Controls > Button Layout (1, 2 or 3; anything else is 1): the joypad's default frets
// (vita/gd04/input/input.cpp). Set by the Enhanced store (vita/gd04/ui/port_settings.cpp) when it
// loads and when the setting changes; bindings changed on the Gamepads screen still win.
void setButtonLayout(int layout);

}  // namespace vita
