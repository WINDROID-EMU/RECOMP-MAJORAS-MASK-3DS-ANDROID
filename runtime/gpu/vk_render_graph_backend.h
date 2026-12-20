#pragma once
// Adaptador do render graph do Granite para a interface HwBackend do 3dsrecomp.
//
// Fase 1: em vez de gravar comandos Vulkan imperativos (vulkan.cpp), este
// backend constrói um render graph por frame. A Granite resolve barreiras,
// load/store ops, transições de layout e ciclo de vida de recursos transient.
//
// Arquivo complementar: runtime/gpu/vk_render_graph_backend.cpp

#pragma once
#include "gpu/pica.h"   // HwBackend, RTConfig, MBatch, DrawState, ShaderProgram, etc.
#include <vulkan/vulkan.h>
#include <cstdint>

namespace gpu {

// Contexto interno do adaptador do render graph.
// (definido em vk_render_graph_backend.cpp)
struct RGContext;

// Acesso ao device/fila/command-pool do backend Vulkan (vulkan.cpp), para que o
// render graph reuse o device (e a fila) já inicializado pelo 3dsrecomp em vez
// de criar um device próprio.
bool rg_dev_init();           // garante que o device Vulkan esteja inicializado
VkDevice rg_dev();
VkQueue rg_queue();
VkCommandPool rg_cmd_pool();
VkPhysicalDevice rg_phys();      // físico (para tipos de memória)
VkCommandBuffer rg_rec();     // inicia (ou reusa) o command buffer atual de vulkan.cpp
u64 rg_submit();              // encerra e submete o command buffer na fila (timeline semáforo)

// Inicializa o backend de render graph e registra-o como o HwBackend ativo.
// Retorna true se o device Vulkan estiver disponível.
bool rg_backend_init();

// Retorna o ponteiro da HwBackend preenchido com as funções do render graph.
// (hw.cpp / gpu_iface.h podem usar isso para trocar o backend ativo.)
const HwBackend *rg_backend();

// Retorna o contexto interno (útil para expôr funções específicas se necessário).
RGContext *rg_context();

}  // namespace gpu
