#include <stdio.h>
#include <switch.h>

int main(int argc, char *argv[])
{
    (void)argc;
    (void)argv;

    consoleInit(NULL);
    padConfigureInput(1, HidNpadStyleSet_NpadStandard);

    PadState pad;
    padInitializeDefault(&pad);

    printf("Paralelogramo\n");
    printf("Nintendo 64 emulator for Nintendo Switch\n\n");
    printf("Initial build-system test.\n");
    printf("Emulation core is not integrated yet.\n\n");
    printf("Press + to exit.\n");

    while (appletMainLoop())
    {
        padUpdate(&pad);
        const u64 down = padGetButtonsDown(&pad);

        if (down & HidNpadButton_Plus)
            break;

        consoleUpdate(NULL);
    }

    consoleExit(NULL);
    return 0;
}
