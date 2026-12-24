#include <vulkan/vulkan.h>

VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL
n64_vk_get_instance_proc_addr(VkInstance instance, const char *name)
{
    return vkGetInstanceProcAddr(instance, name);
}
