#include <stdio.h>
#include <string.h>
#include <switch.h>

#include "browser.h"

#define LIST_ROWS 18

static void draw_browser(const Browser *browser, const char *message)
{
    consoleClear();
    printf("Paralelogramo - Nintendo 64 for Switch\n");
    printf("SD: %s\\n", strncmp(browser->path, "sdmc:", 5) == 0 ? browser->path + 5 : browser->path);
    printf("------------------------------------------------------------\n");

    if (browser->count == 0) {
        printf("\n  (This directory is empty)\n");
    } else {
        for (size_t row = 0; row < LIST_ROWS; row++) {
            size_t index = browser->first_visible + row;
            if (index >= browser->count)
                break;

            const BrowserEntry *entry = &browser->entries[index];
            printf("%c %s%s%s\n",
                   index == browser->selected ? '>' : ' ',
                   entry->name,
                   entry->is_directory ? "/" : "",
                   entry->is_rom ? "  [N64 ROM]" : "");
        }
    }

    printf("\n");
    if (browser->truncated)
        printf("Directory limit reached (%d entries).\n", BROWSER_MAX_ENTRIES);
    if (message && message[0])
        printf("%s\n", message);
    printf("\nD-Pad: move   A: open/select   B: parent   X: refresh   +: exit\n");
}

static void move_selection(Browser *browser, int direction)
{
    if (!browser->count)
        return;

    if (direction < 0 && browser->selected > 0)
        browser->selected--;
    else if (direction > 0 && browser->selected + 1 < browser->count)
        browser->selected++;

    if (browser->selected < browser->first_visible)
        browser->first_visible = browser->selected;
    else if (browser->selected >= browser->first_visible + LIST_ROWS)
        browser->first_visible = browser->selected - LIST_ROWS + 1;
}

int main(int argc, char *argv[])
{
    (void)argc;
    (void)argv;

    consoleInit(NULL);
    padConfigureInput(1, HidNpadStyleSet_NpadStandard);

    PadState pad;
    padInitializeDefault(&pad);

    Result mount_result = fsdevMountSdmc();
    Browser browser;
    char message[160] = "";

    if (R_FAILED(mount_result)) {
        snprintf(message, sizeof(message),
                 "Could not mount SD card (0x%08X).", (unsigned)mount_result);
        memset(&browser, 0, sizeof(browser));
        snprintf(browser.path, sizeof(browser.path), "sdmc:/");
    } else if (!browser_init(&browser, "sdmc:/")) {
        snprintf(message, sizeof(message), "Could not read the SD card root.");
        memset(&browser, 0, sizeof(browser));
        snprintf(browser.path, sizeof(browser.path), "sdmc:/");
    }

    while (appletMainLoop()) {
        draw_browser(&browser, message);
        consoleUpdate(NULL);
        message[0] = '\0';

        padUpdate(&pad);
        u64 down = padGetButtonsDown(&pad);

        if (down & HidNpadButton_Plus)
            break;

        if (down & HidNpadButton_Up)
            move_selection(&browser, -1);
        if (down & HidNpadButton_Down)
            move_selection(&browser, 1);

        if (down & HidNpadButton_B) {
            if (!browser_go_parent(&browser))
                snprintf(message, sizeof(message), "Already at SD root.");
        }

        if (down & HidNpadButton_X) {
            if (!browser_refresh(&browser))
                snprintf(message, sizeof(message), "Could not refresh this directory.");
        }

        if (down & HidNpadButton_A) {
            const BrowserEntry *entry = browser_selected(&browser);
            if (!entry) {
                snprintf(message, sizeof(message), "No entry selected.");
            } else if (entry->is_directory) {
                if (!browser_enter_selected(&browser))
                    snprintf(message, sizeof(message), "Could not open directory.");
            } else if (entry->is_rom) {
                snprintf(message, sizeof(message),
                         "ROM selected: %s (emulation core not integrated yet).",
                         entry->name);
            } else {
                snprintf(message, sizeof(message), "Not an N64 ROM: %s", entry->name);
            }
        }
    }

    fsdevUnmountDevice("sdmc");
    consoleExit(NULL);
    return 0;
}
