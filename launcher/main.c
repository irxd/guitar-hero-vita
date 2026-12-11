// SPDX-License-Identifier: LicenseRef-GDE-PolyForm-NC-1.0.0-plus-terms
// Guitar Dream Engine, https://github.com/mbracali/prj-gd-engine. See LICENSE and LICENSE-ADDITIONAL-TERMS.md.
//
// The launcher (a plain text list for now): the games in this package whose disc
// image is in their data folder; Cross starts one
// (sceAppMgrLoadExec, so it gets the whole process). A game's return_hook.c
// starts this program again. ux0:data/ghlauncher/start.txt (a game's id)
// starts that game too, for tests over the network.
#include <psp2/appmgr.h>
#include <psp2/ctrl.h>
#include <psp2/io/dirent.h>
#include <psp2/io/fcntl.h>
#include <psp2/io/stat.h>
#include <psp2/kernel/processmgr.h>
#include <psp2/kernel/sysmem.h>
#include <psp2/kernel/threadmgr.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>

#include "debugScreen.h"

#define DIR "ux0:data/ghlauncher/"
#define printf psvDebugScreenPrintf

typedef struct {
    const char *id, *name, *self, *data;
} Game;

// Every game in the package, then the ones shown: those with a disc image.
static const Game allGames[] = {
#include "games.h"  // written by tools/build-launcher.sh from games/*/game.conf
};
enum { kGames = sizeof allGames / sizeof *allGames };
static Game games[kGames];
static int nGames = 0;

static void logLine(const char* what, int value) {
    SceKernelFreeMemorySizeInfo m;
    memset(&m, 0, sizeof m);
    m.size = sizeof m;
    sceKernelGetFreeMemorySize(&m);
    char line[160];
    const int n = snprintf(line, sizeof line, "launcher: %s 0x%08x; free main %d KB, cdram %d KB, phycont %d KB\n", what,
                           (unsigned)value, m.size_user >> 10, m.size_cdram >> 10, m.size_phycont >> 10);
    const SceUID fd = sceIoOpen(DIR "log.txt", SCE_O_WRONLY | SCE_O_CREAT | SCE_O_APPEND, 0666);
    if (fd < 0) return;
    sceIoWrite(fd, line, (SceSize)n);
    sceIoClose(fd);
}

static int hasIso(const char* dir) {
    const SceUID d = sceIoDopen(dir);
    if (d < 0) return 0;
    SceIoDirent e;
    int found = 0;
    memset(&e, 0, sizeof e);
    while (!found && sceIoDread(d, &e) > 0) {
        const size_t n = strlen(e.d_name);
        found = n > 4 && SCE_S_ISREG(e.d_stat.st_mode) && strcasecmp(e.d_name + n - 4, ".iso") == 0;
    }
    sceIoDclose(d);
    return found;
}

static int startGame(const Game* g) {
    logLine(g->id, 0);
    const int r = sceAppMgrLoadExec(g->self, NULL, NULL);
    logLine("sceAppMgrLoadExec failed", r);
    return r;
}

// The game named in start.txt (deleted), or -1.
static int askedByFile(void) {
    const SceUID fd = sceIoOpen(DIR "start.txt", SCE_O_RDONLY, 0);
    if (fd < 0) return -1;
    char id[8] = {0};
    const int n = sceIoRead(fd, id, sizeof id - 1);
    sceIoClose(fd);
    if (n <= 0) return -1;  // still being uploaded
    sceIoRemove(DIR "start.txt");
    for (int i = 0; i < nGames; ++i)
        if (strncmp(id, games[i].id, strlen(games[i].id)) == 0) return i;
    return -1;
}

static void draw(int sel, int error) {
    printf("\e[2J\e[H\n\n   GAME LAUNCHER (test)\n\n");
    for (int i = 0; i < nGames; ++i) printf("   %s %s\n\n", i == sel ? ">" : " ", games[i].name);
    if (nGames)
        printf("\n   Up / Down: choose    Cross: start\n   In a game, hold L + R + Start + Select to come back here.\n");
    else {
        printf("   No game found. Copy your own disc image (.iso) to:\n\n");
        for (int i = 0; i < kGames; ++i) printf("     %-20s %s/\n", allGames[i].name, allGames[i].data);
        printf("\n   Cross: look again\n");
    }
    if (error) printf("\n   Could not start it: 0x%08x\n", (unsigned)error);
}

static void findGames(void) {
    nGames = 0;
    for (int i = 0; i < kGames; ++i)
        if (hasIso(allGames[i].data)) games[nGames++] = allGames[i];
    logLine("games with a disc image", nGames);
}

int main(void) {
    sceIoMkdir("ux0:data/ghlauncher", 0777);
    logLine("started", 0);
    psvDebugScreenInit();
    findGames();
    int sel = 0;
    unsigned before = ~0u;
    draw(sel, 0);
    for (int i = 0;; ++i) {
        SceCtrlData d;
        memset(&d, 0, sizeof d);
        sceCtrlReadBufferPositive(0, &d, 1);
        const unsigned pressed = d.buttons & ~before;
        before = d.buttons;
        if (!nGames && pressed & SCE_CTRL_CROSS) {
            findGames();
            draw(sel = 0, 0);
            continue;
        }
        if (nGames && pressed & (SCE_CTRL_UP | SCE_CTRL_DOWN)) {
            sel = (sel + (pressed & SCE_CTRL_DOWN ? 1 : nGames - 1)) % nGames;
            draw(sel, 0);
        }
        int go = nGames && pressed & SCE_CTRL_CROSS ? sel : -1;
        if (go < 0 && i % 60 == 0) go = askedByFile();
        if (go >= 0) draw(sel, startGame(&games[go]));
    }
}
