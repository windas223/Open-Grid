#pragma once

#include "SGVulkanEquationShader.h"
#ifndef VK_NO_PROTOTYPES
#define VK_NO_PROTOTYPES
#define SG_VK_UNDEF_NO_PROTOTYPES
#endif
#include "../ThirdParty/Vulkan/vulkan_core.h"
#ifdef SG_VK_UNDEF_NO_PROTOTYPES
#undef VK_NO_PROTOTYPES
#undef SG_VK_UNDEF_NO_PROTOTYPES
#endif
#include <algorithm>
#include <array>
#include <chrono>
#include <cstring>
#include <functional>
#include <limits>
#include <span>
#include <string>
#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#elif defined(__linux__)
#include <dlfcn.h>
#endif

namespace sg::vulkan
{
enum class Backend { automatic, cpu, vulkan, hybrid };

struct Telemetry
{
    std::string device, status;
    uint64_t deviceHeapBytes = 0, poolBytes = 0, driverUsed = 0, driverBudget = 0;
    uint32_t vendor = 0;
    bool fp64 = false, fp16 = false, dispatchOnDeviceLocal = false;
    double dispatchMs = -1, wallMs = -1;
};

class Context
{
public:
    using ReadCache = std::function<std::vector<uint8_t>()>;
    using WriteCache = std::function<void (std::span<const uint8_t>)>;
    explicit Context (ReadCache read = {}, WriteCache write = {})
        : readCache (std::move (read)), writeCache (std::move (write)) {}
    ~Context() { reset(); }
    Context (const Context&) = delete;
    Context& operator= (const Context&) = delete;
    const Telemetry& info() const { return metrics; }
    bool recoverResearchDevice() { reset(); attempted = false; return available(); }
    void refreshMemory()
    {
        if (! memoryBudgetQuery || ! physical) return;
        VkPhysicalDeviceMemoryBudgetPropertiesEXT budget { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MEMORY_BUDGET_PROPERTIES_EXT };
        VkPhysicalDeviceMemoryProperties2 props { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MEMORY_PROPERTIES_2 };
        props.pNext = &budget;
        memoryBudgetQuery (physical, &props);
        metrics.driverUsed = metrics.driverBudget = 0;
        for (uint32_t i = 0; i < props.memoryProperties.memoryHeapCount; ++i)
            if (props.memoryProperties.memoryHeaps[i].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT)
            {
                metrics.driverUsed += budget.heapUsage[i];
                metrics.driverBudget += budget.heapBudget[i];
            }
    }

    bool available()
    {
        if (pipeline) return true;
        if (attempted) return false;
        attempted = true;
        if (initialize()) return true;
        const auto retry = lost;
        reset();
        attempted = ! retry;
        return false;
    }

    // Called exclusively from the research worker. The queue runs asynchronously.
    // Cancellation discards results after the fence owns the submitted memory again.
    bool evaluate (std::span<const uint32_t> input, std::span<uint32_t> output, uint32_t count,
                   uint64_t budget, const std::function<bool()>& stop, const std::function<void()>& overlap = {})
    {
        if (count == 0 || count > 256 || input.size() != 1 + samples + count * recordWords
            || input.front() != count || output.size() != count * samples) return false;
        return dispatch (Kernel::equation, input, output, count, budget, stop, overlap);
    }

    bool evaluateTyped (std::span<const uint32_t> input, std::span<uint32_t> output, uint32_t count,
                        uint64_t budget, const std::function<bool()>& stop, bool recurrent = false)
    {
        if (!count || count > 256 || input.size() != 1 + samples + count * typedRecord
            || input.front() != count || output.size() != count * samples) return false;
        return dispatch (recurrent ? Kernel::recurrentGraph : Kernel::typedGraph, input, output, count, budget, stop, {});
    }

    bool evaluateGradient (std::span<const uint32_t> input, std::span<uint32_t> output, uint32_t count,
                           uint64_t budget, const std::function<bool()>& stop)
    {
        if (count == 0 || count > 256 || input.size() != 1 + samples + count * recordWords
            || input.front() != count || output.size() != count * samples * 3) return false;
        return dispatch (Kernel::equationGradient, input, output, count, budget, stop, {});
    }

    bool evaluateKernel (Kernel kernel, std::span<const uint32_t> input, std::span<uint32_t> output,
                         uint64_t budget, const std::function<bool()>& stop)
    {
        switch (kernel)
        {
            case Kernel::mutatorGradient:
                if(input.size()!=417+samples*25 || output.size()!=samples*417) return false;
                break;
            case Kernel::mutatorInference:
                if(input.size()!=417+samples*24 || output.size()!=samples) return false;
                break;
            case Kernel::neuralGradient:
            case Kernel::neuralInference:
                if (input.size() != neuralHeader + samples * neuralInput
                    || output.size() != samples * (kernel == Kernel::neuralGradient ? neuralOutput : 1)) return false;
                break;
            case Kernel::panelFFT:
                if (input.empty() || ! std::has_single_bit (input.front()) || input.front() > panelBins / 2
                    || input.size() != 1 + panelBins * 2 + input.front() * 2 || output.size() != panelBins * 2) return false;
                break;
            case Kernel::fftStage:
                if (input.empty() || ! std::has_single_bit (input.front()) || input.front() > samples / 2
                    || input.size() != 1 + samples * 2 + input.front() * 2 || output.size() != samples * 2) return false;
                break;
            default: return false;
        }
        return dispatch (kernel, input, output, 1, budget, stop, {});
    }

private:
    bool dispatch (Kernel kernel, std::span<const uint32_t> input, std::span<uint32_t> output, uint32_t count,
                   uint64_t budget, const std::function<bool()>& stop, const std::function<void()>& overlap)
    {
        if (stop()) return false;
        if (budget < metrics.poolBytes) releaseBuffer();
        metrics.dispatchMs = metrics.wallMs = -1;
        const auto start = std::chrono::steady_clock::now();
        if (! available()) return false;
        auto activePipeline = pipeline;
        if (kernel != Kernel::equation)
        {
            auto& current = extraPipelines[static_cast<size_t> (kernel) - 1];
            if (! current && ! createKernel (kernel, current)) return lost ? recover() : false;
            activePipeline = current;
        }
        const auto required = (input.size() + output.size()) * sizeof (uint32_t);
        if (required > budget) { metrics.status = "Equation batch exceeds memory budget"; return false; }
        if (! ensureBuffer (required, budget)) return false;
        std::memcpy (mapping, input.data(), input.size_bytes());
        VkDescriptorBufferInfo range { buffer, 0, required };
        VkWriteDescriptorSet write { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET };
        write.dstSet = descriptors;
        write.descriptorCount = 1;
        write.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        write.pBufferInfo = &range;
        vkUpdateDescriptorSets (device, 1, &write, 0, nullptr);
        if (! check (vkResetCommandPool (device, commands, 0), "reset command pool")
            || ! check (vkResetFences (device, 1, &fence), "reset fence")) return recover();
        VkCommandBufferBeginInfo begin { VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
        begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        if (! check (vkBeginCommandBuffer (command, &begin), "begin command buffer")) return recover();
        if (timestamps)
        {
            vkCmdResetQueryPool (command, timestamps, 0, 2);
            vkCmdWriteTimestamp (command, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, timestamps, 0);
        }
        vkCmdBindPipeline (command, VK_PIPELINE_BIND_POINT_COMPUTE, activePipeline);
        vkCmdBindDescriptorSets (command, VK_PIPELINE_BIND_POINT_COMPUTE, layout, 0, 1, &descriptors, 0, nullptr);
        vkCmdDispatch (command, kernel == Kernel::recurrentGraph ? 1 : (kernel == Kernel::panelFFT ? panelBins : samples) / groupSize, count, 1);
        if (timestamps) vkCmdWriteTimestamp (command, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, timestamps, 1);
        VkMemoryBarrier hostRead { VK_STRUCTURE_TYPE_MEMORY_BARRIER };
        hostRead.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
        hostRead.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
        vkCmdPipelineBarrier (command, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_HOST_BIT,
                              0, 1, &hostRead, 0, nullptr, 0, nullptr);
        if (! check (vkEndCommandBuffer (command), "end command buffer")) return recover();
        if (stop()) return false;
        VkSubmitInfo submit { VK_STRUCTURE_TYPE_SUBMIT_INFO };
        submit.commandBufferCount = 1;
        submit.pCommandBuffers = &command;
        if (! check (vkQueueSubmit (queue, 1, &submit, fence), "submit dispatch")) return recover();
        if (overlap) overlap();
        bool cancelled = false;
        for (;;)
        {
            const auto result = vkWaitForFences (device, 1, &fence, VK_TRUE, 1000000);
            cancelled |= stop();
            if (result == VK_TIMEOUT) continue;
            if (! check (result, "wait for dispatch"))
            {
                vkDeviceWaitIdle (device);
                return recover();
            }
            break;
        }
        if (cancelled) return false;
        if (timestamps)
        {
            std::array<uint64_t, 2> ticks {};
            if (vkGetQueryPoolResults (device, timestamps, 0, 2, sizeof (ticks), ticks.data(),
                                       sizeof (uint64_t), VK_QUERY_RESULT_64_BIT) == VK_SUCCESS)
            {
                const auto mask = timestampBits == 64 ? std::numeric_limits<uint64_t>::max()
                                                      : (uint64_t (1) << timestampBits) - 1;
                metrics.dispatchMs = double ((ticks[1] - ticks[0]) & mask) * timestampPeriod / 1e6;
            }
        }
        const auto* memoryStart = static_cast<const uint8_t*> (mapping);
        std::memcpy (output.data(), memoryStart + input.size_bytes(), output.size_bytes());
        metrics.wallMs = std::chrono::duration<double, std::milli> (std::chrono::steady_clock::now() - start).count();
        metrics.status = "Vulkan dispatch completed";
        refreshMemory();
        return true;
    }

private:
    bool check (VkResult result, const char* action)
    {
        if (result == VK_SUCCESS) return true;
        lost = result == VK_ERROR_DEVICE_LOST;
        metrics.status = std::string (action) + " (VkResult " + std::to_string (result) + ")";
        return false;
    }

    bool recover()
    {
        const bool retry = lost;
        reset();
        attempted = ! retry;
        return false;
    }

    bool initialize()
    {
        metrics = {};
        metrics.status = "Vulkan loader unavailable";
#if defined(_WIN32)
        library = LoadLibraryExW (L"vulkan-1.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (library) getInstance = reinterpret_cast<PFN_vkGetInstanceProcAddr> (GetProcAddress (library, "vkGetInstanceProcAddr"));
#elif defined(__linux__)
        library = dlopen ("libvulkan.so.1", RTLD_NOW | RTLD_LOCAL);
        if (library) getInstance = reinterpret_cast<PFN_vkGetInstanceProcAddr> (dlsym (library, "vkGetInstanceProcAddr"));
#endif
        if (! getInstance) return false;
        const auto create = reinterpret_cast<PFN_vkCreateInstance> (getInstance (nullptr, "vkCreateInstance"));
        const auto version = reinterpret_cast<PFN_vkEnumerateInstanceVersion> (getInstance (nullptr, "vkEnumerateInstanceVersion"));
        uint32_t supportedVersion = VK_API_VERSION_1_0;
        if (version) version (&supportedVersion);
        const uint32_t api = std::min (supportedVersion, VK_API_VERSION_1_2);
        VkApplicationInfo app { VK_STRUCTURE_TYPE_APPLICATION_INFO };
        app.pApplicationName = "Open Grid DSP Lab";
        app.apiVersion = api;
        VkInstanceCreateInfo ci { VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO };
        ci.pApplicationInfo = &app;
        if (! create || ! check (create (&ci, nullptr, &instance), "create Vulkan instance")) return false;
        metrics.status = "Required Vulkan entry points are unavailable";
#define SG_VK_INSTANCE(name) name = reinterpret_cast<PFN_##name> (getInstance (instance, #name)); if (! name) return false;
        SG_VK_INSTANCE (vkDestroyInstance)
        SG_VK_INSTANCE (vkGetDeviceProcAddr)
        SG_VK_INSTANCE (vkEnumeratePhysicalDevices)
        SG_VK_INSTANCE (vkGetPhysicalDeviceProperties)
        SG_VK_INSTANCE (vkGetPhysicalDeviceFeatures)
        SG_VK_INSTANCE (vkGetPhysicalDeviceQueueFamilyProperties)
        SG_VK_INSTANCE (vkGetPhysicalDeviceMemoryProperties)
        SG_VK_INSTANCE (vkCreateDevice)
#undef SG_VK_INSTANCE
        uint32_t count = 0;
        if (! check (vkEnumeratePhysicalDevices (instance, &count, nullptr), "enumerate devices") || count == 0)
        {
            metrics.status = "No Vulkan compute device found";
            return false;
        }
        std::vector<VkPhysicalDevice> devices (count);
        if (! check (vkEnumeratePhysicalDevices (instance, &count, devices.data()), "enumerate devices")) return false;
        int best = -1;
        for (auto gpu : devices)
        {
            VkPhysicalDeviceProperties p {};
            vkGetPhysicalDeviceProperties (gpu, &p);
            if (p.deviceType == VK_PHYSICAL_DEVICE_TYPE_CPU || p.limits.maxComputeWorkGroupInvocations < groupSize
                || p.limits.maxComputeWorkGroupSize[0] < groupSize || p.limits.maxComputeWorkGroupCount[1] < 256) continue;
            uint32_t families = 0;
            vkGetPhysicalDeviceQueueFamilyProperties (gpu, &families, nullptr);
            std::vector<VkQueueFamilyProperties> properties (families);
            vkGetPhysicalDeviceQueueFamilyProperties (gpu, &families, properties.data());
            for (uint32_t i = 0; i < families; ++i)
            {
                if (! properties[i].queueCount || (properties[i].queueFlags & VK_QUEUE_COMPUTE_BIT) == 0) continue;
                const int score = 4 * (p.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU)
                    + 2 * ((properties[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) == 0)
                    + int (properties[i].timestampValidBits != 0);
                if (score <= best) continue;
                best = score; physical = gpu; physicalProps = p; family = i;
                timestampBits = properties[i].timestampValidBits;
            }
        }
        if (! physical) { metrics.status = "No compatible hardware compute queue"; return false; }
        VkPhysicalDeviceFeatures features {};
        vkGetPhysicalDeviceFeatures (physical, &features);
        metrics.fp64 = features.shaderFloat64 == VK_TRUE;
        if (api >= VK_API_VERSION_1_2 && physicalProps.apiVersion >= VK_API_VERSION_1_2)
        {
            const auto getFeatures = reinterpret_cast<PFN_vkGetPhysicalDeviceFeatures2> (getInstance (instance, "vkGetPhysicalDeviceFeatures2"));
            if (getFeatures)
            {
                VkPhysicalDeviceVulkan12Features newer { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES };
                VkPhysicalDeviceFeatures2 extended { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2 };
                extended.pNext = &newer;
                getFeatures (physical, &extended);
                metrics.fp16 = newer.shaderFloat16 == VK_TRUE;
            }
        }
        timestampPeriod = physicalProps.limits.timestampPeriod;
        metrics.device = physicalProps.deviceName;
        metrics.vendor = physicalProps.vendorID;
        vkGetPhysicalDeviceMemoryProperties (physical, &memoryProps);
        for (uint32_t i = 0; i < memoryProps.memoryHeapCount; ++i)
            if (memoryProps.memoryHeaps[i].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT)
                metrics.deviceHeapBytes += memoryProps.memoryHeaps[i].size;
        if (api >= VK_API_VERSION_1_1 && physicalProps.apiVersion >= VK_API_VERSION_1_1)
        {
            const auto extensions = reinterpret_cast<PFN_vkEnumerateDeviceExtensionProperties> (
                getInstance (instance, "vkEnumerateDeviceExtensionProperties"));
            uint32_t extensionCount = 0;
            if (extensions && extensions (physical, nullptr, &extensionCount, nullptr) == VK_SUCCESS)
            {
                std::vector<VkExtensionProperties> entries (extensionCount);
                if (extensions (physical, nullptr, &extensionCount, entries.data()) == VK_SUCCESS
                    && std::any_of (entries.begin(), entries.end(), [](const auto& entry)
                       { return std::strcmp (entry.extensionName, VK_EXT_MEMORY_BUDGET_EXTENSION_NAME) == 0; }))
                    memoryBudgetQuery = reinterpret_cast<PFN_vkGetPhysicalDeviceMemoryProperties2> (
                        getInstance (instance, "vkGetPhysicalDeviceMemoryProperties2"));
            }
        }
        const float priority = 0.5f;
        VkDeviceQueueCreateInfo qc { VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO };
        qc.queueFamilyIndex = family;
        qc.queueCount = 1;
        qc.pQueuePriorities = &priority;
        VkDeviceCreateInfo dc { VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO };
        dc.queueCreateInfoCount = 1;
        dc.pQueueCreateInfos = &qc;
        if (! check (vkCreateDevice (physical, &dc, nullptr, &device), "create compute device")) return false;
        if (! loadDevice()) return false;
        vkGetDeviceQueue (device, family, 0, &queue);
        refreshMemory();
        return createPipeline();
    }

#define SG_VK_DEVICE_FUNCTIONS(X) \
    X(vkDestroyDevice) X(vkDeviceWaitIdle) X(vkGetDeviceQueue) X(vkCreateDescriptorSetLayout) X(vkDestroyDescriptorSetLayout) \
    X(vkCreatePipelineLayout) X(vkDestroyPipelineLayout) X(vkCreateShaderModule) X(vkDestroyShaderModule) \
    X(vkCreatePipelineCache) X(vkDestroyPipelineCache) X(vkGetPipelineCacheData) X(vkCreateComputePipelines) X(vkDestroyPipeline) \
    X(vkCreateDescriptorPool) X(vkDestroyDescriptorPool) X(vkAllocateDescriptorSets) X(vkUpdateDescriptorSets) \
    X(vkCreateCommandPool) X(vkDestroyCommandPool) X(vkAllocateCommandBuffers) X(vkResetCommandPool) \
    X(vkCreateFence) X(vkDestroyFence) X(vkResetFences) X(vkWaitForFences) X(vkBeginCommandBuffer) X(vkEndCommandBuffer) \
    X(vkCreateQueryPool) X(vkDestroyQueryPool) X(vkGetQueryPoolResults) X(vkCmdResetQueryPool) X(vkCmdWriteTimestamp) \
    X(vkCmdBindPipeline) X(vkCmdBindDescriptorSets) X(vkCmdDispatch) X(vkCmdPipelineBarrier) X(vkQueueSubmit) \
    X(vkCreateBuffer) X(vkDestroyBuffer) X(vkGetBufferMemoryRequirements) X(vkAllocateMemory) X(vkFreeMemory) \
    X(vkBindBufferMemory) X(vkMapMemory) X(vkUnmapMemory)

    bool loadDevice()
    {
#define SG_VK_LOAD(name) name = reinterpret_cast<PFN_##name> (vkGetDeviceProcAddr (device, #name)); if (! name) return false;
        SG_VK_DEVICE_FUNCTIONS (SG_VK_LOAD)
#undef SG_VK_LOAD
        return true;
    }

    bool createPipeline()
    {
        VkDescriptorSetLayoutBinding binding { 0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr };
        VkDescriptorSetLayoutCreateInfo descriptorsInfo { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO };
        descriptorsInfo.bindingCount = 1;
        descriptorsInfo.pBindings = &binding;
        if (! check (vkCreateDescriptorSetLayout (device, &descriptorsInfo, nullptr, &setLayout), "create descriptor layout")) return false;
        VkPipelineLayoutCreateInfo layoutInfo { VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO };
        layoutInfo.setLayoutCount = 1;
        layoutInfo.pSetLayouts = &setLayout;
        if (! check (vkCreatePipelineLayout (device, &layoutInfo, nullptr, &layout), "create pipeline layout")) return false;
        auto initial = readCache ? readCache() : std::vector<uint8_t> {};
        VkPipelineCacheHeaderVersionOne header {};
        if (initial.size() >= sizeof (header)) std::memcpy (&header, initial.data(), sizeof (header));
        if (header.headerSize != sizeof (header) || header.headerVersion != VK_PIPELINE_CACHE_HEADER_VERSION_ONE
            || header.vendorID != physicalProps.vendorID || header.deviceID != physicalProps.deviceID
            || std::memcmp (header.pipelineCacheUUID, physicalProps.pipelineCacheUUID, VK_UUID_SIZE) != 0)
            initial.clear();
        VkPipelineCacheCreateInfo cacheInfo { VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO };
        cacheInfo.initialDataSize = initial.size();
        cacheInfo.pInitialData = initial.empty() ? nullptr : initial.data();
        auto status = vkCreatePipelineCache (device, &cacheInfo, nullptr, &cache);
        if (status != VK_SUCCESS && ! initial.empty() && status != VK_ERROR_DEVICE_LOST)
        {
            cacheInfo.initialDataSize = 0;
            cacheInfo.pInitialData = nullptr;
            status = vkCreatePipelineCache (device, &cacheInfo, nullptr, &cache);
        }
        if (! check (status, "create pipeline cache")) return false;
        if (! createKernel (Kernel::equation, pipeline)) return false;
        VkDescriptorPoolSize size { VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1 };
        VkDescriptorPoolCreateInfo poolInfo { VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO };
        poolInfo.maxSets = 1;
        poolInfo.poolSizeCount = 1;
        poolInfo.pPoolSizes = &size;
        if (! check (vkCreateDescriptorPool (device, &poolInfo, nullptr, &descriptorPool), "create descriptor pool")) return false;
        VkDescriptorSetAllocateInfo alloc { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO };
        alloc.descriptorPool = descriptorPool; alloc.descriptorSetCount = 1; alloc.pSetLayouts = &setLayout;
        if (! check (vkAllocateDescriptorSets (device, &alloc, &descriptors), "allocate descriptors")) return false;
        VkCommandPoolCreateInfo commandsInfo { VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO };
        commandsInfo.queueFamilyIndex = family;
        if (! check (vkCreateCommandPool (device, &commandsInfo, nullptr, &commands), "create command pool")) return false;
        VkCommandBufferAllocateInfo cmdInfo { VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO };
        cmdInfo.commandPool = commands;
        cmdInfo.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        cmdInfo.commandBufferCount = 1;
        VkFenceCreateInfo fenceInfo { VK_STRUCTURE_TYPE_FENCE_CREATE_INFO };
        if (! check (vkAllocateCommandBuffers (device, &cmdInfo, &command), "allocate command buffer")
            || ! check (vkCreateFence (device, &fenceInfo, nullptr, &fence), "create fence")) return false;
        if (timestampBits != 0)
        {
            VkQueryPoolCreateInfo info { VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO };
            info.queryType = VK_QUERY_TYPE_TIMESTAMP;
            info.queryCount = 2;
            if (! check (vkCreateQueryPool (device, &info, nullptr, &timestamps), "create timestamp queries")) return false;
        }
        metrics.status = "Vulkan equation pipeline ready";
        return true;
    }

    bool createKernel (Kernel kernel, VkPipeline& target)
    {
        const auto code = equationShader (kernel);
        VkShaderModuleCreateInfo shaderInfo { VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO };
        shaderInfo.codeSize = code.size() * sizeof (uint32_t);
        shaderInfo.pCode = code.data();
        VkShaderModule shader = VK_NULL_HANDLE;
        if (! check (vkCreateShaderModule (device, &shaderInfo, nullptr, &shader), "create compute shader")) return false;
        VkComputePipelineCreateInfo pipelineInfo { VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO };
        pipelineInfo.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        pipelineInfo.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
        pipelineInfo.stage.module = shader;
        pipelineInfo.stage.pName = "main";
        pipelineInfo.layout = layout;
        const auto status = vkCreateComputePipelines (device, cache, 1, &pipelineInfo, nullptr, &target);
        vkDestroyShaderModule (device, shader, nullptr);
        if (! check (status, "create compute pipeline"))
        {
            if (target) vkDestroyPipeline (device, target, nullptr);
            target = VK_NULL_HANDLE;
            return false;
        }
        size_t bytes = 0;
        if (writeCache && vkGetPipelineCacheData (device, cache, &bytes, nullptr) == VK_SUCCESS && bytes <= 8 * 1024 * 1024)
        {
            std::vector<uint8_t> blob (bytes);
            if (vkGetPipelineCacheData (device, cache, &bytes, blob.data()) == VK_SUCCESS)
                writeCache (std::span<const uint8_t> (blob).first (bytes));
        }
        return true;
    }

    bool ensureBuffer (VkDeviceSize bytes, VkDeviceSize budget)
    {
        if (bytes <= bufferBytes) return true;
        releaseBuffer();
        if (bytes > physicalProps.limits.maxStorageBufferRange) return false;
        VkBufferCreateInfo info { VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO };
        info.size = bytes;
        info.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
        const auto allocationFailed = [&]
        {
            if (lost) return recover();
            releaseBuffer();
            return false;
        };
        if (! check (vkCreateBuffer (device, &info, nullptr, &buffer), "create equation buffer")) return allocationFailed();
        VkMemoryRequirements requirements {};
        vkGetBufferMemoryRequirements (device, buffer, &requirements);
        int selected = -1;
        bool deviceLocal = false;
        for (uint32_t i = 0; i < memoryProps.memoryTypeCount; ++i)
        {
            const auto flags = memoryProps.memoryTypes[i].propertyFlags;
            constexpr auto host = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
            if ((requirements.memoryTypeBits & (uint32_t (1) << i)) == 0 || (flags & host) != host) continue;
            const bool local = (flags & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT) != 0;
            if (selected < 0 || local)
            {
                selected = static_cast<int> (i);
                deviceLocal = local;
            }
            if (local) break;
        }
        if (selected < 0 || requirements.size > budget)
        {
            metrics.status = selected < 0 ? "No host-coherent compute memory" : "Compute allocation exceeds memory budget";
            releaseBuffer();
            return false;
        }
        VkMemoryAllocateInfo alloc { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO };
        alloc.allocationSize = requirements.size;
        alloc.memoryTypeIndex = static_cast<uint32_t> (selected);
        if (! check (vkAllocateMemory (device, &alloc, nullptr, &memory), "allocate equation pool")
            || ! check (vkBindBufferMemory (device, buffer, memory, 0), "bind equation pool")
            || ! check (vkMapMemory (device, memory, 0, requirements.size, 0, &mapping), "map equation pool")) return allocationFailed();
        bufferBytes = bytes;
        metrics.poolBytes = requirements.size;
        metrics.dispatchOnDeviceLocal = deviceLocal;
        return true;
    }

    void releaseBuffer()
    {
        if (mapping) vkUnmapMemory (device, memory);
        if (buffer) vkDestroyBuffer (device, buffer, nullptr);
        if (memory) vkFreeMemory (device, memory, nullptr);
        buffer = VK_NULL_HANDLE; memory = VK_NULL_HANDLE; mapping = nullptr; bufferBytes = 0;
        metrics.poolBytes = 0;
        metrics.dispatchOnDeviceLocal = false;
    }

    void reset()
    {
        if (device)
        {
            if (commands) vkDestroyCommandPool (device, commands, nullptr);
            if (timestamps) vkDestroyQueryPool (device, timestamps, nullptr);
            if (fence) vkDestroyFence (device, fence, nullptr);
            if (descriptorPool) vkDestroyDescriptorPool (device, descriptorPool, nullptr);
            releaseBuffer();
            if (pipeline) vkDestroyPipeline (device, pipeline, nullptr);
            for (auto handle : extraPipelines) if (handle) vkDestroyPipeline (device, handle, nullptr);
            if (cache) vkDestroyPipelineCache (device, cache, nullptr);
            if (layout) vkDestroyPipelineLayout (device, layout, nullptr);
            if (setLayout) vkDestroyDescriptorSetLayout (device, setLayout, nullptr);
            if (vkDestroyDevice) vkDestroyDevice (device, nullptr);
        }
        if (instance && vkDestroyInstance) vkDestroyInstance (instance, nullptr);
#if defined(_WIN32)
        if (library) FreeLibrary (library);
#elif defined(__linux__)
        if (library) dlclose (library);
#endif
        library = nullptr; getInstance = nullptr; instance = nullptr; device = nullptr; physical = nullptr;
        commands = VK_NULL_HANDLE; timestamps = VK_NULL_HANDLE; fence = VK_NULL_HANDLE;
        descriptorPool = VK_NULL_HANDLE; pipeline = VK_NULL_HANDLE; cache = VK_NULL_HANDLE;
        extraPipelines.fill (VK_NULL_HANDLE);
        layout = VK_NULL_HANDLE; setLayout = VK_NULL_HANDLE; lost = false;
        memoryBudgetQuery = nullptr;
    }

    ReadCache readCache;
    WriteCache writeCache;
    Telemetry metrics;
    bool attempted = false, lost = false;
#if defined(_WIN32)
    HMODULE library = nullptr;
#else
    void* library = nullptr;
#endif
    VkInstance instance = nullptr;
    VkPhysicalDevice physical = nullptr;
    VkDevice device = nullptr;
    VkQueue queue = nullptr;
    VkCommandBuffer command = nullptr;
    VkPipeline pipeline = VK_NULL_HANDLE;
    std::array<VkPipeline, static_cast<size_t> (Kernel::count) - 1> extraPipelines {};
    VkPipelineCache cache = VK_NULL_HANDLE;
    VkPipelineLayout layout = VK_NULL_HANDLE;
    VkDescriptorSetLayout setLayout = VK_NULL_HANDLE;
    VkDescriptorPool descriptorPool = VK_NULL_HANDLE;
    VkDescriptorSet descriptors = VK_NULL_HANDLE;
    VkCommandPool commands = VK_NULL_HANDLE;
    VkQueryPool timestamps = VK_NULL_HANDLE;
    VkFence fence = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    VkBuffer buffer = VK_NULL_HANDLE;
    VkDeviceSize bufferBytes = 0;
    void* mapping = nullptr;
    VkPhysicalDeviceProperties physicalProps {};
    VkPhysicalDeviceMemoryProperties memoryProps {};
    uint32_t family = 0, timestampBits = 0;
    double timestampPeriod = 0;
    PFN_vkGetInstanceProcAddr getInstance = nullptr;
    PFN_vkDestroyInstance vkDestroyInstance = nullptr;
    PFN_vkGetDeviceProcAddr vkGetDeviceProcAddr = nullptr;
    PFN_vkEnumeratePhysicalDevices vkEnumeratePhysicalDevices = nullptr;
    PFN_vkGetPhysicalDeviceProperties vkGetPhysicalDeviceProperties = nullptr;
    PFN_vkGetPhysicalDeviceFeatures vkGetPhysicalDeviceFeatures = nullptr;
    PFN_vkGetPhysicalDeviceQueueFamilyProperties vkGetPhysicalDeviceQueueFamilyProperties = nullptr;
    PFN_vkGetPhysicalDeviceMemoryProperties vkGetPhysicalDeviceMemoryProperties = nullptr;
    PFN_vkGetPhysicalDeviceMemoryProperties2 memoryBudgetQuery = nullptr;
    PFN_vkCreateDevice vkCreateDevice = nullptr;
#define SG_VK_MEMBER(name) PFN_##name name = nullptr;
    SG_VK_DEVICE_FUNCTIONS (SG_VK_MEMBER)
#undef SG_VK_MEMBER
#undef SG_VK_DEVICE_FUNCTIONS
};
}
