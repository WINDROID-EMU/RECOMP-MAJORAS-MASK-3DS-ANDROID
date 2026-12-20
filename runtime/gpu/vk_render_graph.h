#pragma once
// Render graph leve para o backend Vulkan do 3dsrecomp (Fase 1).
//
// Estruturas de dados espelhando exatamente o que vk_flush() faz:
// - RTConfig (cor + profundidade)  -> anexos de cor/profundidade
// - DrawState                      -> pipeline key (fs_key) + estado de desenho
// - MBatch / MSeg                  -> draws dentro do passe
// - Uni / LUTs / VsParamsG         -> uniform buffers
// - Texturas amostradas            -> sampled images
// - Input attachment (binding 14)  -> blend programável / logic op via shader
//
// Arquivo complementar: runtime/gpu/vk_render_graph.cpp

#pragma once
#include "gpu/pica.h"   // DrawState, RTConfig, MBatch, MSeg, ShaderProgram, etc.
#include <vulkan/vulkan.h>

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace gpu {

// ---------------------------------------------------------------- identificadores
using ResourceId = u32;   // índice no RenderGraph::resources_
using PassId = u32;       // índice no RenderGraph::passes_

constexpr ResourceId kInvalidResource = ~0u;
constexpr PassId kInvalidPass = ~0u;

// ---------------------------------------------------------------- formatos
enum class RgFormat : u32 {
    Undefined = 0,
    R8G8B8A8_UNORM,
    R8G8B8_UNORM,
    R5G6B5_UNORM,
    R5G5B5A1_UNORM,
    R4G4B4A4_UNORM,
    D16_UNORM,
    D24_UNORM_S8_UINT,
    D32_SFLOAT_S8_UINT,
};

// ---------------------------------------------------------------- ops de anexo
enum class RgLoadOp : u32 { DontCare, Load, Clear };
enum class RgStoreOp : u32 { DontCare, Store };

// ---------------------------------------------------------------- anexo de cor
struct RgColorAttachment {
    ResourceId texture = kInvalidResource;   // anexo de cor (resolve target se MSAA)
    ResourceId resolve_target = kInvalidResource;  // null se não houver MSAA
    RgLoadOp load_op = RgLoadOp::Load;
    RgStoreOp store_op = RgStoreOp::Store;
    u32 clear_color = 0;   // RGBA empacotado (LoadAction.color)
};

// ---------------------------------------------------------------- anexo depth/stencil
struct RgDepthStencilAttachment {
    ResourceId texture = kInvalidResource;
    RgLoadOp depth_load_op = RgLoadOp::DontCare;
    RgLoadOp stencil_load_op = RgLoadOp::DontCare;
    RgStoreOp depth_store_op = RgStoreOp::DontCare;
    RgStoreOp stencil_store_op = RgStoreOp::DontCare;
    float clear_depth = 1.0f;   // LoadAction.depth
    u32 clear_stencil = 0;      // LoadAction.stencil
};

// ---------------------------------------------------------------- draw segment (dentro de um passe)
struct RgDrawSegment {
    PassId pass = kInvalidPass;   // passe ao qual pertence
    const DrawState *ds = nullptr;// estado de desenho (pipeline key = fs_key(*ds))
    u32 first_index = 0;          // primeiro índice em MBatch::idx
    u32 index_count = 0;          // quantidade de índices
    u32 base_vertex = 0;          // para cverts / gbuf
    u32 scissor[4] = {0, 0, 0, 0};// scissor já computado (scissor_rect)
};

// ---------------------------------------------------------------- passe de renderização
struct RgPass {
    PassId id = kInvalidPass;
    std::string name;

    // Anexo(s)
    RgColorAttachment color;
    std::optional<RgDepthStencilAttachment> depth_stencil;

    // Dimensões do passe (rt.w*S, rt.h*H)
    u32 width = 0, height = 0;
    u32 samples = 1;   // MSAA

    // Sub-desenhos dentro do passe (um por MSeg)
    std::vector<RgDrawSegment> draws;

    // Recursos de leitura (texturas amostradas, input attachments)
    std::vector<ResourceId> sampled_textures;   // t0-t2 + cube faces
    std::vector<ResourceId> input_attachments;  // binding 14 se fetch

    // Uniforms / storage buffers (por draw: Uni, LUTs, VsParamsG, vertex/index buffers)
    std::vector<ResourceId> uniform_buffers;   // binding 0 (Uni por draw)

    // Compute (vertex shading GPU) antes do passe gráfico
    bool has_vertex_compute = false;
    std::vector<ResourceId> compute_inputs;    // vdata, vids, VsParamsG, gbuf
};

// ---------------------------------------------------------------- recurso do grafo
struct RgResource {
    ResourceId id = kInvalidResource;
    std::string name;
    RgFormat format = RgFormat::Undefined;
    u32 width = 0, height = 0;
    u32 layers = 1, levels = 1;
    VkSampleCountFlagBits samples = VK_SAMPLE_COUNT_1_BIT;
    bool is_render_target = false;
    bool is_transient = false;   // liberado após o frame
    bool is_buffer = false;
    bool external = false;       // recurso já existe fora do grafo (swapchain, etc.)
    size_t byte_size = 0;

    // Vínculo com o estado do 3DS (evita recriar recursos iguais)
    u32 guest_addr = 0;          // addr da memória do guest (RTConfig, tex addr)
    u32 guest_w = 0, guest_h = 0;
    u32 guest_fmt = 0;
    u64 version = 0;             // muda quando a cópia GPU muda (TargetState.version)

    // Rastreamento de ciclo de vida (preenchido em bake())
    std::unordered_set<PassId> readers;
    std::unordered_set<PassId> writers;
    PassId first_use_pass = kInvalidPass;
    PassId last_use_pass = kInvalidPass;
};

// ---------------------------------------------------------------- RenderGraph (forward declaration)
class RenderGraph;

// ---------------------------------------------------------------- PassBuilder
// API "immediate mode" para construir um passe, similar ao que vk_flush faz
// imperativamente.
class PassBuilder {
public:
    PassBuilder(RenderGraph &graph, std::string name);
    ~PassBuilder();

    PassBuilder &color_attachment(ResourceId tex, RgLoadOp load, RgStoreOp store,
                                  u32 clear_color = 0);
    PassBuilder &depth_stencil_attachment(ResourceId tex, RgLoadOp depth_load,
                                          RgLoadOp stencil_load,
                                          RgStoreOp depth_store,
                                          RgStoreOp stencil_store,
                                          float clear_depth = 1.0f,
                                          u32 clear_stencil = 0);
    PassBuilder &extent(u32 w, u32 h, VkSampleCountFlagBits samples = VK_SAMPLE_COUNT_1_BIT);

    // Adiciona um draw segment a este passe.
    PassBuilder &draw(const DrawState *ds, u32 first_index, u32 index_count,
                      u32 base_vertex = 0, const u32 scissor[4] = nullptr);

    // Recursos de leitura.
    PassBuilder &sampled_texture(ResourceId tex);
    PassBuilder &input_attachment(ResourceId tex);   // binding 14 (fetch)
    PassBuilder &uniform_buffer(ResourceId buf);     // binding 0 (Uni por draw)

    // Compute (vertex shading GPU).
    PassBuilder &vertex_compute(bool enable = true);
    PassBuilder &compute_input(ResourceId buf);      // vdata, vids, VsParamsG, gbuf

    PassId build();   // registra o passe no grafo e retorna seu id

private:
    RenderGraph &graph_;
    RgPass pass_;
    bool built_ = false;
};

// ---------------------------------------------------------------- RenderGraph
class RenderGraph {
public:
    RenderGraph();
    ~RenderGraph();

    // Define o device Vulkan (necessário para criar VkRenderPass, imagens, etc.).
    void set_device(VkDevice device) { device_ = device; }
    VkDevice device() const { return device_; }

    // Define o physical device (usado para escolher tipos de memória em cópias
    // de/para a guest memory).
    void set_physical_device(VkPhysicalDevice phys) { phys_ = phys; }
    VkPhysicalDevice physical_device() const { return phys_; }

    // Cria ou reusa um recurso. Se guest_addr/guest_w/h/fmt baterem com um
    // recurso existente e versão compatível, reusa (evita recriar texturas/RTs
    // iguais a cada frame — espelha TargetList).
    ResourceId create_or_find_resource(const RgResource &desc);

    // Importa um recurso Vulkan já existente (ex: imagem do swapchain).
    ResourceId import_external(VkImage image, VkImageView view, const RgResource &desc);
    ResourceId import_external_buffer(VkBuffer buffer, const RgResource &desc);

    // Constrói um passe via PassBuilder.
    PassBuilder begin_pass(std::string name);

    // Registra um passe já montado.
    PassId add_pass(RgPass pass);

    // Resolve dependências, cria physical passes e render pass infos.
    // Chame após declarar todos os passes/recursos.
    void bake();

    // Executa o grafo: resolve barreiras, load/store ops, transições de layout.
    // Chamado no lugar de hw_flush(rt, mb) / vk_flush(rt, mb).
    void execute(VkCommandBuffer cmd);

    // Após o frame: libera recursos transientes, atualiza versões (gpu_newer),
    // faz write-back para guest memory se necessário.
    void finish_frame();

    // Acesso a recursos físicos (após bake + setup_frame).
    VkImageView image_view(ResourceId id) const;
    VkImage image(ResourceId id) const;          // imagem Vulkan (para cópias de/para guest)
    VkBuffer buffer(ResourceId id) const;
    const RgResource &desc(ResourceId id) const; // descritor do recurso

    // Rastreamento de "o GPU tem conteúdo mais novo que a guest memory" (útil para
    // sincronização com guest memory: guest_read/writeback, guest_written, etc.).
    bool gpu_newer(ResourceId id) const;
    void set_gpu_newer(ResourceId id, bool v);

    // Sincronização com guest memory.
    // writeback_dirty_overlapping: escreve de volta (GPU -> guest) os render targets
    // sujos cujo intervalo de guest memory se sobrepõe a [paddr, paddr+size).
    void writeback_dirty_overlapping(u32 paddr, u32 size,
                                     VkQueue queue, VkCommandPool cmd_pool);
    // invalidate_overlapping: marca recursos sobrepostos como não-mais-novos na GPU
    // (a guest memory passou a ser a fonte verdadeira).
    void invalidate_overlapping(u32 paddr, u32 size);
    // Encontra um render target cujo intervalo de guest memory contém addr.
    ResourceId find_resource_by_guest(u32 addr);
    // Transferência de display: lê o render target `src` (GPU), aplica rotação /
    // conversão de pixels e grava em out_paddr (guest memory). Equivalente ao
    // encode_rot de vulkan.cpp.
    void display_transfer_to_guest(ResourceId src, u32 out_paddr, u32 out_w, u32 out_h,
                                   u32 flags, VkQueue queue, VkCommandPool cmd_pool);

    // Garante que o recurso tenha uma VkImage e VkImageView alocadas (para render targets).
    // Chame após create_or_find_resource/import_external antes de gravar comandos.
    bool ensure_image(ResourceId id);

    // Limpa estado por frame (mantém declarações/recursos).
    void reset_frame();

    u32 frame_index() const { return frame_index_; }

private:
    struct PhysicalResource {
        RgResource desc;
        VkImage image = VK_NULL_HANDLE;
        VkImageView view = VK_NULL_HANDLE;
        VkDeviceMemory memory = VK_NULL_HANDLE;
        VkBuffer buffer = VK_NULL_HANDLE;
        VkDeviceMemory buf_memory = VK_NULL_HANDLE;
        bool external = false;
        u32 frame_version = 0;
        bool gpu_newer = false;   // o GPU gravou conteúdo mais novo que a guest memory
        // Rastreamento de ciclo de vida (preenchido em bake())
        std::unordered_set<PassId> readers;
        std::unordered_set<PassId> writers;
        PassId first_use_pass = kInvalidPass;
        PassId last_use_pass = kInvalidPass;
    };

    struct PhysicalPass {
        PassId pass_id = kInvalidPass;
        VkRenderPass render_pass = VK_NULL_HANDLE;
        std::vector<VkImageView> color_attachments;
        VkImageView depth_stencil_attachment = VK_NULL_HANDLE;
        std::vector<VkClearValue> clear_values;
    };

    std::unordered_map<std::string, ResourceId> resource_by_name_;
    std::vector<PhysicalResource> resources_;
    std::vector<RgPass> passes_;
    std::vector<PhysicalPass> physical_passes_;
    VkDevice device_ = VK_NULL_HANDLE;
    VkPhysicalDevice phys_ = VK_NULL_HANDLE;
    u32 frame_index_ = 0;

    void bake_dependencies();
    void build_physical_passes();
    void build_render_pass_info();
    void record_physical_pass(VkCommandBuffer cmd, const PhysicalPass &pp);

    // Copia um render target para um buffer de staging host-visible (usado por
    // write-back para guest memory e pela transferência de display).
    void writeback_image_to_guest(ResourceId id, u32 paddr, u32 size,
                                  VkQueue queue, VkCommandPool cmd_pool);
};

}  // namespace gpu
