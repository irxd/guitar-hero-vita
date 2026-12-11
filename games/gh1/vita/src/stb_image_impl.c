// SPDX-License-Identifier: LicenseRef-GDE-PolyForm-NC-1.0.0-plus-terms
// Guitar Dream Engine, https://github.com/mbracali/prj-gd-engine. See LICENSE and LICENSE-ADDITIONAL-TERMS.md.
//
// PS Vita: stb_image's implementation (public domain / MIT; upstream's copy in
// gd-engine-core/third_party/stb), PNG and JPEG only, in a library of its own
// so its warnings stay off (song_video.cpp reads Clone Hero background images).
#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#define STBI_ONLY_JPEG
#define STBI_NO_STDIO
#if defined(__ARM_NEON) || defined(__ARM_NEON__)
#define STBI_NEON  // NEON JPEG IDCT and colour conversion (stb_image only uses it when asked)
#endif
#include "stb_image.h"
