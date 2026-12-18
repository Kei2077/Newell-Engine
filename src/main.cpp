// Newell Engine - Marco 1
// Triangulo com Vulkan 1.3 (Dynamic Rendering + Synchronization2), SDL3 e vk-bootstrap.

#include <SDL3/SDL.h>
#include <SDL3/SDL_vulkan.h>
#include <vulkan/vulkan.h>
#if __has_include(<vulkan/vk_enum_string_helper.h>)
#include <vulkan/vk_enum_string_helper.h>
#define NEWELL_HAS_VK_STRING_HELPER 1
#endif
#include <VkBootstrap.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <functional>
#include <iostream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

// Supressao de falsos-positivos do LSan. Atencao: "<unknown module>" e amplo e pode
// esconder vazamentos reais; remova essa linha ao investigar vazamentos de verdade.
extern "C" const char* __lsan_default_suppressions() {
    return "leak:libdbus\n" "leak:<unknown module>\n";
}

constexpr int WINDOW_WIDTH = 800;
constexpr int WINDOW_HEIGHT = 600;
constexpr uint32_t MAX_FRAMES_IN_FLIGHT = 2;

// UNORM: os valores escritos pelo shader vao direto para a tela, sem conversao.
// Para sRGB troque por VK_FORMAT_B8G8R8A8_SRGB (a GPU passa a codificar a saida linear -> sRGB).
// Obs.: o pipeline e criado com o formato do primeiro swapchain; se o formato mudar numa
// recriacao, o pipeline tambem precisaria ser recriado.
constexpr VkFormat SWAPCHAIN_FORMAT = VK_FORMAT_B8G8R8A8_UNORM;

// ---------------------------------------------------------------------------
// Utilitarios
// ---------------------------------------------------------------------------

static void checkVkResult(VkResult result, const char* where) {
    if (result != VK_SUCCESS) {
        std::cerr << "Vulkan error in " << where << ": "
#ifdef NEWELL_HAS_VK_STRING_HELPER
                  << string_VkResult(result) << " (" << static_cast<int>(result) << ")"
#else
                  << static_cast<int>(result)
#endif
                  << std::endl;
        std::abort();
    }
}

// Executa as funcoes registradas em ordem inversa (LIFO) ao sair do escopo.
// Assim, qualquer "return -1" no meio do setup libera o que ja foi criado.
class DeletionQueue {
public:
    DeletionQueue() = default;
    DeletionQueue(const DeletionQueue&) = delete;
    DeletionQueue& operator=(const DeletionQueue&) = delete;
    ~DeletionQueue() { flush(); }

    void push(std::function<void()> fn) { m_fns.push_back(std::move(fn)); }

    void flush() {
        for (auto it = m_fns.rbegin(); it != m_fns.rend(); ++it) (*it)();
        m_fns.clear();
    }

private:
    std::vector<std::function<void()>> m_fns;
};

// Caminho dos shaders relativo ao executavel (nao ao diretorio atual).
static std::string shaderPath(const char* name) {
    const char* base = SDL_GetBasePath(); // termina com separador; nao liberar
    return std::string(base ? base : "") + "shaders/" + name;
}

static std::vector<uint32_t> readSpirv(const std::string& filename) {
    std::ifstream file(filename, std::ios::ate | std::ios::binary);
    if (!file.is_open()) {
        throw std::runtime_error("Falha ao abrir shader: " + filename);
    }
    const size_t fileSize = static_cast<size_t>(file.tellg());
    if (fileSize == 0 || fileSize % 4 != 0) {
        throw std::runtime_error("SPIR-V invalido (tamanho nao multiplo de 4): " + filename);
    }
    std::vector<uint32_t> code(fileSize / 4);
    file.seekg(0);
    file.read(reinterpret_cast<char*>(code.data()), static_cast<std::streamsize>(fileSize));
    return code;
}

static VkShaderModule createShaderModule(VkDevice device, const std::string& path) {
    const std::vector<uint32_t> code = readSpirv(path);
    VkShaderModuleCreateInfo createInfo{};
    createInfo.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
    createInfo.codeSize = code.size() * sizeof(uint32_t);
    createInfo.pCode = code.data();
    VkShaderModule module = VK_NULL_HANDLE;
    checkVkResult(vkCreateShaderModule(device, &createInfo, nullptr, &module), "vkCreateShaderModule");
    return module;
}

static void transitionImage(VkCommandBuffer cmd, VkImage image,
                            VkImageLayout oldLayout, VkImageLayout newLayout,
                            VkPipelineStageFlags2 srcStage, VkAccessFlags2 srcAccess,
                            VkPipelineStageFlags2 dstStage, VkAccessFlags2 dstAccess) {
    VkImageMemoryBarrier2 barrier{};
    barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
    barrier.srcStageMask = srcStage;
    barrier.srcAccessMask = srcAccess;
    barrier.dstStageMask = dstStage;
    barrier.dstAccessMask = dstAccess;
    barrier.oldLayout = oldLayout;
    barrier.newLayout = newLayout;
    barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image = image;
    barrier.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    barrier.subresourceRange.baseMipLevel = 0;
    barrier.subresourceRange.levelCount = 1;
    barrier.subresourceRange.baseArrayLayer = 0;
    barrier.subresourceRange.layerCount = 1;

    VkDependencyInfo dep{};
    dep.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
    dep.imageMemoryBarrierCount = 1;
    dep.pImageMemoryBarriers = &barrier;
    vkCmdPipelineBarrier2(cmd, &dep);
}

// ---------------------------------------------------------------------------
// Frames em voo e swapchain
// ---------------------------------------------------------------------------

struct Frame {
    VkCommandPool pool{};
    VkCommandBuffer cmd{};
    VkSemaphore imageAvailable{};
    VkFence inFlightFence{};
};

// Tudo o que depende do swapchain (e portanto precisa ser recriado junto com ele).
// renderFinished e um semaforo POR IMAGEM do swapchain: o present so libera o semaforo
// quando termina, e isso nao e coberto pela fence do frame em voo.
struct SwapchainResources {
    vkb::Swapchain swapchain{};
    std::vector<VkImage> images;
    std::vector<VkImageView> views;
    std::vector<VkSemaphore> renderFinished;
};

static void destroySwapchainResources(VkDevice device, SwapchainResources& sc) {
    for (VkSemaphore sem : sc.renderFinished) vkDestroySemaphore(device, sem, nullptr);
    sc.renderFinished.clear();
    if (!sc.views.empty()) sc.swapchain.destroy_image_views(sc.views);
    sc.views.clear();
    sc.images.clear();
    if (sc.swapchain.swapchain != VK_NULL_HANDLE) vkb::destroy_swapchain(sc.swapchain);
    sc.swapchain = vkb::Swapchain{};
}

static bool createSwapchain(SDL_Window* window, const vkb::Device& vkbDevice,
                            SwapchainResources& out, VkSwapchainKHR oldSwapchain = VK_NULL_HANDLE) {
    // Tamanho em PIXELS (difere do tamanho da janela em telas HiDPI).
    int w = 0, h = 0;
    SDL_GetWindowSizeInPixels(window, &w, &h);

    vkb::SwapchainBuilder builder{vkbDevice};
    auto res = builder.set_desired_format({SWAPCHAIN_FORMAT, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR})
                      .set_desired_present_mode(VK_PRESENT_MODE_FIFO_KHR)
                      .set_desired_extent(static_cast<uint32_t>(w), static_cast<uint32_t>(h))
                      .set_old_swapchain(oldSwapchain)
                      .build();
    if (!res) {
        std::cerr << "Falha criando Swapchain: " << res.error().message() << std::endl;
        return false;
    }
    out.swapchain = res.value();

    auto images = out.swapchain.get_images();
    auto views = out.swapchain.get_image_views();
    if (!images || !views) {
        std::cerr << "Falha obtendo imagens/views do Swapchain" << std::endl;
        if (views) out.swapchain.destroy_image_views(views.value());
        vkb::destroy_swapchain(out.swapchain);
        out.swapchain = vkb::Swapchain{};
        return false;
    }
    out.images = images.value();
    out.views = views.value();

    VkSemaphoreCreateInfo semInfo{};
    semInfo.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
    out.renderFinished.assign(out.images.size(), VK_NULL_HANDLE);
    for (VkSemaphore& sem : out.renderFinished) {
        checkVkResult(vkCreateSemaphore(vkbDevice.device, &semInfo, nullptr, &sem), "vkCreateSemaphore");
    }
    return true;
}

// Compara o tamanho atual da surface com o do swapchain. E isto (e nao o flag
// SUBOPTIMAL) que decide se vale a pena recriar: assim evitamos recriar a cada frame
// quando o driver devolve SUBOPTIMAL de forma persistente durante um resize.
static bool swapchainExtentOutdated(SDL_Window* window, VkPhysicalDevice physicalDevice,
                                    VkSurfaceKHR surface, VkExtent2D current) {
    VkSurfaceCapabilitiesKHR caps{};
    if (vkGetPhysicalDeviceSurfaceCapabilitiesKHR(physicalDevice, surface, &caps) != VK_SUCCESS) {
        return false;
    }

    VkExtent2D target = caps.currentExtent;
    if (target.width == 0xFFFFFFFF) { // surface deixa o app escolher (ex.: Wayland)
        int w = 0, h = 0;
        SDL_GetWindowSizeInPixels(window, &w, &h);
        target.width = static_cast<uint32_t>(w);
        target.height = static_cast<uint32_t>(h);
        target.width = std::max(caps.minImageExtent.width, std::min(caps.maxImageExtent.width, target.width));
        target.height = std::max(caps.minImageExtent.height, std::min(caps.maxImageExtent.height, target.height));
    }

    if (target.width == 0 || target.height == 0) return false; // minimizada
    return target.width != current.width || target.height != current.height;
}

// ---------------------------------------------------------------------------
// main
// ---------------------------------------------------------------------------

int main() {
    // Declarado ANTES do cleanup: o cleanup roda primeiro (destrutores em ordem inversa).
    SwapchainResources sc;
    DeletionQueue cleanup;

    // 1. SDL3
    if (!SDL_Init(SDL_INIT_VIDEO)) {
        std::cerr << "SDL_Init failed: " << SDL_GetError() << std::endl;
        return -1;
    }
    cleanup.push([] { SDL_Quit(); });

    SDL_Window* window = SDL_CreateWindow("Newell Engine - Marco 1", WINDOW_WIDTH, WINDOW_HEIGHT,
                                          SDL_WINDOW_VULKAN | SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY);
    if (!window) {
        std::cerr << "SDL_CreateWindow failed: " << SDL_GetError() << std::endl;
        return -1;
    }
    cleanup.push([window] { SDL_DestroyWindow(window); });

    // 2. Instancia Vulkan (vk-bootstrap). Validacao so em builds sem NDEBUG.
    vkb::InstanceBuilder instanceBuilder;
    instanceBuilder.set_app_name("Newell Engine")
                   .set_engine_name("Engine")
                   .require_api_version(VK_API_VERSION_1_3);
#ifndef NDEBUG
    instanceBuilder.request_validation_layers(true)
                   .use_default_debug_messenger();
#endif
    auto instRes = instanceBuilder.build();
    if (!instRes) {
        std::cerr << "Falha criando Instancia: " << instRes.error().message() << std::endl;
        return -1;
    }
    vkb::Instance vkbInstance = instRes.value();
    VkInstance instance = vkbInstance.instance;
    cleanup.push([vkbInstance] { vkb::destroy_instance(vkbInstance); });

    // 3. Surface (SDL3: window, instance, allocator, &surface)
    VkSurfaceKHR surface{};
    if (!SDL_Vulkan_CreateSurface(window, instance, nullptr, &surface)) {
        std::cerr << "SDL_Vulkan_CreateSurface failed: " << SDL_GetError() << std::endl;
        return -1;
    }
    cleanup.push([instance, surface] { vkDestroySurfaceKHR(instance, surface, nullptr); });

    // 4. Dispositivo fisico
    VkPhysicalDeviceVulkan13Features vk13Features{};
    vk13Features.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES;
    vk13Features.dynamicRendering = VK_TRUE;
    vk13Features.synchronization2 = VK_TRUE;

    vkb::PhysicalDeviceSelector selector{vkbInstance};
    auto physRes = selector.set_surface(surface)
                           .set_minimum_version(1, 3)
                           .set_required_features_13(vk13Features)
                           .select();
    if (!physRes) {
        std::cerr << "Falha selecionando GPU: " << physRes.error().message() << std::endl;
        return -1;
    }
    vkb::PhysicalDevice vkbPhysicalDevice = physRes.value();

    // 5. Dispositivo logico e filas
    vkb::DeviceBuilder deviceBuilder{vkbPhysicalDevice};
    auto devRes = deviceBuilder.build();
    if (!devRes) {
        std::cerr << "Falha criando Device: " << devRes.error().message() << std::endl;
        return -1;
    }
    vkb::Device vkbDevice = devRes.value();
    VkDevice device = vkbDevice.device;
    cleanup.push([vkbDevice] { vkb::destroy_device(vkbDevice); });

    auto graphicsQueueRes = vkbDevice.get_queue(vkb::QueueType::graphics);
    auto presentQueueRes = vkbDevice.get_queue(vkb::QueueType::present);
    auto graphicsFamilyRes = vkbDevice.get_queue_index(vkb::QueueType::graphics);
    if (!graphicsQueueRes || !presentQueueRes || !graphicsFamilyRes) {
        std::cerr << "Falha obtendo filas graphics/present" << std::endl;
        return -1;
    }
    VkQueue graphicsQueue = graphicsQueueRes.value();
    VkQueue presentQueue = presentQueueRes.value();
    const uint32_t graphicsFamily = graphicsFamilyRes.value();

    // 6. Swapchain
    if (!createSwapchain(window, vkbDevice, sc)) return -1;
    cleanup.push([device, &sc] { destroySwapchainResources(device, sc); });
    VkFormat swapchainImageFormat = sc.swapchain.image_format;

    // 7. Shaders (caminho relativo ao executavel)
    VkShaderModule vertModule = VK_NULL_HANDLE;
    VkShaderModule fragModule = VK_NULL_HANDLE;
    try {
        vertModule = createShaderModule(device, shaderPath("triangle.vert.spv"));
        cleanup.push([device, vertModule] { vkDestroyShaderModule(device, vertModule, nullptr); });
        fragModule = createShaderModule(device, shaderPath("triangle.frag.spv"));
        cleanup.push([device, fragModule] { vkDestroyShaderModule(device, fragModule, nullptr); });
    } catch (const std::exception& e) {
        std::cerr << e.what() << std::endl;
        return -1;
    }

    // 8. Pipeline layout
    VkPipelineLayout pipelineLayout{};
    VkPipelineLayoutCreateInfo layoutInfo{};
    layoutInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    checkVkResult(vkCreatePipelineLayout(device, &layoutInfo, nullptr, &pipelineLayout), "vkCreatePipelineLayout");
    cleanup.push([device, pipelineLayout] { vkDestroyPipelineLayout(device, pipelineLayout, nullptr); });

    // 9. Pipeline com Dynamic Rendering
    VkPipelineShaderStageCreateInfo vertStage{};
    vertStage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    vertStage.stage = VK_SHADER_STAGE_VERTEX_BIT;
    vertStage.module = vertModule;
    vertStage.pName = "main";

    VkPipelineShaderStageCreateInfo fragStage{};
    fragStage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    fragStage.stage = VK_SHADER_STAGE_FRAGMENT_BIT;
    fragStage.module = fragModule;
    fragStage.pName = "main";
    VkPipelineShaderStageCreateInfo shaderStages[] = {vertStage, fragStage};

    VkPipelineVertexInputStateCreateInfo vertexInputInfo{};
    vertexInputInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;

    VkPipelineInputAssemblyStateCreateInfo inputAssembly{};
    inputAssembly.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
    inputAssembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;

    VkPipelineViewportStateCreateInfo viewportState{};
    viewportState.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
    viewportState.viewportCount = 1;
    viewportState.scissorCount = 1;

    VkPipelineRasterizationStateCreateInfo rasterizer{};
    rasterizer.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
    rasterizer.polygonMode = VK_POLYGON_MODE_FILL;
    rasterizer.lineWidth = 1.0f;
    rasterizer.cullMode = VK_CULL_MODE_NONE; // sem culling por enquanto
    // Os vertices do triangulo sao horarios na tela (Y para baixo no Vulkan).
    // Ja deixamos explicito para quando o culling for ligado.
    rasterizer.frontFace = VK_FRONT_FACE_CLOCKWISE;

    VkPipelineMultisampleStateCreateInfo multisampling{};
    multisampling.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
    multisampling.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;

    VkPipelineColorBlendAttachmentState colorBlendAttachment{};
    colorBlendAttachment.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                                          VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
    colorBlendAttachment.blendEnable = VK_FALSE;

    VkPipelineColorBlendStateCreateInfo colorBlending{};
    colorBlending.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
    colorBlending.attachmentCount = 1;
    colorBlending.pAttachments = &colorBlendAttachment;

    VkDynamicState dynamicStates[] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo dynamicState{};
    dynamicState.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
    dynamicState.dynamicStateCount = 2;
    dynamicState.pDynamicStates = dynamicStates;

    VkPipelineRenderingCreateInfo renderingCreateInfo{};
    renderingCreateInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO;
    renderingCreateInfo.colorAttachmentCount = 1;
    renderingCreateInfo.pColorAttachmentFormats = &swapchainImageFormat;

    VkGraphicsPipelineCreateInfo pipelineInfo{};
    pipelineInfo.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
    pipelineInfo.pNext = &renderingCreateInfo;
    pipelineInfo.stageCount = 2;
    pipelineInfo.pStages = shaderStages;
    pipelineInfo.pVertexInputState = &vertexInputInfo;
    pipelineInfo.pInputAssemblyState = &inputAssembly;
    pipelineInfo.pViewportState = &viewportState;
    pipelineInfo.pRasterizationState = &rasterizer;
    pipelineInfo.pMultisampleState = &multisampling;
    pipelineInfo.pColorBlendState = &colorBlending;
    pipelineInfo.pDynamicState = &dynamicState;
    pipelineInfo.layout = pipelineLayout;

    VkPipeline graphicsPipeline{};
    checkVkResult(vkCreateGraphicsPipelines(device, VK_NULL_HANDLE, 1, &pipelineInfo, nullptr, &graphicsPipeline),
                  "vkCreateGraphicsPipelines");
    cleanup.push([device, graphicsPipeline] { vkDestroyPipeline(device, graphicsPipeline, nullptr); });

    // 10. Recursos por frame em voo (sem renderFinished: ele e por imagem do swapchain)
    std::array<Frame, MAX_FRAMES_IN_FLIGHT> frames{};
    for (Frame& f : frames) {
        VkCommandPoolCreateInfo poolInfo{};
        poolInfo.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
        poolInfo.queueFamilyIndex = graphicsFamily;
        checkVkResult(vkCreateCommandPool(device, &poolInfo, nullptr, &f.pool), "vkCreateCommandPool");

        VkCommandBufferAllocateInfo allocInfo{};
        allocInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
        allocInfo.commandPool = f.pool;
        allocInfo.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        allocInfo.commandBufferCount = 1;
        checkVkResult(vkAllocateCommandBuffers(device, &allocInfo, &f.cmd), "vkAllocateCommandBuffers");

        VkSemaphoreCreateInfo semInfo{};
        semInfo.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
        checkVkResult(vkCreateSemaphore(device, &semInfo, nullptr, &f.imageAvailable), "vkCreateSemaphore");

        VkFenceCreateInfo fenceInfo{};
        fenceInfo.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
        fenceInfo.flags = VK_FENCE_CREATE_SIGNALED_BIT;
        checkVkResult(vkCreateFence(device, &fenceInfo, nullptr, &f.inFlightFence), "vkCreateFence");
    }
    cleanup.push([device, frames] {
        for (const Frame& f : frames) {
            vkDestroySemaphore(device, f.imageAvailable, nullptr);
            vkDestroyFence(device, f.inFlightFence, nullptr);
            vkDestroyCommandPool(device, f.pool, nullptr); // libera tambem o command buffer
        }
    });

    std::cout << "\n>>> Marco 1: Engine iniciada com sucesso! <<<\n";

    // Recria o swapchain (resize, OUT_OF_DATE, SUBOPTIMAL).
    auto recreateSwapchain = [&](const char* reason) -> bool {
        const VkExtent2D oldExtent = sc.swapchain.extent;
        vkDeviceWaitIdle(device);
        SwapchainResources fresh;
        if (!createSwapchain(window, vkbDevice, fresh, sc.swapchain.swapchain)) return false;
        destroySwapchainResources(device, sc);
        sc = std::move(fresh);
#ifndef NDEBUG
        std::cout << "[swapchain] recriado (" << reason << "): "
                  << oldExtent.width << "x" << oldExtent.height << " -> "
                  << sc.swapchain.extent.width << "x" << sc.swapchain.extent.height << std::endl;
#else
        (void)reason; (void)oldExtent;
#endif
        return true;
    };

    // 11. Loop principal
    int exitCode = 0;
    bool quit = false;
    uint32_t currentFrame = 0;

    while (!quit) {
        SDL_Event event;
        while (SDL_PollEvent(&event)) {
            if (event.type == SDL_EVENT_QUIT) {
                quit = true;
            } else if (event.type == SDL_EVENT_KEY_DOWN && event.key.key == SDLK_ESCAPE) {
                quit = true;
            }
        }
        if (quit) break;

        // Janela minimizada / tamanho zero: nao ha o que renderizar.
        int pxW = 0, pxH = 0;
        SDL_GetWindowSizeInPixels(window, &pxW, &pxH);
        if (pxW == 0 || pxH == 0 || (SDL_GetWindowFlags(window) & SDL_WINDOW_MINIMIZED)) {
            SDL_Delay(16);
            continue;
        }

        if (swapchainExtentOutdated(window, vkbPhysicalDevice.physical_device, surface, sc.swapchain.extent)) {
            if (!recreateSwapchain("extent da surface mudou")) { exitCode = -1; break; }
        }

        Frame& frame = frames[currentFrame];

        checkVkResult(vkWaitForFences(device, 1, &frame.inFlightFence, VK_TRUE, UINT64_MAX), "vkWaitForFences");

        uint32_t imageIndex = 0;
        VkResult acqRes = vkAcquireNextImageKHR(device, sc.swapchain.swapchain, UINT64_MAX,
                                                frame.imageAvailable, VK_NULL_HANDLE, &imageIndex);
        if (acqRes == VK_ERROR_OUT_OF_DATE_KHR) {
            // A fence continua sinalizada (ainda nao foi resetada), entao nao ha deadlock.
            if (!recreateSwapchain("acquire OUT_OF_DATE")) { exitCode = -1; break; }
            continue;
        }
        if (acqRes != VK_SUCCESS && acqRes != VK_SUBOPTIMAL_KHR) {
            checkVkResult(acqRes, "vkAcquireNextImageKHR");
        }
        // SUBOPTIMAL ainda permite apresentar; mudancas reais de tamanho sao detectadas
        // por swapchainExtentOutdated() no inicio do loop.
        bool needsRecreate = false;

        // So reseta a fence depois de garantir que havera um submit que a sinalize.
        checkVkResult(vkResetFences(device, 1, &frame.inFlightFence), "vkResetFences");

        const VkExtent2D extent = sc.swapchain.extent;
        VkImage image = sc.images[imageIndex];

        checkVkResult(vkResetCommandPool(device, frame.pool, 0), "vkResetCommandPool");

        VkCommandBufferBeginInfo beginInfo{};
        beginInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
        beginInfo.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        checkVkResult(vkBeginCommandBuffer(frame.cmd, &beginInfo), "vkBeginCommandBuffer");

        // UNDEFINED -> COLOR_ATTACHMENT_OPTIMAL
        transitionImage(frame.cmd, image,
                        VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                        VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, 0,
                        VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT);

        // Dynamic Rendering
        VkClearValue clearColor{};
        clearColor.color = {{0.05f, 0.05f, 0.08f, 1.0f}};

        VkRenderingAttachmentInfo colorAttachmentInfo{};
        colorAttachmentInfo.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
        colorAttachmentInfo.imageView = sc.views[imageIndex];
        colorAttachmentInfo.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        colorAttachmentInfo.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
        colorAttachmentInfo.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        colorAttachmentInfo.clearValue = clearColor;

        VkRenderingInfo renderInfo{};
        renderInfo.sType = VK_STRUCTURE_TYPE_RENDERING_INFO;
        renderInfo.renderArea = {{0, 0}, extent};
        renderInfo.layerCount = 1;
        renderInfo.colorAttachmentCount = 1;
        renderInfo.pColorAttachments = &colorAttachmentInfo;
        vkCmdBeginRendering(frame.cmd, &renderInfo);

        vkCmdBindPipeline(frame.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, graphicsPipeline);

        VkViewport viewport{0.0f, 0.0f, static_cast<float>(extent.width), static_cast<float>(extent.height), 0.0f, 1.0f};
        vkCmdSetViewport(frame.cmd, 0, 1, &viewport);
        VkRect2D scissor{{0, 0}, extent};
        vkCmdSetScissor(frame.cmd, 0, 1, &scissor);

        vkCmdDraw(frame.cmd, 3, 1, 0, 0);

        vkCmdEndRendering(frame.cmd);

        // COLOR_ATTACHMENT_OPTIMAL -> PRESENT_SRC_KHR
        transitionImage(frame.cmd, image,
                        VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
                        VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
                        VK_PIPELINE_STAGE_2_NONE, 0);

        checkVkResult(vkEndCommandBuffer(frame.cmd), "vkEndCommandBuffer");

        // Submit: espera a imagem ficar disponivel, sinaliza o semaforo DESTA imagem.
        VkSemaphoreSubmitInfo waitInfo{};
        waitInfo.sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO;
        waitInfo.semaphore = frame.imageAvailable;
        waitInfo.stageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;

        VkSemaphoreSubmitInfo signalInfo{};
        signalInfo.sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO;
        signalInfo.semaphore = sc.renderFinished[imageIndex];
        signalInfo.stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;

        VkCommandBufferSubmitInfo cmdSubmitInfo{};
        cmdSubmitInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO;
        cmdSubmitInfo.commandBuffer = frame.cmd;

        VkSubmitInfo2 submitInfo{};
        submitInfo.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO_2;
        submitInfo.waitSemaphoreInfoCount = 1;
        submitInfo.pWaitSemaphoreInfos = &waitInfo;
        submitInfo.commandBufferInfoCount = 1;
        submitInfo.pCommandBufferInfos = &cmdSubmitInfo;
        submitInfo.signalSemaphoreInfoCount = 1;
        submitInfo.pSignalSemaphoreInfos = &signalInfo;

        checkVkResult(vkQueueSubmit2(graphicsQueue, 1, &submitInfo, frame.inFlightFence), "vkQueueSubmit2");

        // Present
        VkPresentInfoKHR presentInfo{};
        presentInfo.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
        presentInfo.waitSemaphoreCount = 1;
        presentInfo.pWaitSemaphores = &sc.renderFinished[imageIndex];
        presentInfo.swapchainCount = 1;
        presentInfo.pSwapchains = &sc.swapchain.swapchain;
        presentInfo.pImageIndices = &imageIndex;

        VkResult presRes = vkQueuePresentKHR(presentQueue, &presentInfo);
        if (presRes == VK_ERROR_OUT_OF_DATE_KHR) {
            needsRecreate = true;
        } else if (presRes != VK_SUBOPTIMAL_KHR) {
            checkVkResult(presRes, "vkQueuePresentKHR");
        }

        currentFrame = (currentFrame + 1) % MAX_FRAMES_IN_FLIGHT;

        if (needsRecreate) {
            if (!recreateSwapchain("present OUT_OF_DATE")) { exitCode = -1; break; }
        }
    }

    // 12. Encerramento: espera a GPU e libera tudo em ordem inversa de criacao.
    vkDeviceWaitIdle(device);
    cleanup.flush();

    if (exitCode == 0) std::cout << ">>> Encerramento limpo <<<\n";
    return exitCode;
}