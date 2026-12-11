// SPDX-License-Identifier: LicenseRef-GDE-PolyForm-NC-1.0.0-plus-terms
// Guitar Dream Engine, https://github.com/mbracali/prj-gd-engine. See LICENSE and LICENSE-ADDITIONAL-TERMS.md.
//
// Linked into each game of the launcher package (tools/build-launcher.sh), with
// -Wl,--wrap=sceKernelExitProcess. Leaving the game starts the launcher
// (app0:eboot.bin) again instead of ending the app. Besides the game's own
// exit: L + R + Start + Select held for a second, or a file
// ux0:data/ghlauncher/return (for tests over the network).
#include <psp2/appmgr.h>
#include <psp2/ctrl.h>
#include <psp2/io/fcntl.h>
#include <psp2/io/stat.h>
#include <psp2/kernel/processmgr.h>
#include <psp2/kernel/sysmem.h>
#include <psp2/kernel/threadmgr.h>
#include <stdio.h>
#include <string.h>

#ifndef GAME_NAME
#define GAME_NAME "game"
#endif
#define DIR "ux0:data/ghlauncher/"

static void logLine(const char* what, int value) {
    SceKernelFreeMemorySizeInfo m;
    memset(&m, 0, sizeof m);
    m.size = sizeof m;
    sceKernelGetFreeMemorySize(&m);
    char line[160];
    const int n = snprintf(line, sizeof line, "%s: %s 0x%08x; free main %d KB, cdram %d KB, phycont %d KB\n", GAME_NAME, what,
                           (unsigned)value, m.size_user >> 10, m.size_cdram >> 10, m.size_phycont >> 10);
    const SceUID fd = sceIoOpen(DIR "log.txt", SCE_O_WRONLY | SCE_O_CREAT | SCE_O_APPEND, 0666);
    if (fd < 0) return;
    sceIoWrite(fd, line, (SceSize)n);
    sceIoClose(fd);
}

int __real_sceKernelExitProcess(int code);

int __wrap_sceKernelExitProcess(int code) {
    logLine("exit, starting the launcher; exit code", code);
    const int r = sceAppMgrLoadExec("app0:eboot.bin", NULL, NULL);
    logLine("sceAppMgrLoadExec failed", r);
    return __real_sceKernelExitProcess(code);
}

static int watch(SceSize n, void* p) {
    (void)n, (void)p;
    const unsigned combo = SCE_CTRL_START | SCE_CTRL_SELECT | SCE_CTRL_LTRIGGER | SCE_CTRL_RTRIGGER;
    int held = 0;
    for (int i = 0;; ++i) {
        sceKernelDelayThread(100 * 1000);
        SceCtrlData d;
        memset(&d, 0, sizeof d);
        held = sceCtrlPeekBufferPositive(0, &d, 1) > 0 && (d.buttons & combo) == combo ? held + 1 : 0;
        int leave = held >= 10;
        if (!leave && i % 10 == 0) leave = sceIoRemove(DIR "return") >= 0;
        if (leave) {
            logLine("asked to return", held);
            __wrap_sceKernelExitProcess(0);
        }
    }
    return 0;
}

__attribute__((constructor)) static void start(void) {
    sceIoMkdir("ux0:data/ghlauncher", 0777);
    sceIoRemove(DIR "return");
    logLine("started", 0);
    const SceUID t = sceKernelCreateThread("launcher return", watch, 0x10000100, 16 * 1024, 0, 0, NULL);
    if (t >= 0) sceKernelStartThread(t, 0, NULL);
}
