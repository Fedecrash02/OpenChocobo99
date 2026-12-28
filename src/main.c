#include "engine/core/core.h"
#include "engine/core/platform.h"
#include "engine/gpu/gpu.h"
#include "engine/gpu/frame_pacer.h"
#include "game/game.h"
#include "runtime/ps1_runtime.h"
#include "settings.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <io.h>
#include <windows.h>
#include <shellapi.h>

// Selects the disc image (.bin/.cue raw 2352, or .iso) before the runtime starts
void ps1_cdrom_set_image(const char *path);
bool ps1_cdrom_init(void);
// Memory card image of slot 1
void ps1_memcard_set_path(const char *path);

// Minimal unhandled exception filter to capture ACCESS_VIOLATION details
typedef LONG (WINAPI *LPTOP_LEVEL_EXCEPTION_FILTER)(struct _EXCEPTION_POINTERS *);
LONG WINAPI CrashHandler(struct _EXCEPTION_POINTERS *pExPtr) {
    if (pExPtr->ExceptionRecord->ExceptionCode == 0xC0000005) {
        uintptr_t base = (uintptr_t)GetModuleHandleA(NULL);
        uintptr_t rip = (uintptr_t)pExPtr->ExceptionRecord->ExceptionAddress;
        fprintf(stderr, "ACCESS_VIOLATION caught!\n");
        fprintf(stderr, "  ExceptionCode: 0x%08lX\n", pExPtr->ExceptionRecord->ExceptionCode);
        fprintf(stderr, "  ExceptionAddress (RIP): 0x%p\n", pExPtr->ExceptionRecord->ExceptionAddress);
        fprintf(stderr, "  ModuleBase: 0x%llX (RVA: 0x%llX)\n", (unsigned long long)base, (unsigned long long)(rip - base));
        fprintf(stderr, "  Access: %s, FaultAddr: 0x%llX\n", pExPtr->ExceptionRecord->ExceptionInformation[0] ? "WRITE" : "READ", (unsigned long long)pExPtr->ExceptionRecord->ExceptionInformation[1]);
                fprintf(stderr, "  RAX(g_rdram)=0x%016llX RCX=0x%016llX RDX=0x%016llX\n",
                        (unsigned long long)pExPtr->ContextRecord->Rax,
                        (unsigned long long)pExPtr->ContextRecord->Rcx,
                        (unsigned long long)pExPtr->ContextRecord->Rdx);
    }
    return EXCEPTION_EXECUTE_HANDLER;
}

// Path of a file next to the executable, wherever it is started from
static const char* beside_exe(const char* name) {
    static char path[MAX_PATH + 64];
    const DWORD n = GetModuleFileNameA(NULL, path, MAX_PATH);
    char* slash = n && n < MAX_PATH ? strrchr(path, '\\') : NULL;
    snprintf(slash ? slash + 1 : path, 64, "%s", name);
    return path;
}

// Path of a file that the game writes: next to the executable, or in the folder that
// RecompLauncher keeps for it (https://github.com/elripalda/RecompLauncher)
static const char* in_data(const char* name) {
    static char path[1024];
    const char* data = getenv("RECOMPLAUNCHER_DATA");
    if (!data || !data[0]) return beside_exe(name);
    snprintf(path, sizeof(path), "%s\\%s", data, name);
    return path;
}

// RecompLauncher has a message for the player for this exit code (recomplauncher.json)
#define EXIT_WRONG_DISC 20
static bool g_disc_from_recomplauncher = false;

// Started with a double click there is a console that only this program uses: it is
// closed, and the messages go where the launcher puts them
static void leave_own_console(void) {
    DWORD process[2];
    if (!GetConsoleWindow() || GetConsoleProcessList(process, 2) != 1) return;
    CreateDirectoryA(in_data("logs"), NULL);
    if (!freopen(in_data("logs\\game.log"), "w", stdout)) return;
    _dup2(_fileno(stdout), _fileno(stderr));
    FreeConsole();
}

// settings.ini, the memory card saves\slot1.mcr and the disc chosen in the launcher
static void set_default_files(void) {
    char disc[MAX_PATH * 4];
    settings_load(in_data("settings.ini"));
    CreateDirectoryA(in_data("saves"), NULL);
    ps1_memcard_set_path(in_data("saves\\slot1.mcr"));
    GetPrivateProfileStringA("disc", "path", "", disc, sizeof(disc), in_data("launcher.ini"));
    if (disc[0]) ps1_cdrom_set_image(disc);
}

// Without a disc there is nothing to run: the launcher asks for it
static int ask_for_disc(void) {
    if ((INT_PTR)ShellExecuteA(NULL, "open", beside_exe("ChocoboRacingLauncher.exe"), NULL, NULL, SW_SHOWNORMAL) > 32) return 0;
    MessageBoxA(NULL, "No disc image of Chocobo Racing (USA) was found.\nStart ChocoboRacingLauncher.exe and choose your .bin file.",
                "Chocobo Racing", MB_ICONWARNING);
    return 1;
}

int main(int argc, char** argv) {
    leave_own_console();
    // Unbuffered stdout/stderr so logs appear immediately even when piped/redirected
    setvbuf(stdout, NULL, _IONBF, 0);
    setvbuf(stderr, NULL, _IONBF, 0);
    SetUnhandledExceptionFilter(CrashHandler);

    const char* asset_path = NULL;      // anything: test picture of the renderer, instead of the game

    set_default_files();

    // Played on a television, with a controller: no window
    const char* mode = getenv("RECOMPLAUNCHER_MODE");
    if (mode && strcmp(mode, "bigpicture") == 0) setting_override(SETTING_FULLSCREEN, 1);

    // Parse arguments
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--recomp") == 0) {
            // the game always starts: this was needed once
        } else if (strcmp(argv[i], "--disc") == 0 && i + 1 < argc) {
            ps1_cdrom_set_image(argv[++i]);
            g_disc_from_recomplauncher = getenv("RECOMPLAUNCHER") != NULL;
        } else if (strcmp(argv[i], "--memcard") == 0 && i + 1 < argc) {
            ps1_memcard_set_path(argv[++i]);
        } else if (strcmp(argv[i], "--widescreen") == 0) {
            setting_override(SETTING_ASPECT, 1);
        } else if (strcmp(argv[i], "--60fps") == 0) {
            setting_override(SETTING_FPS, 1);
        } else if (strcmp(argv[i], "--set") == 0 && i + 1 < argc) {
            // Any option of the Graphics Set-up screen for this session: --set render_scale=2x
            if (!setting_override_text(argv[++i])) printf("[SETTINGS] unknown option or value: %s\n", argv[i]);
        } else if (strcmp(argv[i], "--analog") == 0) {
            setting_override(SETTING_ANALOG, 1);
        } else if (strcmp(argv[i], "--original") == 0) {
            settings_original();        // what follows on the command line can still change something
        } else if (strcmp(argv[i], "--frame-stats") == 0) {
            frame_pacer_enable_stats();
        } else if (argv[i][0] != '-') {
            asset_path = argv[i];
        }
    }

    if (!asset_path && !ps1_cdrom_init()) return g_disc_from_recomplauncher ? EXIT_WRONG_DISC : ask_for_disc();

    // Initialize engine
    EngineConfig config = {
        .window_title = "Chocobo Racing",
        .window_width = 1280,
        .window_height = 720,
        .fullscreen = false,
        .vsync = true,
        .target_fps = 60,
        .asset_path = asset_path
    };
    Engine* engine = engine_create(&config);
    if (!engine) {
        printf("Failed to create engine\n");
        return 1;
    }

    // Create window
    if (!platform_create_window("Chocobo Racing", 1280, 720, false)) {
        printf("Failed to create window\n");
        engine_destroy(engine);
        return 1;
    }

    // Initialize GPU
    if (!gpu_init(RENDER_BACKEND_OPENGL, platform_get_window_handle(), 1280, 720)) {
        printf("Failed to initialize GPU\n");
        platform_destroy_window();
        engine_destroy(engine);
        return 1;
    }

    if (!asset_path) {
        // Initialize PS1 runtime with recompiled code
        printf("[MAIN] Initializing PS1 runtime with recompiled SLUS_008.44...\n");
        if (!ps1_runtime_init()) {
            printf("Failed to initialize PS1 runtime\n");
            gpu_shutdown();
            platform_destroy_window();
            engine_destroy(engine);
            return g_disc_from_recomplauncher ? EXIT_WRONG_DISC : 1;
        }

        printf("[MAIN] PS1 runtime initialized, entering recompiled code\n");
        settings_apply();

        /* The guest never returns from its main loop: frames are paced and
         * presented by the emulated VBlank, which also pumps window events. */
        gpu_begin_frame();
        ps1_runtime_run();

        ps1_runtime_shutdown();
    } else {
        // Initialize game (original test path)
        if (!game_init(engine, asset_path)) {
            printf("Failed to initialize game\n");
            gpu_shutdown();
            platform_destroy_window();
            engine_destroy(engine);
            return 1;
        }

        // Main loop
        u64 freq = platform_get_freq();
        u64 last_ticks = platform_get_ticks();

        while (platform_window_running() && platform_pump_events()) {
            u64 current_ticks = platform_get_ticks();
            f64 dt = (f64)(current_ticks - last_ticks) / (f64)freq;
            last_ticks = current_ticks;

            if (dt > 0.1) dt = 0.1;

            game_update(dt);
            game_render(dt);

            gpu_swap();
        }

        game_shutdown();
    }

    // Cleanup
    gpu_shutdown();
    platform_destroy_window();
    engine_destroy(engine);

    return 0;
}