#include "VulkanBackend.h"
#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <string>
#include <vector>
#include <vulkan/vulkan.h>
#include "VulkanShaderData.h"

namespace {

auto vk_result_name(VkResult result) -> const char* {
    switch (result) {
        case VK_SUCCESS: return "VK_SUCCESS";
        case VK_NOT_READY: return "VK_NOT_READY";
        case VK_TIMEOUT: return "VK_TIMEOUT";
        case VK_EVENT_SET: return "VK_EVENT_SET";
        case VK_EVENT_RESET: return "VK_EVENT_RESET";
        case VK_INCOMPLETE: return "VK_INCOMPLETE";
        case VK_ERROR_OUT_OF_HOST_MEMORY: return "VK_ERROR_OUT_OF_HOST_MEMORY";
        case VK_ERROR_OUT_OF_DEVICE_MEMORY: return "VK_ERROR_OUT_OF_DEVICE_MEMORY";
        case VK_ERROR_INITIALIZATION_FAILED: return "VK_ERROR_INITIALIZATION_FAILED";
        case VK_ERROR_DEVICE_LOST: return "VK_ERROR_DEVICE_LOST";
        case VK_ERROR_MEMORY_MAP_FAILED: return "VK_ERROR_MEMORY_MAP_FAILED";
        case VK_ERROR_LAYER_NOT_PRESENT: return "VK_ERROR_LAYER_NOT_PRESENT";
        case VK_ERROR_EXTENSION_NOT_PRESENT: return "VK_ERROR_EXTENSION_NOT_PRESENT";
        case VK_ERROR_FEATURE_NOT_PRESENT: return "VK_ERROR_FEATURE_NOT_PRESENT";
        case VK_ERROR_INCOMPATIBLE_DRIVER: return "VK_ERROR_INCOMPATIBLE_DRIVER";
        case VK_ERROR_TOO_MANY_OBJECTS: return "VK_ERROR_TOO_MANY_OBJECTS";
        case VK_ERROR_FORMAT_NOT_SUPPORTED: return "VK_ERROR_FORMAT_NOT_SUPPORTED";
        default: return "VK_ERROR_<unknown>";
    }
}

constexpr std::uint32_t workgroup_size = 16;
constexpr int buffer_count = 5;
enum BufferIndex : int { r_buffer_index, i_buffer_index, color_buffer_index, iteration_buffer_index, color_map_buffer_index };
constexpr const char* portability_subset_extension = "VK_KHR_portability_subset";

auto read_environment(const char* name) -> std::string {
#if defined(_WIN32)
    char* buffer = nullptr;
    std::size_t size = 0;
    if (_dupenv_s(&buffer, &size, name) == 0 && buffer != nullptr) {
        std::string value(buffer);
        std::free(buffer);
        return value;
    }
    return {};
#else
    const char* const value = std::getenv(name);
    return value != nullptr ? std::string(value) : std::string();
#endif
}

struct PushConstants {
    std::uint32_t width;
    std::uint32_t height;
    std::uint32_t max_iterations;
    std::uint32_t write_mask;
};

} // namespace

struct VulkanBackend::Impl {
    VkInstance instance = VK_NULL_HANDLE;
    VkPhysicalDevice physical_device = VK_NULL_HANDLE;
    VkDevice device = VK_NULL_HANDLE;
    VkQueue queue = VK_NULL_HANDLE;
    std::uint32_t queue_family = 0;
    VkCommandPool command_pool = VK_NULL_HANDLE;
    VkCommandBuffer command_buffer = VK_NULL_HANDLE;
    VkFence fence = VK_NULL_HANDLE;
    VkDescriptorSetLayout descriptor_set_layout = VK_NULL_HANDLE;
    VkDescriptorPool descriptor_pool = VK_NULL_HANDLE;
    VkDescriptorSet descriptor_set = VK_NULL_HANDLE;
    VkPipelineLayout pipeline_layout = VK_NULL_HANDLE;
    VkShaderModule shader_f32 = VK_NULL_HANDLE;
    VkShaderModule shader_f64 = VK_NULL_HANDLE;
    VkPipeline pipeline_f32 = VK_NULL_HANDLE;
    VkPipeline pipeline_f64 = VK_NULL_HANDLE;

    std::array<VkBuffer, buffer_count> buffers{};
    std::array<VkDeviceMemory, buffer_count> memories{};
    VkBuffer upload_staging = VK_NULL_HANDLE;
    VkDeviceMemory upload_staging_memory = VK_NULL_HANDLE;
    void* upload_mapped = nullptr;
    VkBuffer download_staging = VK_NULL_HANDLE;
    VkDeviceMemory download_staging_memory = VK_NULL_HANDLE;
    void* download_mapped = nullptr;
    VkDeviceSize r_size = 0;
    VkDeviceSize i_size = 0;
    VkDeviceSize color_size = 0;
    VkDeviceSize iteration_size = 0;
    VkDeviceSize color_map_size = 0;
    std::vector<std::uint8_t> readback;
    bool resources_ready = false;
    int resource_width = 0;
    int resource_height = 0;
    int resource_max_iterations = 0;

    std::string device_name_text;
    std::string error;
    bool fp64_supported = false;
    bool storage_8bit_supported = false;
    int device_index = -1;
    std::uint64_t tile_budget_bytes = 64ull * 1024ull * 1024ull;
    int tile_rows_override = -1;
    bool discrete_gpu = false;
    bool profile = false;
    bool fp64_ratio_measured = false;
    double fp64_ratio = 0.0;

    ~Impl() {
        destroy();
    }

    auto set_error(const char* message) -> bool {
        error = message;
        return false;
    }

    auto set_error(const std::string& message) -> bool {
        error = message;
        return false;
    }

    static auto find_memory_type(VkPhysicalDevice physical, std::uint32_t type_filter,
                                 VkMemoryPropertyFlags properties,
                                 VkMemoryPropertyFlags preferred = 0) -> std::uint32_t {
        VkPhysicalDeviceMemoryProperties memory_properties{};
        vkGetPhysicalDeviceMemoryProperties(physical, &memory_properties);
        std::uint32_t fallback = std::numeric_limits<std::uint32_t>::max();
        for (std::uint32_t index = 0; index < memory_properties.memoryTypeCount; ++index) {
            if ((type_filter & (1U << index)) == 0) {
                continue;
            }
            const VkMemoryPropertyFlags flags = memory_properties.memoryTypes[index].propertyFlags;
            if ((flags & properties) != properties) {
                continue;
            }
            if ((flags & preferred) == preferred) {
                return index;
            }
            if (fallback == std::numeric_limits<std::uint32_t>::max()) {
                fallback = index;
            }
        }
        return fallback;
    }

    auto create_buffer(VkDeviceSize size, VkBufferUsageFlags usage, VkMemoryPropertyFlags properties,
                       bool map, VkBuffer& buffer, VkDeviceMemory& memory, void*& mapping,
                       VkMemoryPropertyFlags preferred = 0) -> bool {
        if (size == 0) {
            size = 4;
        }
        VkBufferCreateInfo buffer_info{};
        buffer_info.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
        buffer_info.size = size;
        buffer_info.usage = usage;
        buffer_info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
        VkResult result = vkCreateBuffer(device, &buffer_info, nullptr, &buffer);
        if (result != VK_SUCCESS) {
            return set_error("vkCreateBuffer failed: " + std::string(vk_result_name(result)));
        }

        VkMemoryRequirements requirements{};
        vkGetBufferMemoryRequirements(device, buffer, &requirements);
        VkMemoryAllocateInfo allocate_info{};
        allocate_info.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
        allocate_info.allocationSize = requirements.size;
        std::uint32_t memory_type = find_memory_type(physical_device, requirements.memoryTypeBits, properties, preferred);
        if (memory_type == std::numeric_limits<std::uint32_t>::max() &&
            (properties & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT) != 0) {
            memory_type = find_memory_type(physical_device, requirements.memoryTypeBits, 0);
        }
        if (memory_type == std::numeric_limits<std::uint32_t>::max()) {
            vkDestroyBuffer(device, buffer, nullptr);
            buffer = VK_NULL_HANDLE;
            return set_error("no suitable Vulkan memory type");
        }
        allocate_info.memoryTypeIndex = memory_type;
        result = vkAllocateMemory(device, &allocate_info, nullptr, &memory);
        if (result != VK_SUCCESS) {
            vkDestroyBuffer(device, buffer, nullptr);
            buffer = VK_NULL_HANDLE;
            return set_error("vkAllocateMemory failed: " + std::string(vk_result_name(result)));
        }
        result = vkBindBufferMemory(device, buffer, memory, 0);
        if (result != VK_SUCCESS) {
            vkFreeMemory(device, memory, nullptr);
            vkDestroyBuffer(device, buffer, nullptr);
            buffer = VK_NULL_HANDLE;
            memory = VK_NULL_HANDLE;
            return set_error("vkBindBufferMemory failed: " + std::string(vk_result_name(result)));
        }
        if (map) {
            result = vkMapMemory(device, memory, 0, VK_WHOLE_SIZE, 0, &mapping);
            if (result != VK_SUCCESS) {
                vkFreeMemory(device, memory, nullptr);
                vkDestroyBuffer(device, buffer, nullptr);
                buffer = VK_NULL_HANDLE;
                memory = VK_NULL_HANDLE;
                return set_error("vkMapMemory failed: " + std::string(vk_result_name(result)));
            }
        }
        return true;
    }

    auto init(int requested_device_index) -> bool {
        profile = !read_environment("MB_VULKAN_PROFILE").empty();
        const bool allow_software = !read_environment("MB_GPU_ALLOW_SOFTWARE").empty();
        const std::string tile_env = read_environment("MB_GPU_TILE_ROWS");
        if (!tile_env.empty()) {
            char* end = nullptr;
            const long parsed = std::strtol(tile_env.c_str(), &end, 10);
            if (end != tile_env.c_str() && *end == '\0' && parsed > 0) {
                tile_rows_override = static_cast<int>(parsed);
            }
        }
        std::uint32_t instance_version = VK_API_VERSION_1_2;
        const VkResult version_result = vkEnumerateInstanceVersion(&instance_version);
        if (version_result != VK_SUCCESS || instance_version < VK_API_VERSION_1_2) {
            return set_error("Vulkan 1.2 or newer is required by the GPU backend");
        }

        std::uint32_t extension_count = 0;
        vkEnumerateInstanceExtensionProperties(nullptr, &extension_count, nullptr);
        std::vector<VkExtensionProperties> extensions(extension_count);
        if (extension_count > 0) {
            vkEnumerateInstanceExtensionProperties(nullptr, &extension_count, extensions.data());
        }

        std::vector<const char*> enabled_extensions;
        VkInstanceCreateFlags instance_flags = 0;
        for (const VkExtensionProperties& extension : extensions) {
            if (std::strcmp(extension.extensionName, VK_KHR_PORTABILITY_ENUMERATION_EXTENSION_NAME) == 0) {
                enabled_extensions.push_back(VK_KHR_PORTABILITY_ENUMERATION_EXTENSION_NAME);
                instance_flags |= VK_INSTANCE_CREATE_ENUMERATE_PORTABILITY_BIT_KHR;
            }
        }

        VkApplicationInfo application_info{};
        application_info.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
        application_info.pApplicationName = "MandelbrotExplorer";
        application_info.applicationVersion = VK_MAKE_VERSION(0, 7, 0);
        application_info.pEngineName = "MandelbrotExplorer";
        application_info.engineVersion = VK_MAKE_VERSION(0, 7, 0);
        application_info.apiVersion = instance_version;

        VkInstanceCreateInfo instance_info{};
        instance_info.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
        instance_info.flags = instance_flags;
        instance_info.pApplicationInfo = &application_info;
        instance_info.enabledExtensionCount = static_cast<std::uint32_t>(enabled_extensions.size());
        instance_info.ppEnabledExtensionNames = enabled_extensions.empty() ? nullptr : enabled_extensions.data();
        VkResult result = vkCreateInstance(&instance_info, nullptr, &instance);
        if (result != VK_SUCCESS) {
            return set_error("vkCreateInstance failed: " + std::string(vk_result_name(result)));
        }

        std::uint32_t device_count = 0;
        result = vkEnumeratePhysicalDevices(instance, &device_count, nullptr);
        if (result != VK_SUCCESS || device_count == 0) {
            return set_error("no Vulkan physical devices available");
        }
        std::vector<VkPhysicalDevice> devices(device_count);
        result = vkEnumeratePhysicalDevices(instance, &device_count, devices.data());
        if (result != VK_SUCCESS) {
            return set_error("vkEnumeratePhysicalDevices failed: " + std::string(vk_result_name(result)));
        }

        int selected = requested_device_index;
        if (selected < 0) {
            const std::string env = read_environment("MB_GPU_DEVICE");
            if (!env.empty()) {
                char* end = nullptr;
                const long parsed = std::strtol(env.c_str(), &end, 10);
                if (end != env.c_str() && *end == '\0' && parsed >= 0) {
                    selected = static_cast<int>(parsed);
                }
            }
        }
        if (selected >= 0) {
            if (static_cast<std::uint32_t>(selected) >= device_count) {
                return set_error("the requested GPU device index is out of range");
            }
        } else {
            int best_score = -1;
            for (std::uint32_t index = 0; index < device_count; ++index) {
                VkPhysicalDeviceProperties properties{};
                vkGetPhysicalDeviceProperties(devices[index], &properties);
                if (properties.deviceType == VK_PHYSICAL_DEVICE_TYPE_CPU && !allow_software) {
                    continue;
                }
                int score = 0;
                switch (properties.deviceType) {
                    case VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU: score = 30; break;
                    case VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU: score = 20; break;
                    case VK_PHYSICAL_DEVICE_TYPE_VIRTUAL_GPU: score = 10; break;
                    case VK_PHYSICAL_DEVICE_TYPE_CPU: score = 0; break;
                    default: score = 5; break;
                }
                if (score > best_score) {
                    best_score = score;
                    selected = static_cast<int>(index);
                }
            }
            if (selected < 0) {
                return set_error("no suitable Vulkan physical device");
            }
        }

        physical_device = devices[static_cast<std::size_t>(selected)];
        VkPhysicalDeviceProperties properties{};
        vkGetPhysicalDeviceProperties(physical_device, &properties);
        if (properties.apiVersion < VK_API_VERSION_1_2) {
            return set_error("the selected Vulkan device only supports an API version older than 1.2");
        }
        device_name_text = properties.deviceName;
        discrete_gpu = properties.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU;
        device_index = selected;
        VkPhysicalDeviceMemoryProperties memory_properties{};
        vkGetPhysicalDeviceMemoryProperties(physical_device, &memory_properties);
        std::uint64_t local_heap = 0;
        for (std::uint32_t heap = 0; heap < memory_properties.memoryHeapCount; ++heap) {
            if ((memory_properties.memoryHeaps[heap].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT) != 0) {
                local_heap = std::max(local_heap,
                                      static_cast<std::uint64_t>(memory_properties.memoryHeaps[heap].size));
            }
        }
        tile_budget_bytes = std::max<std::uint64_t>(local_heap / 4, 64ull * 1024ull * 1024ull);

        std::uint32_t queue_family_count = 0;
        vkGetPhysicalDeviceQueueFamilyProperties(physical_device, &queue_family_count, nullptr);
        std::vector<VkQueueFamilyProperties> queue_families(queue_family_count);
        vkGetPhysicalDeviceQueueFamilyProperties(physical_device, &queue_family_count, queue_families.data());
        bool found_queue = false;
        for (std::uint32_t index = 0; index < queue_family_count; ++index) {
            if ((queue_families[index].queueFlags & VK_QUEUE_COMPUTE_BIT) != 0) {
                queue_family = index;
                found_queue = true;
                break;
            }
        }
        if (!found_queue) {
            return set_error("the selected Vulkan device has no compute queue");
        }

        VkPhysicalDevice8BitStorageFeatures storage_features{};
        storage_features.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_8BIT_STORAGE_FEATURES;
        VkPhysicalDeviceFeatures2 features2{};
        features2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
        features2.pNext = &storage_features;
        vkGetPhysicalDeviceFeatures2(physical_device, &features2);
        fp64_supported = features2.features.shaderFloat64 == VK_TRUE;
        storage_8bit_supported = storage_features.storageBuffer8BitAccess == VK_TRUE;
        if (!storage_8bit_supported) {
            return set_error("the selected Vulkan device does not support storageBuffer8BitAccess");
        }

        std::vector<const char*> device_extensions;
        std::uint32_t device_extension_count = 0;
        vkEnumerateDeviceExtensionProperties(physical_device, nullptr, &device_extension_count, nullptr);
        std::vector<VkExtensionProperties> device_extensions_available(device_extension_count);
        if (device_extension_count > 0) {
            vkEnumerateDeviceExtensionProperties(physical_device, nullptr, &device_extension_count,
                                                 device_extensions_available.data());
        }
        for (const VkExtensionProperties& extension : device_extensions_available) {
            if (std::strcmp(extension.extensionName, portability_subset_extension) == 0) {
                device_extensions.push_back(portability_subset_extension);
            }
        }

        const float priority = 1.0F;
        VkDeviceQueueCreateInfo queue_info{};
        queue_info.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
        queue_info.queueFamilyIndex = queue_family;
        queue_info.queueCount = 1;
        queue_info.pQueuePriorities = &priority;

        VkPhysicalDeviceFeatures enabled_features{};
        enabled_features.shaderFloat64 = fp64_supported ? VK_TRUE : VK_FALSE;
        VkPhysicalDevice8BitStorageFeatures enabled_storage_features{};
        enabled_storage_features.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_8BIT_STORAGE_FEATURES;
        enabled_storage_features.storageBuffer8BitAccess = VK_TRUE;

        VkDeviceCreateInfo device_info{};
        device_info.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
        device_info.pNext = &enabled_storage_features;
        device_info.queueCreateInfoCount = 1;
        device_info.pQueueCreateInfos = &queue_info;
        device_info.pEnabledFeatures = &enabled_features;
        device_info.enabledExtensionCount = static_cast<std::uint32_t>(device_extensions.size());
        device_info.ppEnabledExtensionNames = device_extensions.empty() ? nullptr : device_extensions.data();
        result = vkCreateDevice(physical_device, &device_info, nullptr, &device);
        if (result != VK_SUCCESS) {
            return set_error("vkCreateDevice failed: " + std::string(vk_result_name(result)));
        }
        vkGetDeviceQueue(device, queue_family, 0, &queue);

        VkCommandPoolCreateInfo pool_info{};
        pool_info.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
        pool_info.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT | VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;
        pool_info.queueFamilyIndex = queue_family;
        result = vkCreateCommandPool(device, &pool_info, nullptr, &command_pool);
        if (result != VK_SUCCESS) {
            return set_error("vkCreateCommandPool failed: " + std::string(vk_result_name(result)));
        }

        VkCommandBufferAllocateInfo command_info{};
        command_info.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
        command_info.commandPool = command_pool;
        command_info.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        command_info.commandBufferCount = 1;
        result = vkAllocateCommandBuffers(device, &command_info, &command_buffer);
        if (result != VK_SUCCESS) {
            return set_error("vkAllocateCommandBuffers failed: " + std::string(vk_result_name(result)));
        }

        VkFenceCreateInfo fence_info{};
        fence_info.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
        result = vkCreateFence(device, &fence_info, nullptr, &fence);
        if (result != VK_SUCCESS) {
            return set_error("vkCreateFence failed: " + std::string(vk_result_name(result)));
        }

        std::array<VkDescriptorSetLayoutBinding, buffer_count> bindings{};
        for (int index = 0; index < buffer_count; ++index) {
            bindings[index].binding = static_cast<std::uint32_t>(index);
            bindings[index].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
            bindings[index].descriptorCount = 1;
            bindings[index].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
        }
        VkDescriptorSetLayoutCreateInfo layout_info{};
        layout_info.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
        layout_info.bindingCount = static_cast<std::uint32_t>(bindings.size());
        layout_info.pBindings = bindings.data();
        result = vkCreateDescriptorSetLayout(device, &layout_info, nullptr, &descriptor_set_layout);
        if (result != VK_SUCCESS) {
            return set_error("vkCreateDescriptorSetLayout failed: " + std::string(vk_result_name(result)));
        }

        VkDescriptorPoolSize pool_size{};
        pool_size.type = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        pool_size.descriptorCount = buffer_count;
        VkDescriptorPoolCreateInfo descriptor_pool_info{};
        descriptor_pool_info.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
        descriptor_pool_info.maxSets = 1;
        descriptor_pool_info.poolSizeCount = 1;
        descriptor_pool_info.pPoolSizes = &pool_size;
        result = vkCreateDescriptorPool(device, &descriptor_pool_info, nullptr, &descriptor_pool);
        if (result != VK_SUCCESS) {
            return set_error("vkCreateDescriptorPool failed: " + std::string(vk_result_name(result)));
        }

        VkDescriptorSetAllocateInfo allocate_set_info{};
        allocate_set_info.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
        allocate_set_info.descriptorPool = descriptor_pool;
        allocate_set_info.descriptorSetCount = 1;
        allocate_set_info.pSetLayouts = &descriptor_set_layout;
        result = vkAllocateDescriptorSets(device, &allocate_set_info, &descriptor_set);
        if (result != VK_SUCCESS) {
            return set_error("vkAllocateDescriptorSets failed: " + std::string(vk_result_name(result)));
        }

        VkPushConstantRange push_range{};
        push_range.stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
        push_range.offset = 0;
        push_range.size = sizeof(PushConstants);
        VkPipelineLayoutCreateInfo pipeline_layout_info{};
        pipeline_layout_info.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
        pipeline_layout_info.setLayoutCount = 1;
        pipeline_layout_info.pSetLayouts = &descriptor_set_layout;
        pipeline_layout_info.pushConstantRangeCount = 1;
        pipeline_layout_info.pPushConstantRanges = &push_range;
        result = vkCreatePipelineLayout(device, &pipeline_layout_info, nullptr, &pipeline_layout);
        if (result != VK_SUCCESS) {
            return set_error("vkCreatePipelineLayout failed: " + std::string(vk_result_name(result)));
        }

        if (!create_shader_module(mandelbrot::vulkan::mandelbrot_f32_spv,
                                  mandelbrot::vulkan::mandelbrot_f32_spv_size, shader_f32) ||
            !create_shader_module(mandelbrot::vulkan::mandelbrot_f64_spv,
                                  mandelbrot::vulkan::mandelbrot_f64_spv_size, shader_f64)) {
            return false;
        }
        if (!create_pipeline(shader_f32, pipeline_f32)) {
            return false;
        }
        if (fp64_supported && !create_pipeline(shader_f64, pipeline_f64)) {
            return false;
        }
        return true;
    }

    auto create_shader_module(const std::uint32_t* data, std::size_t size, VkShaderModule& module) -> bool {
        VkShaderModuleCreateInfo module_info{};
        module_info.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
        module_info.codeSize = size;
        module_info.pCode = data;
        const VkResult result = vkCreateShaderModule(device, &module_info, nullptr, &module);
        if (result != VK_SUCCESS) {
            return set_error("vkCreateShaderModule failed: " + std::string(vk_result_name(result)));
        }
        return true;
    }

    auto create_pipeline(VkShaderModule module, VkPipeline& pipeline) -> bool {
        VkPipelineShaderStageCreateInfo stage_info{};
        stage_info.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        stage_info.stage = VK_SHADER_STAGE_COMPUTE_BIT;
        stage_info.module = module;
        stage_info.pName = "main";
        VkComputePipelineCreateInfo pipeline_info{};
        pipeline_info.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO;
        pipeline_info.stage = stage_info;
        pipeline_info.layout = pipeline_layout;
        const VkResult result = vkCreateComputePipelines(device, VK_NULL_HANDLE, 1, &pipeline_info, nullptr, &pipeline);
        if (result != VK_SUCCESS) {
            return set_error("vkCreateComputePipelines failed: " + std::string(vk_result_name(result)));
        }
        return true;
    }

    auto destroy_resources() -> void {
        if (device == VK_NULL_HANDLE) {
            return;
        }
        for (int index = 0; index < buffer_count; ++index) {
            if (buffers[index] != VK_NULL_HANDLE) {
                vkDestroyBuffer(device, buffers[index], nullptr);
                buffers[index] = VK_NULL_HANDLE;
            }
            if (memories[index] != VK_NULL_HANDLE) {
                vkFreeMemory(device, memories[index], nullptr);
                memories[index] = VK_NULL_HANDLE;
            }
        }
        if (upload_staging != VK_NULL_HANDLE) {
            vkDestroyBuffer(device, upload_staging, nullptr);
            upload_staging = VK_NULL_HANDLE;
        }
        if (upload_staging_memory != VK_NULL_HANDLE) {
            vkFreeMemory(device, upload_staging_memory, nullptr);
            upload_staging_memory = VK_NULL_HANDLE;
        }
        upload_mapped = nullptr;
        if (download_staging != VK_NULL_HANDLE) {
            vkDestroyBuffer(device, download_staging, nullptr);
            download_staging = VK_NULL_HANDLE;
        }
        if (download_staging_memory != VK_NULL_HANDLE) {
            vkFreeMemory(device, download_staging_memory, nullptr);
            download_staging_memory = VK_NULL_HANDLE;
        }
        download_mapped = nullptr;
        r_size = 0;
        i_size = 0;
        color_size = 0;
        iteration_size = 0;
        color_map_size = 0;
        resources_ready = false;
    }

    auto ensure_resources(const FrameJob& job) -> bool {
        if (resources_ready && resource_width == job.width && resource_height >= job.height &&
            resource_max_iterations == job.max_iterations) {
            return true;
        }
        if (device == VK_NULL_HANDLE) {
            return set_error("Vulkan device is not initialized");
        }
        if (job.width <= 0 || job.height <= 0 || job.max_iterations <= 0 || job.color_map == nullptr) {
            return set_error("invalid frame job");
        }
        vkDeviceWaitIdle(device);
        destroy_resources();
        resource_width = job.width;
        resource_height = job.height;
        resource_max_iterations = job.max_iterations;

        const VkDeviceSize width = static_cast<VkDeviceSize>(job.width);
        const VkDeviceSize height = static_cast<VkDeviceSize>(job.height);
        const VkDeviceSize pixels = width * height;
        if (pixels > std::numeric_limits<VkDeviceSize>::max() / 4) {
            return set_error("frame is too large for Vulkan buffers");
        }
        r_size = width * sizeof(double);
        i_size = height * sizeof(double);
        color_size = pixels * 3;
        iteration_size = pixels * 4;
        color_map_size = (static_cast<VkDeviceSize>(job.max_iterations) + 1) * 4;
        const VkDeviceSize sizes[buffer_count] = {r_size, i_size, color_size, iteration_size, color_map_size};

        VkPhysicalDeviceProperties properties{};
        vkGetPhysicalDeviceProperties(physical_device, &properties);
        for (VkDeviceSize size : sizes) {
            if (size > properties.limits.maxStorageBufferRange) {
                return set_error("frame exceeds the device's maxStorageBufferRange");
            }
        }

        constexpr VkBufferUsageFlags input_usage =
            VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
        constexpr VkBufferUsageFlags output_usage =
            VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
        const VkBufferUsageFlags usages[buffer_count] = {
            input_usage, input_usage, output_usage, output_usage, input_usage
        };
        for (int index = 0; index < buffer_count; ++index) {
            void* unused_mapping = nullptr;
            if (!create_buffer(sizes[index], usages[index], VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,
                               false, buffers[index], memories[index], unused_mapping)) {
                destroy_resources();
                return false;
            }
        }

        const VkMemoryPropertyFlags staging_memory =
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
        if (!create_buffer(r_size + i_size + color_map_size,
                           VK_BUFFER_USAGE_TRANSFER_SRC_BIT, staging_memory, true,
                           upload_staging, upload_staging_memory, upload_mapped) ||
            !create_buffer(color_size + iteration_size,
                           VK_BUFFER_USAGE_TRANSFER_DST_BIT, staging_memory, true,
                           download_staging, download_staging_memory, download_mapped,
                           VK_MEMORY_PROPERTY_HOST_CACHED_BIT)) {
            destroy_resources();
            return false;
        }
        readback.resize(static_cast<std::size_t>(std::max(color_size, iteration_size)));

        std::array<VkDescriptorBufferInfo, buffer_count> buffer_infos{};
        std::array<VkWriteDescriptorSet, buffer_count> writes{};
        for (int index = 0; index < buffer_count; ++index) {
            buffer_infos[index].buffer = buffers[index];
            buffer_infos[index].offset = 0;
            buffer_infos[index].range = VK_WHOLE_SIZE;
            writes[index].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            writes[index].dstSet = descriptor_set;
            writes[index].dstBinding = static_cast<std::uint32_t>(index);
            writes[index].descriptorCount = 1;
            writes[index].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
            writes[index].pBufferInfo = &buffer_infos[index];
        }
        vkUpdateDescriptorSets(device, static_cast<std::uint32_t>(writes.size()), writes.data(), 0, nullptr);
        resources_ready = true;
        return true;
    }

    auto upload(const FrameJob& job) -> void {
        auto* const base = static_cast<std::uint8_t*>(upload_mapped);
        const std::size_t coordinate_size = job.float32 ? sizeof(float) : sizeof(double);
        std::memcpy(base, job.r_data, static_cast<std::size_t>(job.width) * coordinate_size);
        std::memcpy(base + r_size, job.i_data, static_cast<std::size_t>(job.height) * coordinate_size);
        auto* const packed_map = reinterpret_cast<std::uint32_t*>(base + r_size + i_size);
        for (int index = 0; index <= job.max_iterations; ++index) {
            const std::array<std::uint8_t, 3>& color = job.color_map[index];
            packed_map[index] = static_cast<std::uint32_t>(color[0]) |
                                (static_cast<std::uint32_t>(color[1]) << 8) |
                                (static_cast<std::uint32_t>(color[2]) << 16);
        }
    }

    auto render(const FrameJob& job) -> bool {
        using Clock = std::chrono::steady_clock;
        auto last_mark = Clock::now();
        const auto mark = [&](const char* label) {
            if (!profile) {
                return;
            }
            const auto now = Clock::now();
            std::fprintf(stderr, "[vulkan] %-10s %8.3f ms\n", label,
                         std::chrono::duration<double, std::milli>(now - last_mark).count());
            last_mark = now;
        };
        if (device == VK_NULL_HANDLE) {
            return set_error("Vulkan device is not initialized");
        }
        if (job.cancelled != nullptr && job.cancelled->load(std::memory_order_relaxed)) {
            return true;
        }
        if (!job.float32 && !fp64_supported) {
            return set_error("the selected Vulkan device does not support shaderFloat64");
        }
        if (!ensure_resources(job)) {
            return false;
        }
        mark("resources");
        upload(job);
        mark("upload");

        VkResult result = vkResetCommandBuffer(command_buffer, 0);
        if (result != VK_SUCCESS) {
            return set_error("vkResetCommandBuffer failed: " + std::string(vk_result_name(result)));
        }
        VkCommandBufferBeginInfo begin_info{};
        begin_info.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
        begin_info.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        result = vkBeginCommandBuffer(command_buffer, &begin_info);
        if (result != VK_SUCCESS) {
            return set_error("vkBeginCommandBuffer failed: " + std::string(vk_result_name(result)));
        }

        // Upload the per-frame inputs into device-local storage.
        const auto copy_buffer = [this](VkBuffer source, VkBuffer target, VkDeviceSize source_offset,
                                        VkDeviceSize target_offset, VkDeviceSize size) {
            VkBufferCopy region{};
            region.srcOffset = source_offset;
            region.dstOffset = target_offset;
            region.size = size;
            vkCmdCopyBuffer(command_buffer, source, target, 1, &region);
        };
        copy_buffer(upload_staging, buffers[r_buffer_index], 0, 0, r_size);
        copy_buffer(upload_staging, buffers[i_buffer_index], r_size, 0, i_size);
        copy_buffer(upload_staging, buffers[color_map_buffer_index], r_size + i_size, 0, color_map_size);

        VkMemoryBarrier upload_barrier{};
        upload_barrier.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
        upload_barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        upload_barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        vkCmdPipelineBarrier(command_buffer,
                             VK_PIPELINE_STAGE_TRANSFER_BIT,
                             VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                             0, 1, &upload_barrier, 0, nullptr, 0, nullptr);

        vkCmdBindPipeline(command_buffer, VK_PIPELINE_BIND_POINT_COMPUTE, job.float32 ? pipeline_f32 : pipeline_f64);
        vkCmdBindDescriptorSets(command_buffer, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline_layout, 0, 1,
                                &descriptor_set, 0, nullptr);
        const PushConstants push{
            static_cast<std::uint32_t>(job.width),
            static_cast<std::uint32_t>(job.height),
            static_cast<std::uint32_t>(job.max_iterations),
            static_cast<std::uint32_t>((job.iterations != nullptr ? 1U : 0U) |
                                       (job.color != nullptr ? 2U : 0U))
        };
        vkCmdPushConstants(command_buffer, pipeline_layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(push), &push);
        vkCmdDispatch(command_buffer,
                      (static_cast<std::uint32_t>(job.width) + workgroup_size - 1) / workgroup_size,
                      (static_cast<std::uint32_t>(job.height) + workgroup_size - 1) / workgroup_size,
                      1);

        VkMemoryBarrier compute_barrier{};
        compute_barrier.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
        compute_barrier.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
        compute_barrier.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
        vkCmdPipelineBarrier(command_buffer,
                             VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                             VK_PIPELINE_STAGE_TRANSFER_BIT,
                             0, 1, &compute_barrier, 0, nullptr, 0, nullptr);
        if (job.color != nullptr) {
            copy_buffer(buffers[color_buffer_index], download_staging, 0, 0, color_size);
        }
        if (job.iterations != nullptr) {
            copy_buffer(buffers[iteration_buffer_index], download_staging, 0, color_size, iteration_size);
        }

        VkMemoryBarrier host_barrier{};
        host_barrier.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
        host_barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        host_barrier.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
        vkCmdPipelineBarrier(command_buffer,
                             VK_PIPELINE_STAGE_TRANSFER_BIT,
                             VK_PIPELINE_STAGE_HOST_BIT,
                             0, 1, &host_barrier, 0, nullptr, 0, nullptr);

        result = vkEndCommandBuffer(command_buffer);
        if (result != VK_SUCCESS) {
            return set_error("vkEndCommandBuffer failed: " + std::string(vk_result_name(result)));
        }
        mark("record");

        VkSubmitInfo submit_info{};
        submit_info.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
        submit_info.commandBufferCount = 1;
        submit_info.pCommandBuffers = &command_buffer;
        result = vkResetFences(device, 1, &fence);
        if (result != VK_SUCCESS) {
            return set_error("vkResetFences failed: " + std::string(vk_result_name(result)));
        }
        result = vkQueueSubmit(queue, 1, &submit_info, fence);
        if (result != VK_SUCCESS) {
            return set_error("vkQueueSubmit failed: " + std::string(vk_result_name(result)));
        }
        result = vkWaitForFences(device, 1, &fence, VK_TRUE, std::numeric_limits<std::uint64_t>::max());
        if (result != VK_SUCCESS) {
            return set_error("vkWaitForFences failed: " + std::string(vk_result_name(result)));
        }
        mark("gpu");

        copy_outputs(job);
        mark("readback");
        return true;
    }

    auto measure_fp64_ratio() -> double {
        if (!fp64_supported) {
            return 0.0;
        }
        if (fp64_ratio_measured) {
            return fp64_ratio;
        }
        constexpr int size = 512;
        constexpr int max_iterations = 2000;
        const double delta = 4.0 / static_cast<double>(size);
        std::vector<double> r64(size);
        std::vector<double> i64(size);
        std::vector<float> r32(size);
        std::vector<float> i32(size);
        for (int index = 0; index < size; ++index) {
            const double real = (index - size / 2) * delta - 0.5;
            const double imaginary = (index - size / 2) * delta;
            r64[static_cast<std::size_t>(index)] = real;
            i64[static_cast<std::size_t>(index)] = imaginary;
            r32[static_cast<std::size_t>(index)] = static_cast<float>(real);
            i32[static_cast<std::size_t>(index)] = static_cast<float>(imaginary);
        }
        std::vector<std::array<std::uint8_t, 3>> color_map(
            static_cast<std::size_t>(max_iterations) + 1, std::array<std::uint8_t, 3>{0, 0, 0});

        FrameJob job{};
        job.width = size;
        job.height = size;
        job.max_iterations = max_iterations;
        job.color_map = color_map.data();

        const auto timed = [&](bool single) -> double {
            job.float32 = single;
            job.r_data = single ? static_cast<const void*>(r32.data()) : static_cast<const void*>(r64.data());
            job.i_data = single ? static_cast<const void*>(i32.data()) : static_cast<const void*>(i64.data());
            if (!render(job)) {
                return -1.0;
            }
            double best = std::numeric_limits<double>::infinity();
            for (int attempt = 0; attempt < 3; ++attempt) {
                const auto start = std::chrono::steady_clock::now();
                if (!render(job)) {
                    return -1.0;
                }
                const auto end = std::chrono::steady_clock::now();
                best = std::min(best, std::chrono::duration<double>(end - start).count());
            }
            return best;
        };

        const double fp32_seconds = timed(true);
        const double fp64_seconds = timed(false);
        destroy_resources();
        if (fp32_seconds <= 0.0 || fp64_seconds <= 0.0) {
            return 0.0;
        }
        fp64_ratio = fp32_seconds / fp64_seconds;
        fp64_ratio_measured = true;
        if (profile) {
            std::fprintf(stderr, "[vulkan] fp64/fp32 throughput ratio %.4f (fp32 %.3f ms, fp64 %.3f ms)\n",
                         fp64_ratio, fp32_seconds * 1000.0, fp64_seconds * 1000.0);
        }
        error.clear();
        return fp64_ratio;
    }

    auto copy_outputs(const FrameJob& job) -> void {
        if (job.color != nullptr) {
            std::memcpy(readback.data(), download_mapped, static_cast<std::size_t>(color_size));
            for (int row = 0; row < job.height; ++row) {
                std::uint8_t* target = job.color + static_cast<std::size_t>(row) * job.color_stride;
                const std::uint8_t* source = readback.data() + static_cast<std::size_t>(row) * job.width * 3;
                std::memcpy(target, source, static_cast<std::size_t>(job.width) * 3);
            }
        }
        if (job.iterations != nullptr) {
            const auto* mapped_iterations = static_cast<const std::uint8_t*>(download_mapped) + color_size;
            std::memcpy(readback.data(), mapped_iterations, static_cast<std::size_t>(iteration_size));
            for (int row = 0; row < job.height; ++row) {
                std::uint8_t* target = reinterpret_cast<std::uint8_t*>(job.iterations) +
                                       static_cast<std::size_t>(row) * job.iterations_stride;
                const std::uint8_t* source = readback.data() +
                                             static_cast<std::size_t>(row) * job.width * sizeof(std::int32_t);
                std::memcpy(target, source, static_cast<std::size_t>(job.width) * sizeof(std::int32_t));
            }
        }
    }

    auto destroy() -> void {
        if (device != VK_NULL_HANDLE) {
            vkDeviceWaitIdle(device);
            destroy_resources();
            if (pipeline_f32 != VK_NULL_HANDLE) vkDestroyPipeline(device, pipeline_f32, nullptr);
            if (pipeline_f64 != VK_NULL_HANDLE) vkDestroyPipeline(device, pipeline_f64, nullptr);
            if (shader_f32 != VK_NULL_HANDLE) vkDestroyShaderModule(device, shader_f32, nullptr);
            if (shader_f64 != VK_NULL_HANDLE) vkDestroyShaderModule(device, shader_f64, nullptr);
            if (pipeline_layout != VK_NULL_HANDLE) vkDestroyPipelineLayout(device, pipeline_layout, nullptr);
            if (descriptor_pool != VK_NULL_HANDLE) vkDestroyDescriptorPool(device, descriptor_pool, nullptr);
            if (descriptor_set_layout != VK_NULL_HANDLE) vkDestroyDescriptorSetLayout(device, descriptor_set_layout, nullptr);
            if (fence != VK_NULL_HANDLE) vkDestroyFence(device, fence, nullptr);
            if (command_pool != VK_NULL_HANDLE) vkDestroyCommandPool(device, command_pool, nullptr);
            vkDestroyDevice(device, nullptr);
            device = VK_NULL_HANDLE;
        }
        if (instance != VK_NULL_HANDLE) {
            vkDestroyInstance(instance, nullptr);
            instance = VK_NULL_HANDLE;
        }
    }
};

VulkanBackend::VulkanBackend(std::unique_ptr<Impl> impl): impl_(std::move(impl)) {
}

VulkanBackend::~VulkanBackend() = default;

auto VulkanBackend::create(int device_index) -> std::unique_ptr<VulkanBackend> {
    std::string ignored;
    return create_with_error(device_index, ignored);
}

auto VulkanBackend::create_with_error(int device_index, std::string& error) -> std::unique_ptr<VulkanBackend> {
    auto impl = std::make_unique<Impl>();
    if (!impl->init(device_index)) {
        error = impl->error;
        return nullptr;
    }
    return std::unique_ptr<VulkanBackend>(new VulkanBackend(std::move(impl)));
}

auto VulkanBackend::render(const FrameJob& job) -> bool {
    return impl_->render(job);
}

auto VulkanBackend::name() const -> const char* {
    return "vulkan";
}

auto VulkanBackend::device_name() const -> const char* {
    return impl_->device_name_text.c_str();
}

auto VulkanBackend::device_index() const -> int {
    return impl_->device_index;
}

auto VulkanBackend::tile_rows(int width, int height) const -> int {
    if (width <= 0 || height <= 0) {
        return height;
    }
    if (impl_->tile_rows_override > 0) {
        return std::min(impl_->tile_rows_override, height);
    }
    // Device + staging/readback buffers are roughly 3x the visible output;
    // leave headroom in the device-local heap for driver allocations.
    const double per_row = static_cast<double>(width) * 7.0 + 64.0;
    const double rows = static_cast<double>(impl_->tile_budget_bytes) / (per_row * 3.0);
    return std::clamp(static_cast<int>(rows), 1, height);
}

auto VulkanBackend::supports_fp64() const -> bool {
    return impl_->fp64_supported;
}

auto VulkanBackend::is_discrete_gpu() const -> bool {
    return impl_->discrete_gpu;
}

auto VulkanBackend::measure_fp64_ratio() -> double {
    return impl_->measure_fp64_ratio();
}

auto VulkanBackend::last_error() const -> const char* {
    return impl_->error.c_str();
}
