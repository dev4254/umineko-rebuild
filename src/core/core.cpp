#define SDL_MAIN_HANDLED
#include <iostream>
#include "core/config.h"
#include "core/vm.h"

int main(int argc, char *argv[])
{
    (void)argc;
    (void)argv;

    const umi::core::engine_config cfg = umi::core::load_config("config.ini");

    umi::core::script_vm vm;
    if (!vm.init(cfg))
    {
        std::cerr << "[ERROR] Failed to initialize Umineko Rebuild VM.\n";
        return 1;
    }

    // load episode 
    if (!vm.load_chapter(cfg.episode, cfg.chapter))
    {
        std::cerr << "[ERROR] Failed to load episode " << cfg.episode << " chapter " << cfg.chapter << "\n";
        return 1;
    }

    std::cout << "=== UMINEKO REBUILD STARTED ===\n";
    std::cout << "Controls: SPACE / ENTER / Left Click = Advance | A = Auto | CTRL = Skip | H = Hide UI | ESC = Quit\n";

    vm.run_main_loop();

    vm.shutdown();
    return 0;
}
