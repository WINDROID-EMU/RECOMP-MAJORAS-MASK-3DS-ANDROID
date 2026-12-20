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

    // O render graph reusa o device Vulkan já inicializado pelo 3dsrecomp (vulkan.cpp).
    // Se ainda não estiver ativo (ex.: GPU_BACKEND=render-graph), inicializa-o agora.
    if (!rg_dev_init()) return false;
    g_rg_ctx.device = rg_dev();
    g_rg_ctx.queue = rg_queue();
    if (g_rg_ctx.device == VK_NULL_HANDLE || g_rg_ctx.queue == VK_NULL_HANDLE) return false;

    g_rg_ctx.graph.set_device(g_rg_ctx.device);
    g_rg_ctx.graph.set_physical_device(rg_phys());
    g_rg_ctx.active = true;
    return true;
}

static void rg_flush(const RTConfig &rt, const MBatch &b) {
    std::lock_guard<std::mutex> lk(g_rg_ctx.mtx);
    if (!g_rg_ctx.active) return;

    // Reinicia o estado de passe deste frame (mantém os recursos/declarações).
    g_rg_ctx.graph.reset_frame();

    if (b.empty() || !rt.color_addr || !pptr(rt.color_addr)) return;

    // Dimensões efetivas (escala interna do backend Vulkan).
    const u32 S = rg_S();
    u32 w = rt.w * S;
    u32 h = rt.h * S;

    // --- Recurso de cor (render target) ---
    RgResource color_res;
    color_res.name = "color_rt";
    color_res.format = RgFormat::R8G8B8A8_UNORM;
    color_res.width = w;
    color_res.height = h;
    color_res.samples = VK_SAMPLE_COUNT_1_BIT;
    color_res.is_render_target = true;
    color_res.byte_size = (u64)w * h * 4;
    color_res.guest_addr = rt.color_addr;
    color_res.guest_w = rt.w;
    color_res.guest_h = rt.h;
    color_res.guest_fmt = rt.color_fmt;
    ResourceId color_id = g_rg_ctx.graph.create_or_find_resource(color_res);
    g_rg_ctx.graph.set_gpu_newer(color_id, true);
    if (!g_rg_ctx.graph.ensure_image(color_id)) {
        LOG("gpu render graph: falha ao alocar imagem do render target de cor\n");
        return;
    }

    // --- Recurso de profundidade (opcional) ---
    bool has_depth = rt.depth_addr && pptr(rt.depth_addr);
    ResourceId depth_id = kInvalidResource;
    if (has_depth) {
        RgResource depth_res;
        depth_res.name = "depth_rt";
        depth_res.format = RgFormat::D32_SFLOAT_S8_UINT;
        depth_res.width = w;
        depth_res.height = h;
        depth_res.samples = VK_SAMPLE_COUNT_1_BIT;
        depth_res.is_render_target = true;
        depth_res.byte_size = (u64)w * h * 4;
        depth_res.guest_addr = rt.depth_addr;
        depth_res.guest_w = rt.w;
        depth_res.guest_h = rt.h;
        depth_res.guest_fmt = rt.depth_fmt;
        depth_id = g_rg_ctx.graph.create_or_find_resource(depth_res);
        g_rg_ctx.graph.set_gpu_newer(depth_id, true);
        if (!g_rg_ctx.graph.ensure_image(depth_id)) {
            LOG("gpu render graph: falha ao alocar imagem do render target de profundidade\n");
            depth_id = kInvalidResource;
            has_depth = false;
        }
    }

    // --- Constrói o passe de desenho ---
    PassBuilder pb = g_rg_ctx.graph.begin_pass("draw_pass");
    pb.color_attachment(color_id, RgLoadOp::Load, RgStoreOp::Store, 0)
      .extent(w, h, VK_SAMPLE_COUNT_1_BIT);

    if (has_depth && depth_id != kInvalidResource) {
        pb.depth_stencil_attachment(depth_id,
                                    RgLoadOp::Load, RgLoadOp::Load,
                                    RgStoreOp::Store, RgStoreOp::Store,
                                    1.0f, 0);
    }

    // Para cada segmento (MSeg) do batch, adiciona um draw.
    for (const MSeg &seg : b.segs) {
        const DrawState *ds = seg.ds;
        if (!ds || ds->skip || ds->gas || ds->shadow_mode) continue;

        u32 scissor[4] = {0, 0, w, h};

        pb.draw(ds, seg.first, seg.count, 0, scissor)
          .uniform_buffer(kInvalidResource);
    }

    pb.build();

    // --- Bake e grava no command buffer do Vulkan ---
    g_rg_ctx.graph.bake();
    if (VkCommandBuffer cmd = rg_rec()) {
        g_rg_ctx.graph.execute(cmd);
    }
    // O command buffer fica aberto; rg_end_list() encerra e submete na fila
    // (com o timeline semáforo). rg_poll() redefine o grafo no próximo frame.
}

// ---------------------------------------------------------------- stubs restantes
static const void *rg_vs_kernel(const ShaderProgram *p, u32 entry, const ShaderSetup &s) {
    (void)p;
    (void)entry;
    (void)s;
    return nullptr;  // CPU shadeia (fallback aceitável na Fase 1)
}

static void rg_guest_read(u32 paddr, u32 size) {
    // Garante coerência com a guest memory: termina os desenhos pendentes na GPU e
    // escreve de volta os render targets sujos que serão lidos nesse intervalo.
    std::lock_guard<std::mutex> lk(g_rg_ctx.mtx);
    if (!g_rg_ctx.active) return;
    rg_submit();
    g_rg_ctx.graph.writeback_dirty_overlapping(paddr, size, g_rg_ctx.queue, rg_cmd_pool());
}

static void rg_guest_written(u32 paddr, u32 size, bool definite) {
    (void)definite;
    // A guest memory foi sobrescrita por uma operação não-render: as cópias da GPU
    // dos render targets sobrepostos ficam desatualizadas (não-mais-novas).
    std::lock_guard<std::mutex> lk(g_rg_ctx.mtx);
    if (!g_rg_ctx.active) return;
    g_rg_ctx.graph.invalidate_overlapping(paddr, size);
}

static void rg_guest_prewrite(u32 paddr, u32 size) {
    // Antes da guest memory ser sobrescrita (fill/transfer/cópia), escreve de volta
    // os render targets sujos sobrepostos para preservar o conteúdo do GPU.
    std::lock_guard<std::mutex> lk(g_rg_ctx.mtx);
    if (!g_rg_ctx.active) return;
    rg_submit();
    g_rg_ctx.graph.writeback_dirty_overlapping(paddr, size, g_rg_ctx.queue, rg_cmd_pool());
    g_rg_ctx.graph.invalidate_overlapping(paddr, size);
}

static void rg_writeback_all() {
    // Escreve todos os render targets GPU sujos de volta à guest memory.
    std::lock_guard<std::mutex> lk(g_rg_ctx.mtx);
    if (!g_rg_ctx.active) return;
    rg_submit();
    g_rg_ctx.graph.writeback_dirty_overlapping(0, 0xffffffffu, g_rg_ctx.queue, rg_cmd_pool());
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
    // Encerra o command buffer e submete na fila Vulkan com o timeline semáforo.
    std::lock_guard<std::mutex> lk(g_rg_ctx.mtx);
    if (!g_rg_ctx.active) return;
    rg_submit();
    g_rg_ctx.graph.finish_frame();
}

static bool rg_defer_transfer(u32 in_paddr, u32 out_paddr, u32 in_dims,
                              u32 out_dims, u32 flags, u32 out_size) {
    (void)in_paddr; (void)out_paddr; (void)in_dims;
    (void)out_dims; (void)flags; (void)out_size;
    return false;
}

static void rg_display_transfer(u32 in_paddr, u32 out_paddr, u32 in_dims,
                                u32 out_dims, u32 flags) {
    // Transferência de display: lê do render target de origem (in_paddr), aplica
    // rotação/conversão de pixels e grava no buffer de display (out_paddr).
    // Equivalente ao encode_rot de vulkan.cpp.
    std::lock_guard<std::mutex> lk(g_rg_ctx.mtx);
    if (!g_rg_ctx.active) return;
    rg_submit();  // garante que o GPU terminou de renderizar a origem

    ResourceId src = g_rg_ctx.graph.find_resource_by_guest(in_paddr);
    if (src == kInvalidResource) return;

    // Dimensões de saída: out_dims (low16 = largura, high16 = linhas) ou as do target.
    u32 out_w = out_dims & 0xffff;
    u32 out_h = out_dims >> 16;
    g_rg_ctx.graph.display_transfer_to_guest(src, out_paddr, out_w, out_h, flags,
                                             g_rg_ctx.queue, rg_cmd_pool());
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
