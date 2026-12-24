/*
 * Compile the pinned Granite/Volk implementation with the same symbol
 * renames used by the C++ renderer. The Vulkan probe and NVK entry shim
 * intentionally keep calling the real loaderless Vulkan exports.
 */
#include "volk_rename.h"
#include "../third_party/parallel-rdp/Granite/third_party/volk/volk.c"
