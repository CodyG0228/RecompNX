#include "ui.hpp"
#include "launcher.hpp"
#include "logger.hpp"

#include <curl/curl.h>
#include <SDL_image.h>
#include <switch.h>
#include <cstdio>
#include <string>

extern "C" void __libnx_exception_handler(ThreadExceptionDump* ctx) {
    FILE* f = std::fopen("sdmc:/switch/RecompNX/crash.log", "w");
    if (f) {
        std::fprintf(f, "RecompNX Crash Dump\n");
        std::fprintf(f, "error_desc: 0x%x\n", ctx->error_desc);
        std::fprintf(f, "pc: 0x%llx\n", static_cast<unsigned long long>(ctx->pc.x));
        std::fprintf(f, "lr: 0x%llx\n", static_cast<unsigned long long>(ctx->lr.x));
        std::fprintf(f, "sp: 0x%llx\n", static_cast<unsigned long long>(ctx->sp.x));
        std::fprintf(f, "far: 0x%llx\n", static_cast<unsigned long long>(ctx->far.x));
        std::fclose(f);
    }
}

int main(int argc, char* argv[]) {
    (void)argc;
    (void)argv;

    logger::init();
    logger::log("Initializing services...");

    socketInitializeDefault();
    nifmInitialize(NifmServiceType_User);
    romfsInit();
    plInitialize(PlServiceType_User);
    curl_global_init(CURL_GLOBAL_DEFAULT);

    std::string launch_path;
    {
        AppUI app;
        if (argc > 0 && argv && argv[0]) {
            app.set_self_nro_path(argv[0]);
        }
        if (app.init()) {
            logger::log("AppUI initialized");
            app.run();
            launch_path = app.pending_launch_nro();
        } else {
            logger::log("AppUI::init() failed");
        }
    }

    if (!launch_path.empty()) {
        logger::log("Scheduling next NRO: " + launch_path);
        launcher::schedule_nro_launch(launch_path);
    }

    logger::log("Shutting down cleanly");
    curl_global_cleanup();
    IMG_Quit();
    TTF_Quit();
    SDL_Quit();
    plExit();
    romfsExit();
    nifmExit();
    socketExit();
    return 0;
}
