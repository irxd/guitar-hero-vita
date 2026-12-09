// SPDX-License-Identifier: LicenseRef-GDE-PolyForm-NC-1.0.0-plus-terms
// Guitar Dream Engine, https://github.com/mbracali/prj-gd-engine. See LICENSE and LICENSE-ADDITIONAL-TERMS.md.
// Modified for the GH3 PS2 reimplementation (gh3-vita) on 2026-12-09: Vita build. Files are read through
// sceIo, wrapped as an SDL_IOStream (VitaSDK newlib's off_t is 32-bit, so fseeko stops at 2 GB); CHD
// images (gd-engine-core) are not in the Vita build.
#include "data/random_file.h"

#include <SDL3/SDL.h>
#include <psp2/io/fcntl.h>

#include <stdexcept>

namespace {

struct SceFile {
    SceUID fd = -1;
    Sint64 size = 0;
};

Sint64 sceSize(void* user) { return static_cast<SceFile*>(user)->size; }

Sint64 sceSeek(void* user, Sint64 offset, SDL_IOWhence whence) {
    const int w = whence == SDL_IO_SEEK_SET ? SCE_SEEK_SET : whence == SDL_IO_SEEK_CUR ? SCE_SEEK_CUR : SCE_SEEK_END;
    const SceOff r = sceIoLseek(static_cast<SceFile*>(user)->fd, SceOff(offset), w);
    return r < 0 ? -1 : Sint64(r);
}

size_t sceRead(void* user, void* ptr, size_t size, SDL_IOStatus* status) {
    const int n = sceIoRead(static_cast<SceFile*>(user)->fd, ptr, SceSize(size));
    if (n < 0) {
        *status = SDL_IO_STATUS_ERROR;
        return 0;
    }
    if (size_t(n) < size) *status = SDL_IO_STATUS_EOF;
    return size_t(n);
}

bool sceClose(void* user) {
    auto* f = static_cast<SceFile*>(user);
    sceIoClose(f->fd);
    delete f;
    return true;
}

}  // namespace

std::unique_ptr<RandomFile> RandomFile::open(const std::string& path) {
    const SceUID fd = sceIoOpen(path.c_str(), SCE_O_RDONLY, 0);
    if (fd < 0) return nullptr;
    auto* f = new SceFile{fd, 0};
    const SceOff end = sceIoLseek(fd, 0, SCE_SEEK_END);
    f->size = end < 0 ? 0 : Sint64(end);
    SDL_IOStreamInterface iface;
    SDL_INIT_INTERFACE(&iface);
    iface.size = sceSize;
    iface.seek = sceSeek;
    iface.read = sceRead;
    iface.close = sceClose;
    SDL_IOStream* io = SDL_OpenIO(&iface, f);
    if (!io) {
        sceClose(f);
        return nullptr;
    }
    std::unique_ptr<RandomFile> r(new RandomFile(nullptr, uint64_t(f->size)));
    r->io_ = io;
    return r;
}

RandomFile::~RandomFile() {
    if (io_) SDL_CloseIO(io_);
}

void RandomFile::read(uint64_t offset, void* dst, size_t size) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!io_ || offset + size > size_ || SDL_SeekIO(io_, Sint64(offset), SDL_IO_SEEK_SET) < 0) throw std::runtime_error("read beyond end of file");
    size_t got = 0;
    while (got < size) {
        const size_t n = SDL_ReadIO(io_, static_cast<char*>(dst) + got, size - got);
        if (n == 0) throw std::runtime_error("read beyond end of file");
        got += n;
    }
}
