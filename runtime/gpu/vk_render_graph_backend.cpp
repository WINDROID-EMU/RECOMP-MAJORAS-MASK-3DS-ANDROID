// Adaptador do render graph do 3dsrecomp para a interface HwBackend.
// Fase 1: integração inicial.
//
// Este arquivo registra o backend "render-graph" na interface HwBackend e
// começa a converter o fluxo de vk_flush() para um render graph declarativo
// (inspirado nos conceitos do Granite, mas sem dependências externas que
// requeiram Vulkan 1.4+).
//
// Não depende do Granite externo. Usa nosso próprio render graph leve
// (runtime/gpu/vk_render_graph.h/.cpp).

#include "gpu/vk_render_graph_backend.h"

#include "gpu/pica.h"
#include "gpu/vk_render_graph.h"

#include <cstdio>
#include <cstring>
#include <mutex>
#include <unordered_map>
#include <vector>

#include <vulkan/vulkan.h>

namespace gpu {

// ---------------------------------------------------------------- contexto interno
struct RGContext {
    bool active = false;
    std::mutex mtx;
    RenderGraph graph;          // render graph do frame atual
    VkDevice device = VK_NULL_HANDLE;  // device Vulkan (envolvendo o de vulkan.cpp)
    VkQueue queue = VK_NULL_HANDLE;    // fila gráfica
    std::unordered_map<u32, ResourceId> grt_to_resource;  // addr guest -> resource id
};

// Contexto global (única instância por processo).
static RGContext g_rg_ctx;

// ---------------------------------------------------------------- ponteiros da HwBackend
static bool rg_init() {
    std::lock_guard<std::mutex> lk(g_rg_ctx.mtx);
    if (g_rg_ctx.active) return true;

    // TODO: envolver o VkDevice existente de vulkan.cpp (dev) ou criar um novo.
    // Por enquanto, deixamos inativo para não quebrar o build com vulkan.cpp
    // ainda como backend principal. Quando ativado, basta setar g_rg_ctx.device
    // e g_rg_ctx.queue com os handles do Vulkan do 3dsrecomp.
    g_rg_ctx.active = false;
    g_rg_ctx.graph.set_device(g_rg_ctx.device);
    return false;
}

static void rg_flush(const RTConfig &rt, const MBatch &b) {
    // Converte o MBatch em nós de render graph:
    //
    // 1. Recurso de cor (rt.color_addr) -> anexo de cor
    // 2. Recurso de profundidade (rt.depth_addr) -> anexo de profundidade (opcional)
    // 3. Para cada segmento (MSeg): um draw no passe
    // 4. Texturas amostradas, uniformes, LUTs, samplers -> inputs do passe
    // 5. Input attachment (binding 14) se fetch (blend programável)
    //
    // Depois: graph.bake(), graph.setup_frame(), graph.record(), submit.
    std::lock_guard<std::mutex> lk(g_rg_ctx.mtx);
    (void)rt;
    (void)b;

    // Reinicia o grafo para este frame.
    g_rg_ctx.graph.reset_frame();

    // TODO: criar recursos e passes aqui, usando:
    //   g_rg_ctx.graph.begin_pass("draw_pass")
    //   .color_attachment(...)
    //   .depth_stencil_attachment(...)
    //   .draw(ds, first, count, base_vertex, scissor)
    //   .sampled_texture(...)
    //   .input_attachment(...)
    //   .uniform_buffer(...)
    //   .build()
    //
    // Depois:
    //   g_rg_ctx.graph.bake();
    //   g_rg_ctx.graph.execute(cmd);
    //   g_rg_ctx.graph.finish_frame();
}

// ---------------------------------------------------------------- stubs restantes
static const void *rg_vs_kernel(const ShaderProgram *p, u32 entry, const ShaderSetup &s) {
    (void)p;
    (void)entry;
    (void)s;
    return nullptr;  // CPU shadeia (fallback aceitável na Fase 1)
}

static void rg_guest_read(u32 paddr, u32 size) {
    // TODO: garantir coerência: write-back de targets que tocam esse range,
    // depois importar da guest memory para a imagem GPU.
    (void)paddr;
    (void)size;
}

static void rg_guest_written(u32 paddr, u32 size, bool definite) {
    // TODO: invalidar caches de texturas/targets que se sobrepõem a esse range.
    (void)paddr;
    (void)size;
    (void)definite;
}

static void rg_guest_prewrite(u32 paddr, u32 size) {
    // TODO: write-back de targets que serão sobrescritos pelo CPU.
    (void)paddr;
    (void)size;
}

static void rg_writeback_all() {
    // TODO: escrever todos os targets GPU sujos de volta à guest memory.
}

static void rg_poll() {
    std::lock_guard<std::mutex> lk(g_rg_ctx.mtx);
    g_rg_ctx.graph.reset_frame();
}

static bool rg_texture_copy(u32 in_paddr, u32 out_paddr, u32 size,
                            u32 in_width, u32 in_gap, u32 out_width, u32 out_gap) {
    (void)in_paddr; (void)out_paddr; (void)size;
    (void)in_width; (void)in_gap; (void)out_width; (void)out_gap;
    return false;
}

static bool rg_gpu_transfer(u32 in_paddr, u32 out_paddr, u32 in_dims,
                            u32 out_dims, u32 flags) {
    (void)in_paddr; (void)out_paddr; (void)in_dims;
    (void)out_dims; (void)flags;
    return false;
}

static bool rg_surface_for(u32 addr, u32 w, u32 h, u32 fmt) {
    (void)addr; (void)w; (void)h; (void)fmt;
    return false;
}

static void rg_end_list() {
    // TODO: submeter o grafo à fila Vulkan.
}

static bool rg_defer_transfer(u32 in_paddr, u32 out_paddr, u32 in_dims,
                              u32 out_dims, u32 flags, u32 out_size) {
    (void)in_paddr; (void)out_paddr; (void)in_dims;
    (void)out_dims; (void)flags; (void)out_size;
    return false;
}

static void rg_display_transfer(u32 in_paddr, u32 out_paddr, u32 in_dims,
                                u32 out_dims, u32 flags) {
    // TODO: passe de transferência de display (encode_rot equivalente).
    (void)in_paddr; (void)out_paddr; (void)in_dims;
    (void)out_dims; (void)flags;
}

static bool rg_gpu_made(u32 paddr, u32 size) {
    (void)paddr; (void)size;
    return false;
}

static void rg_note_gpu_output(u32 paddr, u32 size) { (void)paddr; (void)size; }

static bool rg_get_display_image_for(u32 fb_paddr, u32 stride, u32 lines,
                                     const u32 **rgba, int *w, int *h) {
    (void)fb_paddr; (void)stride; (void)lines; (void)rgba; (void)w; (void)h;
    return false;
}

static u64 rg_use_display_image(u32 fb_paddr, u32 stride, u32 lines, u64 have,
                                const std::function<void(const ScreenImage &)> &fn) {
    (void)fb_paddr; (void)stride; (void)lines; (void)have; (void)fn;
    return 0;
}

static bool rg_get_display_image(int screen, const u32 **rgba, int *w, int *h) {
    (void)screen; (void)rgba; (void)w; (void)h;
    return false;
}

static void rg_set_scale(int s) { (void)s; }
static int rg_scale() { return 1; }
static bool rg_scale_is_auto() { return false; }
static float rg_busy() { return 0.0f; }

static void rg_set_texture_filter(int mode) { (void)mode; }
static int rg_texture_filter_count() { return 1; }
static const char *rg_texture_filter_name(int mode) {
    (void)mode;
    return "Off";
}

static void rg_set_clear_after_top_transfer(bool on) { (void)on; }
static void rg_set_key_black_bottom(bool on) { (void)on; }

static int rg_emit_shaders(int argc, char **argv) {
    (void)argc; (void)argv;
    LOG("gpu render graph: --emit-shaders not implemented yet\n");
    return 1;
}

static bool rg_present_device(PresentDevice *pd) {
    (void)pd;
    return false;
}
static u64 rg_present_image_create(int w, int h) {
    (void)w; (void)h;
    return 0;
}
static void rg_present_image_destroy(u64 image) { (void)image; }
static void rg_present_hold(bool on) { (void)on; }

// ---------------------------------------------------------------- registro do backend
static HwBackend g_rg_backend = {
    .name = "render-graph",
    .init = rg_init,
    .flush = rg_flush,
    .vs_kernel = rg_vs_kernel,
    .guest_read = rg_guest_read,
    .guest_written = rg_guest_written,
    .guest_prewrite = rg_guest_prewrite,
    .writeback_all = rg_writeback_all,
    .poll = rg_poll,
    .texture_copy = rg_texture_copy,
    .gpu_transfer = rg_gpu_transfer,
    .surface_for = rg_surface_for,
    .end_list = rg_end_list,
    .defer_transfer = rg_defer_transfer,
    .display_transfer = rg_display_transfer,
    .gpu_made = rg_gpu_made,
    .note_gpu_output = rg_note_gpu_output,
    .get_display_image_for = rg_get_display_image_for,
    .use_display_image = rg_use_display_image,
    .get_display_image = rg_get_display_image,
    .set_scale = rg_set_scale,
    .scale = rg_scale,
    .scale_is_auto = rg_scale_is_auto,
    .busy = rg_busy,
    .set_texture_filter = rg_set_texture_filter,
    .texture_filter_count = rg_texture_filter_count,
    .texture_filter_name = rg_texture_filter_name,
    .set_clear_after_top_transfer = rg_set_clear_after_top_transfer,
    .set_key_black_bottom = rg_set_key_black_bottom,
    .emit_shaders = rg_emit_shaders,
    .present_device = rg_present_device,
    .present_image_create = rg_present_image_create,
    .present_image_destroy = rg_present_image_destroy,
    .present_hold = rg_present_hold,
};

bool rg_backend_init() {
    return rg_init();
}

const HwBackend *rg_backend() {
    return &g_rg_backend;
}

RGContext *rg_context() {
    return &g_rg_ctx;
}

}  // namespace gpu
