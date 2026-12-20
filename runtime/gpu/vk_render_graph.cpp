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

// ---------------------------------------------------------------- RenderGraph
RenderGraph::RenderGraph() = default;

RenderGraph::~RenderGraph() {
    // Limpeza básica (device não é dono, não destrói VkDevice).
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

void RenderGraph::add_resource(const std::string &name, const ResourceDesc &desc) {
    if (resource_index_.count(name)) return;  // já existe
    PhysicalResource res;
    res.desc = desc;
    res.external = desc.external;
    unsigned idx = static_cast<unsigned>(resources_.size());
    resources_.push_back(std::move(res));
    resource_index_[name] = idx;
}

RenderPassNode &RenderGraph::add_pass(const std::string &name, VkQueueFlagBits queue) {
    if (pass_index_.count(name)) {
        // Passe existente: retorna referência (não duplica).
        return passes_[pass_index_[name]];
    }
    RenderPassNode node;
    node.name = name;
    node.queue = queue;
    unsigned idx = static_cast<unsigned>(passes_.size());
    passes_.push_back(std::move(node));
    pass_index_[name] = idx;
    return passes_[idx];
}

void RenderGraph::set_backbuffer(const std::string &resource_name) {
    backbuffer_resource_ = resource_name;
}

void RenderGraph::bake() {
    build_dependencies();
    build_physical_passes();
    build_render_pass_info();
}

void RenderGraph::setup_frame(VkImageView swapchain_image_view,
                              VkImageView swapchain_depth_view) {
    // Vincula o swapchain ao recurso de backbuffer (aliasing).
    if (!backbuffer_resource_.empty()) {
        auto it = resource_index_.find(backbuffer_resource_);
        if (it != resource_index_.end()) {
            auto &res = resources_[it->second];
            if (res.view != VK_NULL_HANDLE) {
                vkDestroyImageView(device_, res.view, nullptr);
                res.view = VK_NULL_HANDLE;
            }
            res.view = swapchain_image_view;
        }
    }
    (void)swapchain_depth_view;
}

void RenderGraph::record(VkCommandBuffer cmd) {
    for (auto &pp : physical_passes_) {
        // TODO: implementar begin_render_pass + gravação de cada nó +
        // end_render_pass, com barriers entre passes físicos.
        (void)pp;
        (void)cmd;
    }
}

VkImageView RenderGraph::image_view(const std::string &name) const {
    auto it = resource_index_.find(name);
    if (it == resource_index_.end()) return VK_NULL_HANDLE;
    return resources_[it->second].view;
}

VkBuffer RenderGraph::buffer(const std::string &name) const {
    auto it = resource_index_.find(name);
    if (it == resource_index_.end()) return VK_NULL_HANDLE;
    return resources_[it->second].buffer;
}

void RenderGraph::reset() {
    for (auto &res : resources_) {
        res.frame_version = 0;
    }
}

// ---------------------------------------------------------------- dependências
void RenderGraph::build_dependencies() {
    // Para cada recurso, descubra quais passes leem e quais escrevem.
    // Isso é usado depois para ordenar passes e inserir barriers.
    for (auto &res : resources_) {
        res.get_read_passes().clear();
        res.get_write_passes().clear();
    }
    for (unsigned p = 0; p < passes_.size(); ++p) {
        const auto &node = passes_[p];
        for (const auto &inp : node.inputs) {
            auto it = resource_index_.find(inp.resource_name);
            if (it != resource_index_.end()) {
                resources_[it->second].get_read_passes().insert(p);
            }
        }
        for (const auto &out : node.outputs) {
            auto it = resource_index_.find(out.resource_name);
            if (it != resource_index_.end()) {
                resources_[it->second].get_write_passes().insert(p);
            }
        }
    }
}

// ---------------------------------------------------------------- passes físicos
void RenderGraph::build_physical_passes() {
    // Agrupa nós lógicos em passes físicos. Passe simples: um nó lógico =
    // um passe físico (sem subpasses ainda). Ordem topológica respeitando
    // dependências de escrita->leitura.
    std::vector<unsigned> order;
    std::vector<unsigned> indegree(passes_.size(), 0);
    std::vector<std::vector<unsigned>> adj(passes_.size());

    // p2 depende de p1 se p1 escreve um recurso que p2 lê.
    for (unsigned p1 = 0; p1 < passes_.size(); ++p1) {
        for (unsigned p2 = 0; p2 < passes_.size(); ++p2) {
            if (p1 == p2) continue;
            bool dep = false;
            for (const auto &out : passes_[p1].outputs) {
                for (const auto &inp : passes_[p2].inputs) {
                    if (out.resource_name == inp.resource_name) {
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

    // Kahn's algorithm para ordenação topológica.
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

    // Cria um passe físico por nó lógico (na ordem topológica).
    physical_passes_.clear();
    physical_passes_.reserve(order.size());
    for (unsigned p : order) {
        PhysicalPass pp;
        pp.passes.push_back(p);
        physical_passes_.push_back(std::move(pp));
    }
}

// ---------------------------------------------------------------- render pass info
void RenderGraph::build_render_pass_info() {
    // Para cada passe físico, monta VkRenderPassCreateInfo com attachments,
    // load/store ops e clear values.
    for (auto &pp : physical_passes_) {
        VkRenderPassCreateInfo ci{};
        ci.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;

        // Coleta attachments únicos neste passe físico.
        std::vector<VkAttachmentDescription> attachments;
        std::vector<VkAttachmentReference> color_refs;
        VkAttachmentReference ds_ref{};
        bool has_ds = false;

        // Mapa de nome do recurso -> índice de attachment.
        std::unordered_map<std::string, uint32_t> attachment_index;

        auto add_attachment = [&](const std::string &name, bool is_ds,
                                  VkImageLayout layout,
                                  VkAttachmentLoadOp load_op,
                                  VkAttachmentStoreOp store_op) -> uint32_t {
            auto it = attachment_index.find(name);
            if (it != attachment_index.end()) return it->second;
            // Busca o desc do recurso.
            VkFormat fmt = VK_FORMAT_UNDEFINED;
            VkSampleCountFlagBits samples = VK_SAMPLE_COUNT_1_BIT;
            auto rit = resource_index_.find(name);
            if (rit != resource_index_.end()) {
                fmt = resources_[rit->second].desc.format;
                samples = resources_[rit->second].desc.samples;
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
            attachment_index[name] = idx;
            return idx;
        };

        // Outputs de cor.
        for (unsigned p : pp.passes) {
            const auto &node = passes_[p];
            for (const auto &out : node.outputs) {
                if (out.resource_name.empty()) continue;
                uint32_t idx = add_attachment(out.resource_name, false,
                                              out.access.layout,
                                              out.clear ? VK_ATTACHMENT_LOAD_OP_CLEAR
                                                        : VK_ATTACHMENT_LOAD_OP_LOAD,
                                              out.store ? VK_ATTACHMENT_STORE_OP_STORE
                                                        : VK_ATTACHMENT_STORE_OP_DONT_CARE);
                VkAttachmentReference ref{};
                ref.attachment = idx;
                ref.layout = out.access.layout;
                color_refs.push_back(ref);
            }
        }

        // Outputs de profundidade/stêncil (primeiro encontrado).
        for (unsigned p : pp.passes) {
            const auto &node = passes_[p];
            // Outputs de cor já foram tratados; aqui procuramos por depth
            // implícito. Como o modelo atual não tem campo is_depth, usamos
            // um marcador simples: se o nome contém "depth" ou "ds".
            for (const auto &out : node.outputs) {
                if (!has_ds && !out.resource_name.empty() &&
                    (out.resource_name.find("depth") != std::string::npos ||
                     out.resource_name.find("ds") != std::string::npos)) {
                    uint32_t idx = add_attachment(out.resource_name, true,
                                                  out.access.layout,
                                                  out.clear ? VK_ATTACHMENT_LOAD_OP_CLEAR
                                                            : VK_ATTACHMENT_LOAD_OP_LOAD,
                                                  out.store ? VK_ATTACHMENT_STORE_OP_STORE
                                                            : VK_ATTACHMENT_STORE_OP_DONT_CARE);
                    ds_ref.attachment = idx;
                    ds_ref.layout = out.access.layout;
                    has_ds = true;
                    break;
                }
            }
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
        VkResult res = vkCreateRenderPass(device_, &ci, nullptr, &rp);
        if (res != VK_SUCCESS) {
            // Se falhar (ex: sem attachments), continua sem render pass.
            rp = VK_NULL_HANDLE;
        }
        pp.render_pass = rp;
        pp.color_attachments.clear();
        for (auto &ref : color_refs) {
            pp.color_attachments.push_back(
                resources_[resource_index_.at(
                    passes_[pp.passes[0]].outputs[ref.attachment].resource_name)]
                    .view);
        }
        pp.depth_stencil_attachment = VK_NULL_HANDLE;
        pp.clear_values.clear();
        for (unsigned p : pp.passes) {
            for (const auto &out : passes_[p].outputs) {
                if (out.clear) {
                    pp.clear_values.push_back(out.clear_value);
                }
            }
        }
        attachments.clear();
        color_refs.clear();
    }
}

}  // namespace gpu
