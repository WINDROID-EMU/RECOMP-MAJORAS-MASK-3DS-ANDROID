// Render graph leve para o backend Vulkan do 3dsrecomp (Fase 1).
//
// Implementação: declaração de recursos e passes, bake() resolve
// dependências físicas, setup_frame() vincula swapchain, record() grava
// comandos em um command buffer.
//
// Arquivo complementar: runtime/gpu/vk_render_graph.h

#include "gpu/vk_render_graph.h"

#include <algorithm>
#include <cstring>
#include <iostream>
#include <set>

namespace gpu {

// ============================================================================
// PassBuilder
// ============================================================================

PassBuilder::PassBuilder(RenderGraph &graph, std::string name)
    : graph_(graph) {
    pass_.name = std::move(name);
}

PassBuilder::~PassBuilder() = default;

PassBuilder &PassBuilder::color_attachment(ResourceId tex, RgLoadOp load,
                                           RgStoreOp store, u32 clear_color) {
    pass_.color.texture = tex;
    pass_.color.load_op = load;
    pass_.color.store_op = store;
    pass_.color.clear_color = clear_color;
    return *this;
}

PassBuilder &PassBuilder::depth_stencil_attachment(ResourceId tex,
                                                   RgLoadOp depth_load,
                                                   RgLoadOp stencil_load,
                                                   RgStoreOp depth_store,
                                                   RgStoreOp stencil_store,
                                                   float clear_depth,
                                                   u32 clear_stencil) {
    RgDepthStencilAttachment dsa;
    dsa.texture = tex;
    dsa.depth_load_op = depth_load;
    dsa.stencil_load_op = stencil_load;
    dsa.depth_store_op = depth_store;
    dsa.stencil_store_op = stencil_store;
    dsa.clear_depth = clear_depth;
    dsa.clear_stencil = clear_stencil;
    pass_.depth_stencil = dsa;
    return *this;
}

PassBuilder &PassBuilder::extent(u32 w, u32 h, VkSampleCountFlagBits samples) {
    pass_.width = w;
    pass_.height = h;
    pass_.samples = samples;
    return *this;
}

PassBuilder &PassBuilder::draw(const DrawState *ds, u32 first_index,
                               u32 index_count, u32 base_vertex,
                               const u32 scissor[4]) {
    RgDrawSegment seg;
    seg.ds = ds;
    seg.first_index = first_index;
    seg.index_count = index_count;
    seg.base_vertex = base_vertex;
    if (scissor) {
        seg.scissor[0] = scissor[0];
        seg.scissor[1] = scissor[1];
        seg.scissor[2] = scissor[2];
        seg.scissor[3] = scissor[3];
    }
    pass_.draws.push_back(std::move(seg));
    return *this;
}

PassBuilder &PassBuilder::sampled_texture(ResourceId tex) {
    pass_.sampled_textures.push_back(tex);
    return *this;
}

PassBuilder &PassBuilder::input_attachment(ResourceId tex) {
    pass_.input_attachments.push_back(tex);
    return *this;
}

PassBuilder &PassBuilder::uniform_buffer(ResourceId buf) {
    pass_.uniform_buffers.push_back(buf);
    return *this;
}

PassBuilder &PassBuilder::vertex_compute(bool enable) {
    pass_.has_vertex_compute = enable;
    return *this;
}

PassBuilder &PassBuilder::compute_input(ResourceId buf) {
    pass_.compute_inputs.push_back(buf);
    return *this;
}

PassId PassBuilder::build() {
    if (built_) return pass_.id;
    built_ = true;
    pass_.id = graph_.add_pass(pass_);
    return pass_.id;
}

// ============================================================================
// RenderGraph
// ============================================================================

RenderGraph::RenderGraph() = default;

RenderGraph::~RenderGraph() {
    for (auto &res : resources_) {
        if (res.view != VK_NULL_HANDLE) {
            vkDestroyImageView(device_, res.view, nullptr);
        }
        if (res.image != VK_NULL_HANDLE) {
            vkDestroyImage(device_, res.image, nullptr);
        }
        if (res.buffer != VK_NULL_HANDLE) {
            vkDestroyBuffer(device_, res.buffer, nullptr);
        }
    }
    for (auto &rp : physical_passes_) {
        if (rp.render_pass != VK_NULL_HANDLE) {
            vkDestroyRenderPass(device_, rp.render_pass, nullptr);
        }
    }
}

ResourceId RenderGraph::create_or_find_resource(const RgResource &desc) {
    // Tenta reusa recurso existente com mesmo guest_addr e versão compatível.
    for (size_t i = 0; i < resources_.size(); ++i) {
        const auto &r = resources_[i];
        if (!r.desc.external && r.desc.guest_addr == desc.guest_addr &&
            r.desc.guest_w == desc.guest_w && r.desc.guest_h == desc.guest_h &&
            r.desc.guest_fmt == desc.guest_fmt && !r.desc.is_transient) {
            return static_cast<ResourceId>(i);
        }
    }
    PhysicalResource res;
    res.desc = desc;
    res.external = false;
    resources_.push_back(std::move(res));
    return static_cast<ResourceId>(resources_.size() - 1);
}

ResourceId RenderGraph::import_external(VkImage image, VkImageView view,
                                        const RgResource &desc) {
    PhysicalResource res;
    res.desc = desc;
    res.external = true;
    res.image = image;
    res.view = view;
    resources_.push_back(std::move(res));
    return static_cast<ResourceId>(resources_.size() - 1);
}

ResourceId RenderGraph::import_external_buffer(VkBuffer buffer,
                                                const RgResource &desc) {
    PhysicalResource res;
    res.desc = desc;
    res.external = true;
    res.buffer = buffer;
    resources_.push_back(std::move(res));
    return static_cast<ResourceId>(resources_.size() - 1);
}

PassBuilder RenderGraph::begin_pass(std::string name) {
    return PassBuilder(*this, std::move(name));
}

PassId RenderGraph::add_pass(RgPass pass) {
    if (pass.id == kInvalidPass) {
        pass.id = static_cast<PassId>(passes_.size());
    }
    passes_.push_back(std::move(pass));
    return passes_.back().id;
}

void RenderGraph::execute(VkCommandBuffer cmd) {
    // TODO: gravar cada passe físico em cmd, com barriers entre eles.
    (void)cmd;
    for (auto &pp : physical_passes_) {
        record_physical_pass(cmd, pp);
    }
}

void RenderGraph::finish_frame() {
    // TODO: liberar transient resources, atualizar versões, write-back.
    ++frame_index_;
}

VkImageView RenderGraph::image_view(ResourceId id) const {
    if (id >= resources_.size()) return VK_NULL_HANDLE;
    return resources_[id].view;
}

VkImage RenderGraph::image(ResourceId id) const {
    if (id >= resources_.size()) return VK_NULL_HANDLE;
    return resources_[id].image;
}

VkBuffer RenderGraph::buffer(ResourceId id) const {
    if (id >= resources_.size()) return VK_NULL_HANDLE;
    return resources_[id].buffer;
}

const RgResource &RenderGraph::desc(ResourceId id) const {
    static const RgResource invalid;
    if (id >= resources_.size()) return invalid;
    return resources_[id].desc;
}

bool RenderGraph::gpu_newer(ResourceId id) const {
    if (id >= resources_.size()) return false;
    return resources_[id].gpu_newer;
}

void RenderGraph::set_gpu_newer(ResourceId id, bool v) {
    if (id >= resources_.size()) return;
    resources_[id].gpu_newer = v;
}

void RenderGraph::reset_frame() {
    // Destroi os render passes do frame anterior e limpa os passes, mas mantém os
    // recursos (declarações), que são reusados de frame a frame (espelha TargetList).
    for (auto &pp : physical_passes_)
        if (pp.render_pass != VK_NULL_HANDLE) {
            vkDestroyRenderPass(device_, pp.render_pass, nullptr);
            pp.render_pass = VK_NULL_HANDLE;
        }
    physical_passes_.clear();
    passes_.clear();
    for (auto &res : resources_)
        res.frame_version = 0;
}

namespace {
// Quantos bytes um texel ocupa (só formatos de cor; profundidade não é copiada).
u32 rg_texel_bytes(RgFormat f) {
    switch (f) {
        case RgFormat::R8G8B8A8_UNORM: return 4;
        case RgFormat::R8G8B8_UNORM:   return 3;
        case RgFormat::R5G6B5_UNORM:
        case RgFormat::R5G5B5A1_UNORM:
        case RgFormat::R4G4B4A4_UNORM: return 2;
        default:                       return 0;
    }
}

// Índice de um tipo de memória do physical device que satisface as propriedades pedidas.
u32 memory_type_index(VkPhysicalDevice phys, u32 type_bits, VkMemoryPropertyFlags props) {
    VkPhysicalDeviceMemoryProperties mp{};
    vkGetPhysicalDeviceMemoryProperties(phys, &mp);
    for (u32 i = 0; i < mp.memoryTypeCount; ++i)
        if ((type_bits & (1u << i)) && (mp.memoryTypes[i].propertyFlags & props) == props)
            return i;
    return ~0u;
}

bool ranges_overlap(u32 a, u32 asz, u32 b, u32 bsz) {
    return asz && bsz && !(b >= a + asz || a >= b + bsz);
}
}  // namespace

void RenderGraph::invalidate_overlapping(u32 paddr, u32 size) {
    // A guest memory sobrescreveu esse intervalo: as cópias da GPU estão agora
    // desatualizadas (não-mais-novas).
    for (auto &res : resources_) {
        u32 rsize = res.desc.byte_size;
        if (rsize == 0)
            rsize = (u32)((u64)res.desc.width * res.desc.height * rg_texel_bytes(res.desc.format));
        if (ranges_overlap(res.desc.guest_addr, rsize, paddr, size))
            res.gpu_newer = false;
    }
}

void RenderGraph::writeback_image_to_guest(ResourceId id, u32 paddr, u32 size,
                                           VkQueue queue, VkCommandPool cmd_pool) {
    auto &res = resources_[id];
    if (!res.desc.is_render_target || !res.image || !res.gpu_newer) return;

    u32 raddr = res.desc.guest_addr;
    u32 rsize = res.desc.byte_size;
    if (rsize == 0)
        rsize = (u32)((u64)res.desc.width * res.desc.height * rg_texel_bytes(res.desc.format));
    if (!ranges_overlap(raddr, rsize, paddr, size)) return;

    const u32 tb = rg_texel_bytes(res.desc.format);
    if (tb == 0) return;  // não sabemos copiar (ex.: profundidade)

    VkDeviceSize bsize = (VkDeviceSize)res.desc.width * res.desc.height * tb;
    u32 mt = memory_type_index(phys_, ~0u,
                               VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    if (mt == ~0u) return;  // sem memória host-visible coerente: não dá copiar de volta

    // Buffer de staging host-visible: destino da cópia imagem -> buffer.
    VkBuffer buf = VK_NULL_HANDLE;
    VkDeviceMemory mem = VK_NULL_HANDLE;
    void *mapped = nullptr;
    {
        VkBufferCreateInfo bi{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
        bi.size = bsize;
        bi.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
        if (vkCreateBuffer(device_, &bi, nullptr, &buf) != VK_SUCCESS) return;
        VkMemoryRequirements mr{};
        vkGetBufferMemoryRequirements(device_, buf, &mr);
        VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        ai.allocationSize = mr.size;
        ai.memoryTypeIndex = mt;
        if (vkAllocateMemory(device_, &ai, nullptr, &mem) != VK_SUCCESS) {
            vkDestroyBuffer(device_, buf, nullptr);
            return;
        }
        vkBindBufferMemory(device_, buf, mem, 0);
        if (vkMapMemory(device_, mem, 0, VK_WHOLE_SIZE, 0, &mapped) != VK_SUCCESS) {
            vkFreeMemory(device_, mem, nullptr);
            vkDestroyBuffer(device_, buf, nullptr);
            return;
        }
    }

    // Command buffer temporário (one-time): transição, cópia, transição de volta.
    VkCommandBuffer cb = VK_NULL_HANDLE;
    {
        VkCommandBufferAllocateInfo ai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        ai.commandPool = cmd_pool;
        ai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        ai.commandBufferCount = 1;
        if (vkAllocateCommandBuffers(device_, &ai, &cb) != VK_SUCCESS) {
            vkUnmapMemory(device_, mem);
            vkFreeMemory(device_, mem, nullptr);
            vkDestroyBuffer(device_, buf, nullptr);
            return;
        }
        VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        vkBeginCommandBuffer(cb, &bi);

        auto barrier = [&](VkImageLayout old_l, VkImageLayout new_l,
                           VkPipelineStageFlagBits src, VkPipelineStageFlagBits dst,
                           VkAccessFlagBits sacc, VkAccessFlagBits dacc) {
            VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
            b.srcAccessMask = sacc; b.dstAccessMask = dacc;
            b.oldLayout = old_l; b.newLayout = new_l;
            b.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            b.image = res.image;
            b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
            vkCmdPipelineBarrier(cb, src, dst, 0, 0, nullptr, 0, nullptr, 1, &b);
        };
        barrier(VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT);

        VkBufferImageCopy region{};
        region.bufferOffset = 0;
        region.bufferRowLength = 0;   // linhas justas
        region.bufferImageHeight = 0;
        region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        region.imageOffset = {0, 0, 0};
        region.imageExtent = {res.desc.width, res.desc.height, 1};
        vkCmdCopyImageToBuffer(cb, res.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, buf, 1, &region);

        barrier(VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                VK_ACCESS_TRANSFER_READ_BIT, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT);

        vkEndCommandBuffer(cb);
    }

    VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    si.commandBufferCount = 1; si.pCommandBuffers = &cb;
    VkFence fence = VK_NULL_HANDLE;
    VkFenceCreateInfo fi{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    vkCreateFence(device_, &fi, nullptr, &fence);
    vkQueueSubmit(queue, 1, &si, fence);
    vkWaitForFences(device_, 1, &fence, VK_TRUE, UINT64_MAX);
    vkDestroyFence(device_, fence, nullptr);

    // Copia do staging para a guest memory (apenas o intervalo pedido).
    u32 off = paddr - raddr;   // paddr >= raddr garante overlaps
    u32 count = size;
    if (off + count > rsize) count = rsize - off;
    if (count && mapped && pptr(paddr))
        std::memcpy(pptr(paddr), (const u8 *)mapped + off, count);

    vkUnmapMemory(device_, mem);
    vkFreeMemory(device_, mem, nullptr);
    vkDestroyBuffer(device_, buf, nullptr);
    vkFreeCommandBuffers(device_, cmd_pool, 1, &cb);

    res.gpu_newer = false;
}

void RenderGraph::writeback_dirty_overlapping(u32 paddr, u32 size,
                                              VkQueue queue, VkCommandPool cmd_pool) {
    if (device_ == VK_NULL_HANDLE || phys_ == VK_NULL_HANDLE || queue == VK_NULL_HANDLE ||
        cmd_pool == VK_NULL_HANDLE)
        return;
    for (size_t i = 0; i < resources_.size(); ++i) {
        auto &res = resources_[i];
        if (!res.desc.is_render_target || !res.gpu_newer) continue;
        u32 raddr = res.desc.guest_addr;
        u32 rsize = res.desc.byte_size;
        if (rsize == 0)
            rsize = (u32)((u64)res.desc.width * res.desc.height * rg_texel_bytes(res.desc.format));
        if (!ranges_overlap(raddr, rsize, paddr, size)) continue;
        writeback_image_to_guest(static_cast<ResourceId>(i), paddr, size, queue, cmd_pool);
    }
}

ResourceId RenderGraph::find_resource_by_guest(u32 addr) {
    // Encontra um render target cujo intervalo de guest memory contém addr.
    for (size_t i = 0; i < resources_.size(); ++i) {
        const auto &res = resources_[i];
        if (!res.desc.is_render_target) continue;
        u32 rsize = res.desc.byte_size;
        if (rsize == 0)
            rsize = (u32)((u64)res.desc.width * res.desc.height * rg_texel_bytes(res.desc.format));
        if (addr >= res.desc.guest_addr && addr < res.desc.guest_addr + rsize)
            return static_cast<ResourceId>(i);
    }
    return kInvalidResource;
}

void RenderGraph::display_transfer_to_guest(ResourceId src, u32 out_paddr, u32 out_w, u32 out_h,
                                            u32 flags, VkQueue queue, VkCommandPool cmd_pool) {
    // Lê o render target `src` na GPU, aplica rotação/conversão de pixels e grava
    // o resultado em out_paddr (guest memory) — equivalente ao encode_rot().
    if (device_ == VK_NULL_HANDLE || phys_ == VK_NULL_HANDLE || queue == VK_NULL_HANDLE ||
        cmd_pool == VK_NULL_HANDLE || src >= resources_.size())
        return;
    auto &res = resources_[src];
    if (!res.image || res.desc.width == 0 || res.desc.height == 0) return;
    if (out_w == 0) out_w = res.desc.width;
    if (out_h == 0) out_h = res.desc.height;

    const u32 tb = rg_texel_bytes(res.desc.format);
    if (tb == 0) return;  // não sabemos copiar (ex.: profundidade)
    VkDeviceSize bsize = (VkDeviceSize)res.desc.width * res.desc.height * tb;
    u32 mt = memory_type_index(phys_, ~0u,
                               VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    if (mt == ~0u) return;  // sem memória host-visible coerente

    // Buffer de staging host-visible: destino da cópia imagem -> buffer.
    VkBuffer buf = VK_NULL_HANDLE;
    VkDeviceMemory mem = VK_NULL_HANDLE;
    void *mapped = nullptr;
    {
        VkBufferCreateInfo bi{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
        bi.size = bsize;
        bi.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
        if (vkCreateBuffer(device_, &bi, nullptr, &buf) != VK_SUCCESS) return;
        VkMemoryRequirements mr{};
        vkGetBufferMemoryRequirements(device_, buf, &mr);
        VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        ai.allocationSize = mr.size;
        ai.memoryTypeIndex = mt;
        if (vkAllocateMemory(device_, &ai, nullptr, &mem) != VK_SUCCESS) {
            vkDestroyBuffer(device_, buf, nullptr);
            return;
        }
        vkBindBufferMemory(device_, buf, mem, 0);
        if (vkMapMemory(device_, mem, 0, VK_WHOLE_SIZE, 0, &mapped) != VK_SUCCESS) {
            vkFreeMemory(device_, mem, nullptr);
            vkDestroyBuffer(device_, buf, nullptr);
            return;
        }
    }

    // Command buffer temporário (one-time): transição, cópia, transição de volta.
    VkCommandBuffer cb = VK_NULL_HANDLE;
    {
        VkCommandBufferAllocateInfo ai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        ai.commandPool = cmd_pool;
        ai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        ai.commandBufferCount = 1;
        if (vkAllocateCommandBuffers(device_, &ai, &cb) != VK_SUCCESS) {
            vkUnmapMemory(device_, mem);
            vkFreeMemory(device_, mem, nullptr);
            vkDestroyBuffer(device_, buf, nullptr);
            return;
        }
        VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        vkBeginCommandBuffer(cb, &bi);

        auto barrier = [&](VkImageLayout old_l, VkImageLayout new_l,
                           VkPipelineStageFlagBits src, VkPipelineStageFlagBits dst,
                           VkAccessFlagBits sacc, VkAccessFlagBits dacc) {
            VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
            b.srcAccessMask = sacc; b.dstAccessMask = dacc;
            b.oldLayout = old_l; b.newLayout = new_l;
            b.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            b.image = res.image;
            b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
            vkCmdPipelineBarrier(cb, src, dst, 0, 0, nullptr, 0, nullptr, 1, &b);
        };
        barrier(VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT);

        VkBufferImageCopy region{};
        region.bufferOffset = 0;
        region.bufferRowLength = 0;
        region.bufferImageHeight = 0;
        region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        region.imageOffset = {0, 0, 0};
        region.imageExtent = {res.desc.width, res.desc.height, 1};
        vkCmdCopyImageToBuffer(cb, res.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, buf, 1, &region);

        barrier(VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                VK_ACCESS_TRANSFER_READ_BIT, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT);

        vkEndCommandBuffer(cb);
    }

    VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    si.commandBufferCount = 1; si.pCommandBuffers = &cb;
    VkFence fence = VK_NULL_HANDLE;
    VkFenceCreateInfo fi{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    vkCreateFence(device_, &fi, nullptr, &fence);
    vkQueueSubmit(queue, 1, &si, fence);
    vkWaitForFences(device_, 1, &fence, VK_TRUE, UINT64_MAX);
    vkDestroyFence(device_, fence, nullptr);

    // CPU: rotaciona/converte e grava na guest memory (out_paddr).
    u32 *dst = (u32 *)pptr(out_paddr);
    if (!dst) {
        vkUnmapMemory(device_, mem);
        vkFreeMemory(device_, mem, nullptr);
        vkDestroyBuffer(device_, buf, nullptr);
        vkFreeCommandBuffers(device_, cmd_pool, 1, &cb);
        return;
    }
    const u8 *srcp = (const u8 *)mapped;
    const bool rot = (flags & 1u) != 0;  // bit 0: aplica rotação de 90º
    for (u32 y = 0; y < out_h; ++y) {
        for (u32 x = 0; x < out_w; ++x) {
            u32 sx, sy;
            if (rot) {
                sx = res.desc.height - 1 - y;
                sy = x;
            } else {
                sx = x;
                sy = y;
            }
            if (sx >= res.desc.width) sx = res.desc.width - 1;
            if (sy >= res.desc.height) sy = res.desc.height - 1;
            const u8 *sp = srcp + (sy * res.desc.width + sx) * tb;
            u32 rgba = 0;
            if (tb == 4) {
                rgba = sp[0] | (sp[1] << 8) | (sp[2] << 16) | (sp[3] << 24);
            } else if (tb == 2) {
                u16 v = sp[0] | (sp[1] << 8);
                u32 r = (v >> 11) & 0x1f, g = (v >> 5) & 0x3f, b = v & 0x1f;
                r = (r << 3) | (r >> 2);
                g = (g << 2) | (g >> 4);
                b = (b << 3) | (b >> 2);
                rgba = r | (g << 8) | (b << 16) | (255u << 24);
            } else if (tb == 3) {
                rgba = sp[0] | (sp[1] << 8) | (sp[2] << 16) | (255u << 24);
            }
            dst[y * out_w + x] = rgba;
        }
    }

    vkUnmapMemory(device_, mem);
    vkFreeMemory(device_, mem, nullptr);
    vkDestroyBuffer(device_, buf, nullptr);
    vkFreeCommandBuffers(device_, cmd_pool, 1, &cb);
}

void RenderGraph::bake_dependencies() {
    // Para cada recurso, descubra quais passes leem e escrevem.
    for (auto &res : resources_) {
        res.readers.clear();
        res.writers.clear();
    }
    for (PassId p = 0; p < passes_.size(); ++p) {
        const auto &node = passes_[p];
        for (const auto &tex : node.sampled_textures) {
            if (tex < resources_.size()) {
                resources_[tex].readers.insert(p);
            }
        }
        for (const auto &tex : node.input_attachments) {
            if (tex < resources_.size()) {
                resources_[tex].readers.insert(p);
            }
        }
        if (node.color.texture < resources_.size()) {
            resources_[node.color.texture].writers.insert(p);
        }
        if (node.depth_stencil.has_value() &&
            node.depth_stencil->texture < resources_.size()) {
            resources_[node.depth_stencil->texture].writers.insert(p);
        }
    }
    // Primeiro/último uso.
    for (auto &res : resources_) {
        res.first_use_pass = kInvalidPass;
        res.last_use_pass = kInvalidPass;
    }
    for (PassId p = 0; p < passes_.size(); ++p) {
        for (auto rid : passes_[p].sampled_textures) {
            if (rid < resources_.size()) {
                auto &r = resources_[rid];
                if (r.first_use_pass == kInvalidPass || p < r.first_use_pass)
                    r.first_use_pass = p;
                if (r.last_use_pass == kInvalidPass || p > r.last_use_pass)
                    r.last_use_pass = p;
            }
        }
        for (auto rid : passes_[p].input_attachments) {
            if (rid < resources_.size()) {
                auto &r = resources_[rid];
                if (r.first_use_pass == kInvalidPass || p < r.first_use_pass)
                    r.first_use_pass = p;
                if (r.last_use_pass == kInvalidPass || p > r.last_use_pass)
                    r.last_use_pass = p;
            }
        }
        if (passes_[p].color.texture < resources_.size()) {
            auto &r = resources_[passes_[p].color.texture];
            if (r.first_use_pass == kInvalidPass || p < r.first_use_pass)
                r.first_use_pass = p;
            if (r.last_use_pass == kInvalidPass || p > r.last_use_pass)
                r.last_use_pass = p;
        }
        if (passes_[p].depth_stencil.has_value() &&
            passes_[p].depth_stencil->texture < resources_.size()) {
            auto &r = resources_[passes_[p].depth_stencil->texture];
            if (r.first_use_pass == kInvalidPass || p < r.first_use_pass)
                r.first_use_pass = p;
            if (r.last_use_pass == kInvalidPass || p > r.last_use_pass)
                r.last_use_pass = p;
        }
    }
}

void RenderGraph::bake() {
    bake_dependencies();
    build_physical_passes();
    build_render_pass_info();
}

void RenderGraph::build_physical_passes() {
    // Um passe lógico = um passe físico (ordem topológica respeitando
    // escrita->leitura).
    std::vector<unsigned> order;
    std::vector<unsigned> indegree(passes_.size(), 0);
    std::vector<std::vector<unsigned>> adj(passes_.size());

    for (unsigned p1 = 0; p1 < passes_.size(); ++p1) {
        for (unsigned p2 = 0; p2 < passes_.size(); ++p2) {
            if (p1 == p2) continue;
            bool dep = false;
            for (const auto &out_tex : passes_[p1].sampled_textures) {
                (void)out_tex;
            }
            // p2 depende de p1 se p1 escreve um recurso que p2 lê.
            for (const auto &inp : passes_[p2].sampled_textures) {
                for (unsigned w : resources_[inp].writers) {
                    if (w == p1) {
                        dep = true;
                        break;
                    }
                }
                if (dep) break;
            }
            for (const auto &inp : passes_[p2].input_attachments) {
                for (unsigned w : resources_[inp].writers) {
                    if (w == p1) {
                        dep = true;
                        break;
                    }
                }
                if (dep) break;
            }
            if (dep) {
                adj[p1].push_back(p2);
                indegree[p2]++;
            }
        }
    }

    std::vector<unsigned> queue;
    for (unsigned i = 0; i < passes_.size(); ++i) {
        if (indegree[i] == 0) queue.push_back(i);
    }
    size_t qi = 0;
    while (qi < queue.size()) {
        unsigned u = queue[qi++];
        order.push_back(u);
        for (unsigned v : adj[u]) {
            if (--indegree[v] == 0) queue.push_back(v);
        }
    }

    physical_passes_.clear();
    physical_passes_.reserve(order.size());
    for (unsigned p : order) {
        PhysicalPass pp;
        pp.pass_id = static_cast<PassId>(p);
        physical_passes_.push_back(std::move(pp));
    }
}

void RenderGraph::build_render_pass_info() {
    for (auto &pp : physical_passes_) {
        const auto &node = passes_[pp.pass_id];

        VkRenderPassCreateInfo ci{};
        ci.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;

        std::vector<VkAttachmentDescription> attachments;
        std::vector<VkAttachmentReference> color_refs;
        VkAttachmentReference ds_ref{};
        bool has_ds = false;
        std::unordered_map<ResourceId, uint32_t> attachment_index;

        auto add_attachment = [&](ResourceId res_id, bool is_ds,
                                  VkImageLayout layout,
                                  VkAttachmentLoadOp load_op,
                                  VkAttachmentStoreOp store_op) -> uint32_t {
            auto it = attachment_index.find(res_id);
            if (it != attachment_index.end()) return it->second;
            VkFormat fmt = VK_FORMAT_UNDEFINED;
            VkSampleCountFlagBits samples = VK_SAMPLE_COUNT_1_BIT;
            if (res_id < resources_.size()) {
                fmt = static_cast<VkFormat>(resources_[res_id].desc.format);
                samples = resources_[res_id].desc.samples;
            }
            VkAttachmentDescription att{};
            att.format = fmt;
            att.samples = samples;
            att.loadOp = load_op;
            att.storeOp = store_op;
            att.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
            att.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
            att.initialLayout = layout;
            att.finalLayout = layout;
            uint32_t idx = static_cast<uint32_t>(attachments.size());
            attachments.push_back(att);
            attachment_index[res_id] = idx;
            return idx;
        };

        // Color attachment.
        if (node.color.texture != kInvalidResource) {
            uint32_t idx = add_attachment(
                node.color.texture, false, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                node.color.load_op == RgLoadOp::Clear
                    ? VK_ATTACHMENT_LOAD_OP_CLEAR
                    : VK_ATTACHMENT_LOAD_OP_LOAD,
                node.color.store_op == RgStoreOp::Store
                    ? VK_ATTACHMENT_STORE_OP_STORE
                    : VK_ATTACHMENT_STORE_OP_DONT_CARE);
            VkAttachmentReference ref{};
            ref.attachment = idx;
            ref.layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
            color_refs.push_back(ref);
        }

        // Depth/stencil.
        if (node.depth_stencil.has_value() &&
            node.depth_stencil->texture != kInvalidResource) {
            uint32_t idx = add_attachment(
                node.depth_stencil->texture, true,
                VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
                node.depth_stencil->depth_load_op == RgLoadOp::Clear
                    ? VK_ATTACHMENT_LOAD_OP_CLEAR
                    : VK_ATTACHMENT_LOAD_OP_LOAD,
                node.depth_stencil->depth_store_op == RgStoreOp::Store
                    ? VK_ATTACHMENT_STORE_OP_STORE
                    : VK_ATTACHMENT_STORE_OP_DONT_CARE);
            ds_ref.attachment = idx;
            ds_ref.layout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
            has_ds = true;
        }

        ci.attachmentCount = static_cast<uint32_t>(attachments.size());
        ci.pAttachments = attachments.data();

        if (!color_refs.empty()) {
            VkSubpassDescription subpass{};
            subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
            subpass.colorAttachmentCount =
                static_cast<uint32_t>(color_refs.size());
            subpass.pColorAttachments = color_refs.data();
            if (has_ds) subpass.pDepthStencilAttachment = &ds_ref;
            ci.subpassCount = 1;
            ci.pSubpasses = &subpass;
        }

        VkRenderPass rp = VK_NULL_HANDLE;
        if (pp.render_pass != VK_NULL_HANDLE) {
            vkDestroyRenderPass(device_, pp.render_pass, nullptr);
            pp.render_pass = VK_NULL_HANDLE;
        }
        VkResult res = vkCreateRenderPass(device_, &ci, nullptr, &rp);
        if (res != VK_SUCCESS) {
            rp = VK_NULL_HANDLE;
        }
        pp.render_pass = rp;
        pp.color_attachments.clear();
        for (auto &ref : color_refs) {
            if (ref.attachment < attachments.size()) {
                // Descobre o resource_id pelo índice de attachment.
                // (simplificado: usa o primeiro color texture do passe)
                if (node.color.texture != kInvalidResource &&
                    node.color.texture < resources_.size()) {
                    pp.color_attachments.push_back(
                        resources_[node.color.texture].view);
                }
            }
        }
        pp.depth_stencil_attachment = VK_NULL_HANDLE;
        pp.clear_values.clear();
        for (const auto &draw : node.draws) {
            (void)draw;
        }
        attachments.clear();
        color_refs.clear();
    }
}

void RenderGraph::record_physical_pass(VkCommandBuffer cmd,
                                       const PhysicalPass &pp) {
    const auto &node = passes_[pp.pass_id];

    // Monta VkRenderingAttachmentInfo para color e depth/stencil.
    VkRenderingAttachmentInfo ca{};
    ca.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
    ca.imageView = VK_NULL_HANDLE;
    ca.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    ca.loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    ca.storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;

    if (node.color.texture != kInvalidResource &&
        node.color.texture < resources_.size()) {
        ca.imageView = resources_[node.color.texture].view;
        ca.loadOp = (node.color.load_op == RgLoadOp::Clear)
            ? VK_ATTACHMENT_LOAD_OP_CLEAR : VK_ATTACHMENT_LOAD_OP_LOAD;
        ca.storeOp = (node.color.store_op == RgStoreOp::Store)
            ? VK_ATTACHMENT_STORE_OP_STORE : VK_ATTACHMENT_STORE_OP_DONT_CARE;
        ca.clearValue.color.uint32[0] = node.color.clear_color;
        ca.clearValue.color.uint32[1] = node.color.clear_color;
        ca.clearValue.color.uint32[2] = node.color.clear_color;
        ca.clearValue.color.uint32[3] = node.color.clear_color;
    }

    VkRenderingAttachmentInfo da{};
    da.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
    da.imageView = VK_NULL_HANDLE;
    da.imageLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
    da.loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    da.storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;

    if (node.depth_stencil.has_value() &&
        node.depth_stencil->texture != kInvalidResource &&
        node.depth_stencil->texture < resources_.size()) {
        da.imageView = resources_[node.depth_stencil->texture].view;
        da.loadOp = (node.depth_stencil->depth_load_op == RgLoadOp::Clear)
            ? VK_ATTACHMENT_LOAD_OP_CLEAR : VK_ATTACHMENT_LOAD_OP_LOAD;
        da.storeOp = (node.depth_stencil->depth_store_op == RgStoreOp::Store)
            ? VK_ATTACHMENT_STORE_OP_STORE : VK_ATTACHMENT_STORE_OP_DONT_CARE;
        da.clearValue.depthStencil.depth = node.depth_stencil->clear_depth;
        da.clearValue.depthStencil.stencil = node.depth_stencil->clear_stencil;
    }

    VkRenderingInfo ri{};
    ri.sType = VK_STRUCTURE_TYPE_RENDERING_INFO;
    ri.renderArea.extent.width = node.width;
    ri.renderArea.extent.height = node.height;
    ri.layerCount = 1;
    ri.colorAttachmentCount = (ca.imageView != VK_NULL_HANDLE) ? 1 : 0;
    ri.pColorAttachments = (ca.imageView != VK_NULL_HANDLE) ? &ca : nullptr;
    ri.pDepthAttachment = (da.imageView != VK_NULL_HANDLE) ? &da : nullptr;
    ri.pStencilAttachment = (da.imageView != VK_NULL_HANDLE) ? &da : nullptr;

    vkCmdBeginRendering(cmd, &ri);

    // Para cada draw segment, grava comandos de desenho.
    // TODO: bind pipeline, dynamic state, push descriptors, etc.
    // Por enquanto, só faz vkCmdDraw (sem pipeline vinculado - placeholder).
    for (const auto &draw : node.draws) {
        if (draw.index_count > 0 && draw.ds != nullptr) {
            vkCmdDraw(cmd, draw.index_count, 1, draw.first_index, 0);
        }
    }

    vkCmdEndRendering(cmd);
}

}  // namespace gpu
