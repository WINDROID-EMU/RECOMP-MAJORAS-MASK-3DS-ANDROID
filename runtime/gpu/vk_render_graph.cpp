// Render graph leve para o backend Vulkan do 3dsrecomp (Fase 1).
//
// Implementação inicial: declaração de recursos e passes, bake() resolve
// dependências físicas, setup_frame() vincula swapchain, record() grava
// comandos em um command buffer.
//
// Arquivo complementar: runtime/gpu/vk_render_graph.h

#include "gpu/vk_render_graph.h"

#include <cstring>
#include <iostream>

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
            // Se já havia uma view, destrói (aliasing: assumimos swapchain
            // gerencia o cycle de vida).
            if (res.view != VK_NULL_HANDLE) {
                vkDestroyImageView(device_, res.view, nullptr);
                res.view = VK_NULL_HANDLE;
            }
            res.view = swapchain_image_view;  // não cria nova view, apenas aponta
        }
    }
    // Transient resources são (re)alocados aqui se necessário.
    // (Implementação simplificada: assumimos que já foram criados em bake.)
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
    // Limpa estado por frame, mantém declarações de recursos/passes.
    for (auto &res : resources_) {
        res.frame_version = 0;
    }
}

void RenderGraph::build_dependencies() {
    // TODO: construir DAG de dependências entre passes baseado em
    //       quais recursos são lidos/escritos por quem.
}

void RenderGraph::build_physical_passes() {
    // TODO: agrupar nós lógicos em passes físicos (subpasses ou passes
    //       separados) baseado em compatibilidade de attachments.
}

void RenderGraph::build_render_pass_info() {
    // TODO: criar VkRenderPass para cada passe físico com attachments,
    //       load/store ops, clear values.
}

}  // namespace gpu
