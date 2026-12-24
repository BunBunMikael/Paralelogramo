#include <stddef.h>

/* Granite's dynamic-loader fallback is never used: NVK supplies the entrypoint
 * directly to Context::init_loader. Keep the fallback inert on Horizon. */
void *dlopen(const char *filename, int flags)
{
    (void)filename;
    (void)flags;
    return NULL;
}

void *dlsym(void *handle, const char *symbol)
{
    (void)handle;
    (void)symbol;
    return NULL;
}

int dlclose(void *handle)
{
    (void)handle;
    return 0;
}

char *dlerror(void)
{
    return NULL;
}
