// Render graph leve para o backend Vulkan do 3dsrecomp (Fase 1).
//
// Implementação: declaração de recursos e passes, bake() resolve
// dependências físicas, setup_frame() vincula swapchain, record() grava
// comandos em um command buffer.
//
// Arquivo complementar: runtime/gpu/vk_render_graph.h

#include "gpu/vk_render_graph.h"
#include "gpu/vk_render_graph_backend.h"

#include <algorithm>
#include <cstring>
#include <iostream>
#include <set>
#include <unordered_map>
#include <vector>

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
        if (res.memory != VK_NULL_HANDLE) {
            vkFreeMemory(device_, res.memory, nullptr);
        }
        if (res.buf_memory != VK_NULL_HANDLE) {
            vkFreeMemory(device_, res.buf_memory, nullptr);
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
    LOG("gpu render graph: execute: %zu passes\n", physical_passes_.size());
    for (auto &pp : physical_passes_) {
        record_physical_pass(cmd, pp);
    }
}

void RenderGraph::finish_frame() {
    ++frame_index_;
}

VkImageView RenderGraph::image_view(ResourceId id) const {
    if (id >= resources_.size()) return VK_NULL_HANDLE;
    return resources_[id].view;
}

VkBuffer RenderGraph::buffer(ResourceId id) const {
    if (id >= resources_.size()) return VK_NULL_HANDLE;
    return resources_[id].buffer;
}

void RenderGraph::set_gpu_newer(ResourceId id, bool v) {
    if (id < resources_.size())
        resources_[id].gpu_newer = v;
}

namespace {
bool is_depth(VkFormat f) {
    return f == VK_FORMAT_D32_SFLOAT_S8_UINT || f == VK_FORMAT_D24_UNORM_S8_UINT;
}
VkFormat rg_to_vk_format(RgFormat f) {
    switch (f) {
        case RgFormat::R8G8B8A8_UNORM:     return VK_FORMAT_R8G8B8A8_UNORM;
        case RgFormat::D32_SFLOAT_S8_UINT: return VK_FORMAT_D32_SFLOAT_S8_UINT;
        case RgFormat::D24_UNORM_S8_UINT:  return VK_FORMAT_D24_UNORM_S8_UINT;
        case RgFormat::D16_UNORM:          return VK_FORMAT_D16_UNORM;
        default:                           return VK_FORMAT_R8G8B8A8_UNORM;
    }
}
VkAttachmentLoadOp rg_to_vk_load_op(RgLoadOp op) {
    switch (op) {
        case RgLoadOp::Clear:    return VK_ATTACHMENT_LOAD_OP_CLEAR;
        case RgLoadOp::Load:     return VK_ATTACHMENT_LOAD_OP_LOAD;
        case RgLoadOp::DontCare:
        default:                 return VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    }
}
u32 memory_type_index(VkPhysicalDevice phys, u32 type_bits, VkMemoryPropertyFlags props) {
    VkPhysicalDeviceMemoryProperties mp{};
    vkGetPhysicalDeviceMemoryProperties(phys, &mp);
    for (u32 i = 0; i < mp.memoryTypeCount; ++i)
        if ((type_bits & (1u << i)) && (mp.memoryTypes[i].propertyFlags & props) == props)
            return i;
    return ~0u;
}
}  // namespace

bool RenderGraph::ensure_image(ResourceId id) {
    if (id >= resources_.size()) return false;
    auto &res = resources_[id];
    if (res.image != VK_NULL_HANDLE) return true;
    if (res.desc.width == 0 || res.desc.height == 0) return false;

    VkFormat fmt = rg_to_vk_format(res.desc.format);
    const bool depth_fmt = is_depth(fmt) || fmt == VK_FORMAT_D16_UNORM;

    VkImageUsageFlags usage = 0;
    if (res.desc.is_transient) {
        // Transient attachments stay in GMEM/tile memory on TBDR GPUs and must not
        // include SAMPLED, STORAGE, or TRANSFER_* usage flags.
        usage = depth_fmt
            ? VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT
            : (VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_INPUT_ATTACHMENT_BIT);
        usage |= VK_IMAGE_USAGE_TRANSIENT_ATTACHMENT_BIT;
    } else {
        usage = depth_fmt
            ? (VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
               VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT)
            : (VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
               VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
               VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_INPUT_ATTACHMENT_BIT);
    }

    VkImageCreateInfo ci{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    ci.imageType = VK_IMAGE_TYPE_2D;
    ci.format = fmt;
    ci.extent = {res.desc.width, res.desc.height, 1};
    ci.mipLevels = 1;
    ci.arrayLayers = 1;
    ci.samples = res.desc.samples;
    ci.tiling = VK_IMAGE_TILING_OPTIMAL;
    ci.usage = usage;
    ci.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;

    if (vkCreateImage(device_, &ci, nullptr, &res.image) != VK_SUCCESS) return false;

    VkMemoryRequirements mr{};
    vkGetImageMemoryRequirements(device_, res.image, &mr);
    u32 mt = ~0u;
    if (res.desc.is_transient) {
        mt = memory_type_index(phys_, mr.memoryTypeBits,
                               VK_MEMORY_PROPERTY_LAZILY_ALLOCATED_BIT);
    }
    if (mt == ~0u) {
        mt = memory_type_index(phys_, mr.memoryTypeBits,
                               VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    }
    if (mt == ~0u) return false;
    VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    ai.allocationSize = mr.size;
    ai.memoryTypeIndex = mt;
    if (vkAllocateMemory(device_, &ai, nullptr, &res.memory) != VK_SUCCESS) return false;
    vkBindImageMemory(device_, res.image, res.memory, 0);

    VkImageAspectFlags aspect = (fmt == VK_FORMAT_D32_SFLOAT_S8_UINT || fmt == VK_FORMAT_D24_UNORM_S8_UINT)
        ? (VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT) : VK_IMAGE_ASPECT_COLOR_BIT;
    VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    vi.image = res.image;
    vi.viewType = VK_IMAGE_VIEW_TYPE_2D;
    vi.format = fmt;
    vi.subresourceRange = {aspect, 0, 1, 0, 1};
    if (vkCreateImageView(device_, &vi, nullptr, &res.view) != VK_SUCCESS) return false;

    return true;
}

void RenderGraph::reset_frame() {
    for (auto &pp : physical_passes_) {
        if (pp.render_pass != VK_NULL_HANDLE) {
            vkDestroyRenderPass(device_, pp.render_pass, nullptr);
            pp.render_pass = VK_NULL_HANDLE;
        }
    }
    physical_passes_.clear();
    passes_.clear();
    for (auto &res : resources_)
        res.frame_version = 0;
}

void RenderGraph::bake() {
    LOG("gpu render graph: bake deps\n");
    bake_dependencies();
    LOG("gpu render graph: bake passes\n");
    build_physical_passes();
    LOG("gpu render graph: bake rp\n");
    build_render_pass_info();
    LOG("gpu render graph: bake done\n");
}

void RenderGraph::bake_dependencies() {
    for (auto &res : resources_) {
        res.readers.clear();
        res.writers.clear();
    }
    for (PassId p = 0; p < passes_.size(); ++p) {
        const auto &node = passes_[p];
        for (const auto &tex : node.sampled_textures) {
            if (tex < resources_.size())
                resources_[tex].readers.insert(p);
        }
        for (const auto &tex : node.input_attachments) {
            if (tex < resources_.size())
                resources_[tex].readers.insert(p);
        }
        if (node.color.texture < resources_.size())
            resources_[node.color.texture].writers.insert(p);
        if (node.depth_stencil.has_value() &&
            node.depth_stencil->texture < resources_.size())
            resources_[node.depth_stencil->texture].writers.insert(p);
    }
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

void RenderGraph::build_physical_passes() {
    std::vector<unsigned> order;
    std::vector<unsigned> indegree(passes_.size(), 0);
    std::vector<std::vector<unsigned>> adj(passes_.size());

    for (unsigned p1 = 0; p1 < passes_.size(); ++p1) {
        for (unsigned p2 = 0; p2 < passes_.size(); ++p2) {
            if (p1 == p2) continue;
            bool dep = false;
            for (const auto &inp : passes_[p2].sampled_textures) {
                for (unsigned w : resources_[inp].writers) {
                    if (w == p1) { dep = true; break; }
                }
                if (dep) break;
            }
            for (const auto &inp : passes_[p2].input_attachments) {
                for (unsigned w : resources_[inp].writers) {
                    if (w == p1) { dep = true; break; }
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
    for (unsigned i = 0; i < passes_.size(); ++i)
        if (indegree[i] == 0) queue.push_back(i);
    size_t qi = 0;
    while (qi < queue.size()) {
        unsigned u = queue[qi++];
        order.push_back(u);
        for (unsigned v : adj[u])
            if (--indegree[v] == 0) queue.push_back(v);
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
                fmt = rg_to_vk_format(resources_[res_id].desc.format);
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
                node.color.texture, false,
                VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                rg_to_vk_load_op(node.color.load_op),
                node.color.store_op == RgStoreOp::Store
                    ? VK_ATTACHMENT_STORE_OP_STORE : VK_ATTACHMENT_STORE_OP_DONT_CARE);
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
                rg_to_vk_load_op(node.depth_stencil->depth_load_op),
                node.depth_stencil->depth_store_op == RgStoreOp::Store
                    ? VK_ATTACHMENT_STORE_OP_STORE : VK_ATTACHMENT_STORE_OP_DONT_CARE);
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
        } else {
            ci.subpassCount = 0;
            ci.pSubpasses = nullptr;
        }

        VkRenderPass rp = VK_NULL_HANDLE;
        VkResult res = vkCreateRenderPass(device_, &ci, nullptr, &rp);
        LOG("gpu render graph: createRenderPass = %d\n", (int)res);
        if (res != VK_SUCCESS) rp = VK_NULL_HANDLE;
        pp.render_pass = rp;
        pp.color_attachments.clear();
        for (auto &ref : color_refs) {
            if (ref.attachment < attachments.size() &&
                node.color.texture < resources_.size()) {
                pp.color_attachments.push_back(
                    resources_[node.color.texture].view);
            }
        }
        pp.depth_stencil_attachment = VK_NULL_HANDLE;
        pp.clear_values.clear();
        attachments.clear();
        color_refs.clear();
    }
}

void RenderGraph::record_physical_pass(VkCommandBuffer cmd,
                                       const PhysicalPass &pp) {
    const auto &node = passes_[pp.pass_id];
    if (!cmd) {
        LOG("gpu render graph: execute: cmd null\n");
        return;
    }
    LOG("gpu render graph: execute pass %u\n", pp.pass_id);

    // Monta VkRenderingAttachmentInfo para color e depth/stencil.
    VkRenderingAttachmentInfo ca{};
    ca.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
    ca.imageView = VK_NULL_HANDLE;
    ca.imageLayout = VK_IMAGE_LAYOUT_GENERAL;
    ca.loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    ca.storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;

    if (node.color.texture != kInvalidResource &&
        node.color.texture < resources_.size()) {
        ca.imageView = resources_[node.color.texture].view;
        ca.loadOp = rg_to_vk_load_op(node.color.load_op);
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
    da.imageLayout = VK_IMAGE_LAYOUT_GENERAL;
    da.loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    da.storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;

    if (node.depth_stencil.has_value() &&
        node.depth_stencil->texture != kInvalidResource &&
        node.depth_stencil->texture < resources_.size()) {
        da.imageView = resources_[node.depth_stencil->texture].view;
        da.loadOp = rg_to_vk_load_op(node.depth_stencil->depth_load_op);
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

    // Barreira: coloca os anexos em GENERAL antes do passe.
    VkImageMemoryBarrier2 barriers[2] = {};
    u32 nbar = 0;
    if (ca.imageView != VK_NULL_HANDLE) {
        auto &res = resources_[node.color.texture];
        barriers[nbar].sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
        barriers[nbar].srcStageMask = VK_PIPELINE_STAGE_2_NONE;
        barriers[nbar].dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
        barriers[nbar].dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT;
        barriers[nbar].oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        barriers[nbar].newLayout = VK_IMAGE_LAYOUT_GENERAL;
        barriers[nbar].srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barriers[nbar].dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barriers[nbar].image = res.image;
        barriers[nbar].subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        nbar++;
    }
    if (da.imageView != VK_NULL_HANDLE) {
        auto &res = resources_[node.depth_stencil->texture];
        barriers[nbar].sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
        barriers[nbar].srcStageMask = VK_PIPELINE_STAGE_2_NONE;
        barriers[nbar].dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
        barriers[nbar].dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT;
        barriers[nbar].oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        barriers[nbar].newLayout = VK_IMAGE_LAYOUT_GENERAL;
        barriers[nbar].srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barriers[nbar].dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barriers[nbar].image = res.image;
        barriers[nbar].subresourceRange = {VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT, 0, 1, 0, 1};
        nbar++;
    }
    if (nbar > 0) {
        VkDependencyInfo di{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
        di.imageMemoryBarrierCount = nbar;
        di.pImageMemoryBarriers = barriers;
        vkCmdPipelineBarrier2(cmd, &di);
    }

    vkCmdBeginRendering(cmd, &ri);
    LOG("gpu render graph: execute beginRendering done\n");

    // Fase 1 simples: limpa o render target com cor vermelha.
    // Isso garante que algo apareça na tela enquanto o pipeline PICA200
    // não está totalmente integrado.
    if (ca.imageView != VK_NULL_HANDLE &&
        node.color.texture < resources_.size()) {
        auto &res = resources_[node.color.texture];
        VkClearColorValue clear_col = {{1.0f, 0.2f, 0.2f, 1.0f}};  // vermelho claro
        VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        LOG("gpu render graph: clearing image %u with red\n", node.color.texture);
        vkCmdClearColorImage(cmd, res.image, VK_IMAGE_LAYOUT_GENERAL,
                             &clear_col, 1, &range);
    }

    vkCmdEndRendering(cmd);
    LOG("gpu render graph: execute pass %u done\n", pp.pass_id);
}

}  // namespace gpu
