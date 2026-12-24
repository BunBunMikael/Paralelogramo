#include "browser.h"

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

static bool has_rom_extension(const char *name)
{
    const char *dot = strrchr(name, '.');
    if (!dot)
        return false;

    return strcasecmp(dot, ".z64") == 0 ||
           strcasecmp(dot, ".n64") == 0 ||
           strcasecmp(dot, ".v64") == 0;
}

static int compare_entries(const void *left, const void *right)
{
    const BrowserEntry *a = left;
    const BrowserEntry *b = right;
    return strcasecmp(a->name, b->name);
}

static bool make_child_path(char *out, size_t out_size,
                            const char *parent, const char *name)
{
    int written = snprintf(out, out_size, "%s%s%s",
                           parent,
                           (strcmp(parent, "sdmc:/") == 0 || strcmp(parent, "/") == 0) ? "" : "/",
                           name);
    return written >= 0 && (size_t)written < out_size;
}

bool browser_refresh(Browser *browser)
{
    DIR *dir = opendir(browser->path);
    if (!dir)
        return false;

    browser->count = 0;
    browser->selected = 0;
    browser->first_visible = 0;
    browser->truncated = false;

    struct dirent *item;
    while ((item = readdir(dir)) != NULL) {
        if (strcmp(item->d_name, ".") == 0 ||
            strcmp(item->d_name, "..") == 0)
            continue;

        char full_path[BROWSER_PATH_MAX];
        if (!make_child_path(full_path, sizeof(full_path),
                             browser->path, item->d_name))
            continue;

        struct stat st;
        if (stat(full_path, &st) != 0)
            continue;

        if (browser->count >= BROWSER_MAX_ENTRIES) {
            browser->truncated = true;
            continue;
        }

        BrowserEntry *entry = &browser->entries[browser->count++];
        snprintf(entry->name, sizeof(entry->name), "%s", item->d_name);
        entry->is_directory = S_ISDIR(st.st_mode);
        entry->is_rom = !entry->is_directory && has_rom_extension(item->d_name);
    }

    closedir(dir);
    qsort(browser->entries, browser->count,
          sizeof(browser->entries[0]), compare_entries);
    return true;
}

bool browser_init(Browser *browser, const char *start_path)
{
    if (!browser || !start_path)
        return false;

    memset(browser, 0, sizeof(*browser));
    if (snprintf(browser->path, sizeof(browser->path), "%s", start_path)
        >= (int)sizeof(browser->path))
        return false;

    return browser_refresh(browser);
}

bool browser_enter_selected(Browser *browser)
{
    if (!browser || browser->selected >= browser->count)
        return false;

    const BrowserEntry *entry = &browser->entries[browser->selected];
    if (!entry->is_directory)
        return false;

    char next_path[BROWSER_PATH_MAX];
    if (!make_child_path(next_path, sizeof(next_path),
                         browser->path, entry->name))
        return false;

    snprintf(browser->path, sizeof(browser->path), "%s", next_path);
    if (browser_refresh(browser))
        return true;

    browser_go_parent(browser);
    return false;
}

bool browser_go_parent(Browser *browser)
{
    if (!browser || (strcmp(browser->path, "sdmc:/") == 0 || strcmp(browser->path, "/") == 0))
        return false;

    char *slash = strrchr(browser->path, '/');
    if (!slash)
        return false;

    if (slash == browser->path || slash == browser->path + 5)
        slash[1] = '\0';
    else
        *slash = '\0';

    return browser_refresh(browser);
}

const BrowserEntry *browser_selected(const Browser *browser)
{
    if (!browser || browser->selected >= browser->count)
        return NULL;
    return &browser->entries[browser->selected];
}
