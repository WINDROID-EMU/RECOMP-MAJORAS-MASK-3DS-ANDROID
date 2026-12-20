#pragma once
// Render graph leve para o backend Vulkan do 3dsrecomp (Fase 1).
//
// Inspirado nos conceitos do Granite (render graph declarativo), mas sem
// dependências externas problemáticas (o Granite requer Vulkan 1.4+; o
// sistema alvo tem Vulkan 1.3).
//
// Objetivo: substituir gradualmente a gravação imperativa de comandos
// Vulkan em vulkan.cpp por um grafo de renderização que resolve
// automaticamente barreiras, load/store ops, transições de layout e ciclo
// de vida de recursos transient — eliminando a criação de pipelines em
// runtime (que causa travamentos).
//
// Arquivo complementar: runtime/gpu/vk_render_graph.cpp

#pragma once
#include "gpu/pica.h"   // DrawState, RTConfig, MBatch, ShaderProgram, etc.
#include <vulkan/vulkan.h>

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace gpu {

// ---------------------------------------------------------------- tipos de recurso
enum class ResourceType {
    Image,     // VkImage + VkImageView (render target, textura, etc.)
    Buffer,    // VkBuffer + VkBufferView (uniform, storage, vertex, index)
};

// ---------------------------------------------------------------- descritor de recurso
struct ResourceDesc {
    ResourceType type = ResourceType::Image;
    VkFormat format = VK_FORMAT_UNDEFINED;
    u32 width = 0, height = 0, depth = 1, layers = 1, levels = 1;
    VkSampleCountFlagBits samples = VK_SAMPLE_COUNT_1_BIT;
    VkImageUsageFlags image_usage = 0;
    VkBufferUsageFlags buffer_usage = 0;
    VkMemoryPropertyFlags memory_props = 0;
    bool persistent = true;   // false: transient (liberado após o frame)
    bool external = false;    // true: backing vem de guest memory (import/export)
};

// ---------------------------------------------------------------- acesso a recurso
struct ResourceAccess {
    VkPipelineStageFlags2 stage = VK_PIPELINE_STAGE_2_NONE;
    VkAccessFlags2 access = VK_ACCESS_2_NONE;
    VkImageLayout layout = VK_IMAGE_LAYOUT_UNDEFINED;
};

// ---------------------------------------------------------------- nó do grafo (passe)
struct RenderPassNode {
    std::string name;
    VkQueueFlagBits queue = VK_QUEUE_GRAPHICS_BIT;

    // Recursos lidos por este passe (com estágio/acesso/layout)
    struct Input {
        std::string resource_name;
        ResourceAccess access;
    };
    // Recursos escritos por este passe
    struct Output {
        std::string resource_name;
        ResourceAccess access;
        bool clear = false;          // limpar no início (loadOp = CLEAR)
        VkClearValue clear_value{};  // valor de clear
        bool store = true;           // storeOp = STORE vs DONT_CARE
    };

    std::vector<Input> inputs;
    std::vector<Output> outputs;

    // Função que grava comandos Vulkan dentro do passe (chamada por frame).
    // Recebe o command buffer e os handles Vulkan físicos dos recursos.
    using BuildFn = std::function<void(VkCommandBuffer cmd,
                                       const std::unordered_map<std::string, VkImageView> &image_views,
                                       const std::unordered_map<std::string, VkBuffer> &buffers)>;
    BuildFn build;
};

// ---------------------------------------------------------------- render graph
class RenderGraph {
public:
    RenderGraph();
    ~RenderGraph();

    // Adiciona um recurso nomeado ao grafo.
    void add_resource(const std::string &name, const ResourceDesc &desc);

    // Adiciona um passe ao grafo.
    RenderPassNode &add_pass(const std::string &name, VkQueueFlagBits queue = VK_QUEUE_GRAPHICS_BIT);

    // Define qual recurso é o backbuffer (swapchain) — usado para aliasing.
    void set_backbuffer(const std::string &resource_name);

    // Resolve dependências, cria physical passes, barriers, transient
    // attachments. Chame uma vez após declarar todos os passes/recursos.
    void bake();

    // Prepara attachments para o frame atual (vincula swapchain, aloca
    // transient). Chame a cada frame antes de gravar comandos.
    void setup_frame(VkImageView swapchain_image_view,
                     VkImageView swapchain_depth_view = VK_NULL_HANDLE);

    // Grava todos os passes em um command buffer.
    void record(VkCommandBuffer cmd);

    // Retorna o VkImageView físico de um recurso (após bake + setup_frame).
    VkImageView image_view(const std::string &name) const;
    VkBuffer buffer(const std::string &name) const;

    // Limpa o grafo para reuso no próximo frame (mantém declarações).
    void reset();

private:
    struct PhysicalResource {
        ResourceDesc desc;
        VkImage image = VK_NULL_HANDLE;
        VkImageView view = VK_NULL_HANDLE;
        VkDeviceMemory memory = VK_NULL_HANDLE;
        VkBuffer buffer = VK_NULL_HANDLE;
        VkDeviceMemory buf_memory = VK_NULL_HANDLE;
        bool external = false;
        u32 frame_version = 0;
        // Quais passes lêem/escrevem este recurso (preenchido em bake()).
        std::unordered_set<unsigned> read_passes;
        std::unordered_set<unsigned> write_passes;
        const std::unordered_set<unsigned> &get_read_passes() const {
            return read_passes;
        }
        const std::unordered_set<unsigned> &get_write_passes() const {
            return write_passes;
        }
        std::unordered_set<unsigned> &get_read_passes() { return read_passes; }
        std::unordered_set<unsigned> &get_write_passes() { return write_passes; }
    };

    struct PhysicalPass {
        std::vector<unsigned> passes;   // índices de nós lógicos neste passe físico
        VkRenderPass render_pass = VK_NULL_HANDLE;
        std::vector<VkImageView> color_attachments;
        VkImageView depth_stencil_attachment = VK_NULL_HANDLE;
        std::vector<VkClearValue> clear_values;
    };

    std::unordered_map<std::string, unsigned> resource_index_;
    std::vector<PhysicalResource> resources_;
    std::unordered_map<std::string, unsigned> pass_index_;
    std::vector<RenderPassNode> passes_;
    std::vector<PhysicalPass> physical_passes_;
    std::string backbuffer_resource_;

    VkDevice device_ = VK_NULL_HANDLE;

    void build_dependencies();
    void build_physical_passes();
    void build_render_pass_info();
};

}  // namespace gpu
