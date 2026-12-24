#pragma once

#include <stdbool.h>
#include <stddef.h>

#define BROWSER_MAX_ENTRIES 512
#define BROWSER_NAME_MAX 256
#define BROWSER_PATH_MAX 1024

typedef struct {
    char name[BROWSER_NAME_MAX];
    bool is_directory;
    bool is_rom;
} BrowserEntry;

typedef struct {
    char path[BROWSER_PATH_MAX];
    BrowserEntry entries[BROWSER_MAX_ENTRIES];
    size_t count;
    size_t selected;
    size_t first_visible;
    bool truncated;
} Browser;

bool browser_init(Browser *browser, const char *start_path);
bool browser_refresh(Browser *browser);
bool browser_enter_selected(Browser *browser);
bool browser_go_parent(Browser *browser);
const BrowserEntry *browser_selected(const Browser *browser);
