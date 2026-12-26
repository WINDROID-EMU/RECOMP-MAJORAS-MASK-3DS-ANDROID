# Android Vulkan Low-Level Optimization

## Especificação para agentes: otimização, regressão e progressão de desempenho

**Alvo:** jogos de Nintendo 3DS recompilados para Android\
**Arquitetura:** ARM64 (`arm64-v8a`)\
**API gráfica mínima:** Vulkan 1.1\
**GPUs prioritárias:** Qualcomm Adreno e ARM Mali\
**Objetivo:** maximizar o desempenho sustentável em aparelhos Android de
entrada, preservando estabilidade, compatibilidade e fidelidade gráfica.

------------------------------------------------------------------------

## 1. Objetivo principal

Desenvolver e otimizar o sistema de renderização e os caminhos de
execução gráfica de jogos recompilados de Nintendo 3DS para Android
ARM64.

Prioridades:

-   Compatibilidade com Vulkan 1.1.
-   Suporte a drivers e GPUs Android distintos.
-   Redução da sobrecarga da CPU.
-   Melhor aproveitamento da GPU.
-   Redução do consumo de RAM e memória gráfica.
-   Redução de stuttering e picos de frame time.
-   Estabilidade de FPS durante sessões prolongadas.
-   Preservação da precisão visual e do comportamento original do jogo.

A otimização nunca deve comprometer a estabilidade, a compatibilidade ou
a integridade da renderização.

## 2. Regras fundamentais do agente

1.  Não modificar código funcional sem compreender suas dependências e
    invariantes.
2.  Não remover verificações de segurança ou validações para obter FPS
    artificial.
3.  Não exigir recursos exclusivos de Vulkan 1.2 ou 1.3.
4.  Não presumir que todas as GPUs Android oferecem os mesmos recursos
    ou desempenho.
5.  Verificar a disponibilidade de extensões e funcionalidades antes de
    utilizá-las.
6.  Não substituir uma implementação funcional sem testes comparativos.
7.  Não aceitar uma melhoria sem medições reproduzíveis.
8.  Não sacrificar fidelidade gráfica sem requisito explícito e
    documentado.
9.  Evitar alocações excessivas, cópias redundantes e sincronizações
    desnecessárias.
10. Não bloquear a thread principal aguardando a GPU em caminhos normais
    de execução.
11. Não recompilar shaders ou pipelines sem necessidade.
12. Manter caminhos alternativos para recursos opcionais.
13. Documentar cada alteração, seu motivo, riscos e resultados diretamente no código (comentários claros) e no registro de trabalho.
14. Manter uma versão estável que possa ser restaurada.
15. Priorizar desempenho sustentável, não apenas resultados de benchmark
    curtos.
16. **ORDEM OBRIGATÓRIA — NUNCA DESATIVAR VULKAN NO ANDROID:** `RECOMP_VULKAN=ON` (com `volk`, `libadrenotools`/Turnip e cache de shaders) é **obrigatório** em qualquer build Android (`android/app/build.gradle.kts` e `android/build_apk.sh`). É proibido desativar `RECOMP_VULKAN` ou compilar o APK sem Vulkan/Turnip ativo.
17. **ORDEM OBRIGATÓRIA — DOCUMENTAÇÃO NO CÓDIGO:** toda alteração feita no código deve ser documentada com comentários objetivos explicando o motivo e o comportamento esperado.

## 3. Otimização da CPU e ARM64

### 3.1 Código e instruções

-   Aproveitar NEON quando houver benefício medido.
-   Otimizar operações matemáticas frequentes e caminhos críticos.
-   Evitar conversões de tipos e cópias de memória desnecessárias.
-   Melhorar alinhamento e localidade dos dados.
-   Avaliar vetorização automática antes de implementar intrínsecos
    manualmente.
-   Reduzir branches imprevisíveis somente quando isso melhorar o
    desempenho medido.
-   Escolher estruturas de dados adequadas ao cache da CPU.
-   Preservar precisão numérica e comportamento do jogo.

### 3.2 Threads

-   Separar tarefas de CPU e GPU de forma explícita.
-   Evitar contenção, locks globais e esperas ocupadas.
-   Reutilizar pools de threads quando apropriado.
-   Evitar criar e destruir threads continuamente.
-   Não aumentar a quantidade de threads sem medir o custo de
    escalonamento.
-   Manter a thread principal livre de operações pesadas que possam ser
    executadas com segurança em segundo plano.
-   Garantir sincronização correta de dados compartilhados.

### 3.3 Recompilação e código gerado

-   Otimizar caminhos frequentemente executados.
-   Evitar recompilação redundante.
-   Utilizar cache de código compilado com invalidação correta.
-   Preservar a semântica do código original.
-   Validar resultados de otimizações matemáticas e transformações do
    compilador.
-   Medir separadamente o custo de compilação e o custo de execução.

## 4. Otimização Vulkan

### 4.1 Compatibilidade e descoberta de recursos

-   Vulkan 1.1 deve ser o requisito mínimo.
-   Consultar propriedades e limites da GPU física.
-   Verificar extensões, formatos, filas e recursos disponíveis.
-   Verificar limites de descriptors, imagens, buffers e memória.
-   Utilizar recursos opcionais somente após detecção explícita.
-   Fornecer fallback funcional para recursos ausentes.
-   Não confundir suporte à API com desempenho equivalente entre
    drivers.

### 4.2 Command buffers e submissões

-   Reutilizar command buffers quando apropriado.
-   Evitar submissões excessivamente pequenas.
-   Agrupar operações compatíveis quando isso reduzir overhead.
-   Reduzir mudanças redundantes de estado.
-   Evitar sincronizações desnecessárias.
-   Utilizar filas adicionais somente quando houver benefício
    demonstrado e sincronização correta.

### 4.3 Pipelines

-   Implementar e persistir pipeline cache de forma segura.
-   Reutilizar pipelines compatíveis.
-   Evitar recriação constante de pipelines.
-   Reduzir combinações e estados redundantes.
-   Avaliar compilação assíncrona quando suportada pela arquitetura.
-   Tratar falhas e invalidação de cache sem impedir a inicialização do
    jogo.

### 4.4 Sincronização e memória

-   Utilizar corretamente fences, semáforos e barreiras.
-   Evitar esperas ociosas da CPU.
-   Não utilizar `vkQueueWaitIdle` ou `vkDeviceWaitIdle` em caminhos
    normais por quadro, salvo necessidade justificada.
-   Definir dependências corretas de execução e acesso.
-   Respeitar coerência, visibilidade e invalidação de memória mapeada.
-   Não remover barreiras necessárias para tentar reduzir frame time.
-   Preferir sincronização localizada quando equivalente e correta.

## 5. Otimização de shaders

-   Gerar SPIR-V compatível com o perfil Vulkan 1.1 adotado.
-   Eliminar instruções e cálculos redundantes quando comprovadamente
    equivalentes.
-   Evitar recalcular valores que possam ser reutilizados com segurança.
-   Avaliar divergência de execução e custo de operações matemáticas.
-   Reduzir complexidade de fragment shaders quando possível.
-   Utilizar precisão reduzida somente quando suportada e visualmente
    correta.
-   Preservar precisão em operações sensíveis, profundidade e
    coordenadas.
-   Implementar cache persistente com identificação de GPU, driver,
    versão e conteúdo do shader.
-   Evitar compilação repetitiva durante a partida.
-   Medir o resultado em GPUs reais: shader menor não é necessariamente
    shader mais rápido.

## 6. Texturas, buffers e memória

### 6.1 Texturas

-   Evitar decodificação e conversão repetitivas.
-   Implementar cache de texturas com política de invalidação correta.
-   Reutilizar recursos compatíveis.
-   Evitar transferências desnecessárias entre CPU e GPU.
-   Avaliar formatos comprimidos somente quando suportados e adequados à
    fidelidade exigida.
-   Utilizar mipmaps quando apropriado ao conteúdo e ao uso.
-   Preservar formatos, canais, precisão e comportamento de amostragem
    necessários ao jogo.

### 6.2 Memória

-   Reduzir alocações frequentes.
-   Reutilizar buffers e recursos quando seguro.
-   Monitorar fragmentação e pressão de memória.
-   Controlar memória temporária e caches.
-   Evitar cópias CPU → GPU redundantes.
-   Liberar recursos somente quando não houver mais uso pendente pela
    GPU.
-   Monitorar RAM do processo e memória alocada à GPU.
-   Tratar corretamente limites de memória e falhas de alocação.

### 6.3 Upload de recursos

-   Agrupar transferências quando isso reduzir overhead.
-   Utilizar staging buffers corretamente.
-   Evitar transferências síncronas desnecessárias.
-   Respeitar alinhamento, offsets e requisitos de memória.
-   Não reutilizar regiões de buffer antes da conclusão das operações
    que as utilizam.

## 7. Otimização específica para Android

-   Priorizar `arm64-v8a`.
-   Evitar dependências exclusivas de desktop.
-   Testar diferentes versões de Android e drivers.
-   Monitorar temperatura, frequência e throttling.
-   Evitar pressão excessiva sobre RAM e bateria.
-   Considerar limites de memória e políticas do sistema.
-   Não presumir que uma otimização para Adreno também beneficiará Mali.
-   Registrar modelo da GPU, versão do driver, Android e dispositivo em
    cada benchmark.
-   Avaliar desempenho sustentado após aquecimento, não apenas nos
    primeiros minutos.

## 8. GPUs e drivers

### 8.1 Qualcomm Adreno

-   Avaliar primeiro o driver Vulkan fornecido pelo dispositivo.
-   Avaliar Turnip apenas em ambientes nos quais seja compatível e
    permitido.
-   Medir custo de submissão de comandos e mudanças de estado.
-   Monitorar pressão de memória e comportamento de cache.
-   Testar pipeline cache e shaders em diferentes versões de driver.
-   Não depender de comportamento específico de um único driver.

### 8.2 ARM Mali

-   Avaliar primeiro o driver Vulkan fornecido pelo dispositivo.
-   Avaliar PanVK apenas em ambientes compatíveis e com suporte adequado
    ao dispositivo.
-   Monitorar largura de banda, overdraw e custo de fragmentos.
-   Evitar render targets e operações de framebuffer desnecessários.
-   Medir o impacto de mudanças de resolução e formatos de textura.
-   Não presumir que características de arquitetura de uma GPU se
    aplicam a todas as gerações Mali.

## 9. Preservação da arquitetura gráfica do Nintendo 3DS

O agente deve respeitar as características e a semântica da GPU original
do 3DS.

-   Preservar a lógica e a ordem das operações dependentes.
-   Preservar o comportamento das duas telas.
-   Preservar profundidade, blending e stencil quando utilizados.
-   Preservar operações de framebuffer e conversões necessárias.
-   Preservar formatos, amostragem e comportamento de texturas.
-   Evitar renderização duplicada somente quando a equivalência estiver
    comprovada.
-   Otimizar operações redundantes apenas após análise e teste.
-   Não remover operações gráficas apenas porque parecem desnecessárias.

## 10. Regras de teste de regressão

Toda alteração deve passar por testes proporcionais ao risco.

### 10.1 Testes funcionais obrigatórios

Verificar:

1.  Inicialização do jogo.
2.  Carregamento e salvamento.
3.  Renderização das duas telas.
4.  Shaders e texturas.
5.  Profundidade, transparência e blending.
6.  Sincronização CPU/GPU.
7.  Ausência de crashes e travamentos.
8.  Ausência de vazamentos de memória.
9.  Áudio e sincronização audiovisual.
10. Controles e entrada.
11. Transições de cena e carregamento de recursos.
12. Ausência de erros Vulkan relevantes.

### 10.2 Comparação visual

Capturar imagens de referência antes e depois, utilizando a mesma cena,
resolução e configuração.

Procurar:

-   Texturas ausentes ou incorretas.
-   Objetos invisíveis.
-   Cores inesperadas.
-   Problemas de transparência.
-   Z-fighting.
-   Erros de profundidade.
-   Artefatos e frames incompletos.
-   Diferenças inesperadas de iluminação ou amostragem.

Diferenças intencionais devem ser documentadas e aprovadas.

### 10.3 Comparação funcional

Executar os mesmos cenários antes e depois da alteração.

Verificar física, animações, colisões, sincronização, carregamento,
transições e comportamento geral. Ganho de FPS não justifica alteração
involuntária da lógica do jogo.

## 11. Regras de progressão de desempenho

Toda otimização deve ser comparada com uma baseline estável, em
condições reproduzíveis.

### 11.1 Métricas obrigatórias

Registrar:

-   FPS médio.
-   FPS mínimo, com contexto da medição.
-   1% low.
-   Frame time médio.
-   Percentis de frame time, incluindo p95 e p99.
-   Tempo de CPU.
-   Tempo de GPU, quando mensurável.
-   Consumo de RAM.
-   Memória de GPU, quando disponível.
-   Tempo de carregamento.
-   Frequência de stuttering.
-   Temperatura e throttling.
-   Consumo energético, quando houver medição confiável.

Não utilizar somente FPS médio como indicador de qualidade.

### 11.2 Cenários de benchmark

Executar cenários reproduzíveis:

1.  Tela inicial.
2.  Carregamento de partida.
3.  Cena com poucos objetos.
4.  Cena com muitos objetos.
5.  Cena com muitos efeitos.
6.  Cena com alta demanda de texturas.
7.  Cena com movimentação intensa.
8.  Cena limitada pela CPU.
9.  Cena limitada pela GPU.
10. Sessão prolongada.

Utilizar a mesma sequência de ações, resolução, configuração, versão do
jogo e condições térmicas sempre que possível.

### 11.3 Classificação dos resultados

**Progressão positiva** - Aumento reproduzível de FPS ou 1% low. -
Redução de frame time ou stuttering. - Redução de consumo de memória. -
Menor uso de CPU ou GPU para a mesma carga e qualidade. - Ausência de
regressões funcionais e visuais.

**Resultado neutro** - Desempenho dentro da margem de variação. - Sem
regressões funcionais, visuais ou de estabilidade. - Sem aumento
relevante de consumo.

**Regressão** - Queda reproduzível de FPS ou 1% low. - Aumento de frame
time ou stuttering. - Aumento injustificado de memória, latência ou
consumo. - Instabilidade, erros ou artefatos gráficos.

## 12. Critérios de aprovação

Uma otimização só pode ser aprovada quando:

-   Compilar corretamente.
-   Passar nos testes funcionais aplicáveis.
-   Passar nos testes de regressão visual e gráfica.
-   Não introduzir erros Vulkan relevantes.
-   Não introduzir vazamentos ou corrupção de memória.
-   Apresentar resultados de benchmark reproduzíveis.
-   Demonstrar benefício mensurável ou uma justificativa técnica
    documentada.

Limiares iniciais sugeridos, ajustáveis conforme a variabilidade do
teste:

-   Buscar pelo menos 3% de melhoria em uma métrica relevante,
    reproduzida em múltiplas execuções.
-   Investigar qualquer degradação superior a 3% em frame time ou outra
    métrica crítica.
-   Não aceitar falhas novas reproduzíveis.
-   Não aceitar aumento injustificado de consumo de memória.
-   Não remover compatibilidade com dispositivos anteriormente
    funcionais.

Uma alteração pode ser aprovada sem ganho de FPS se corrigir um problema
de estabilidade, compatibilidade, consumo ou qualidade, desde que o
objetivo esteja documentado.

## 13. Testes de longa duração

Executar testes com durações sugeridas:

-   15 minutos: teste inicial.
-   30 minutos: teste intermediário.
-   60 minutos: teste prolongado.
-   120 minutos: estabilidade térmica e de memória.

Monitorar:

-   Vazamentos de memória.
-   Crescimento de caches.
-   Degradação de FPS.
-   Throttling.
-   Travamentos.
-   Erros de sincronização.
-   Corrupção gráfica.
-   Aumento de latência.
-   Comportamento após alternar entre aplicativo e segundo plano, quando
    aplicável.

## 14. Regressão automatizada

Implementar um processo automatizado que compare a versão candidata com
a última versão estável.

Fluxo:

1.  Compilar a versão candidata.
2.  Registrar commit e configuração de build.
3.  Executar testes funcionais.
4.  Executar testes gráficos.
5.  Executar benchmarks.
6.  Coletar métricas.
7.  Comparar com a baseline.
8.  Identificar regressões e variações fora da tolerância.
9.  Gerar relatório.
10. Aprovar, rejeitar ou solicitar análise manual.

Cada resultado deve identificar:

-   Commit testado.
-   Versão do compilador e ferramentas.
-   Configuração de compilação.
-   Versão do Android.
-   Modelo da GPU.
-   Driver Vulkan e versão.
-   Versão do jogo.
-   Configuração gráfica e resolução.
-   Condições térmicas.
-   Duração e sequência do teste.
-   Resultados brutos e resumo comparativo.

## 15. Anti-padrões proibidos

O agente não deve:

-   Aplicar otimizações sem benchmark.
-   Remover sincronizações ou barreiras necessárias.
-   Tratar memória não coerente como coerente.
-   Acessar recursos antes da conclusão das operações necessárias.
-   Recriar pipelines constantemente.
-   Fazer polling excessivo da GPU.
-   Utilizar alocações dinâmicas em excesso em caminhos críticos.
-   Criar cópias redundantes de texturas e buffers.
-   Reduzir precisão indiscriminadamente.
-   Desativar verificações essenciais de integridade.
-   Ignorar ABI, alinhamento ou layout de estruturas.
-   Ignorar endianness na conversão de dados.
-   Exigir extensões Vulkan sem fallback.
-   Forçar configurações exclusivas de uma GPU.
-   Alterar a lógica do jogo para produzir resultados artificiais de
    benchmark.
-   Comparar resultados obtidos com cenas, configurações ou condições
    térmicas diferentes como se fossem equivalentes.

## 16. Versionamento e segurança

Manter três referências:

**BASELINE**\
Última versão estável, testada e validada.

**CANDIDATE**\
Versão contendo as novas alterações e otimizações.

**BEST PERFORMANCE**\
Melhor versão que passou nos testes de estabilidade, compatibilidade e
desempenho.

Regras:

-   Nunca substituir a baseline por uma versão não validada.
-   Manter alterações pequenas e rastreáveis.
-   Registrar os commits associados a cada resultado.
-   Permitir reversão independente de cada otimização.
-   Não promover uma versão apenas por obter o maior FPS em um único
    dispositivo.

## 17. Relatório obrigatório do agente

Para cada alteração, gerar um relatório com:

### Identificação

-   Nome da otimização:
-   Objetivo:
-   Arquivos modificados:
-   Componentes afetados:
-   Commit:
-   Dispositivos testados:

### Resultados

-   FPS antes/depois:
-   1% low antes/depois:
-   Frame time antes/depois:
-   CPU antes/depois:
-   GPU antes/depois:
-   RAM antes/depois:
-   Stuttering antes/depois:
-   Temperatura e throttling:

### Testes

-   Testes funcionais:
-   Testes gráficos:
-   Testes Vulkan:
-   Testes de memória:
-   Testes prolongados:
-   Regressões encontradas:

### Conclusão

-   Melhoria comprovada:
-   Compatibilidade:
-   Riscos:
-   Limitações:
-   Decisão: aprovado, rejeitado ou requer investigação.
-   Necessidade de rollback:

## 18. Ordem de prioridade do desenvolvimento

**Fase 1 --- Estabilidade e baseline** - Corrigir problemas
existentes. - Criar baseline de desempenho. - Implementar testes. -
Identificar gargalos reais.

**Fase 2 --- CPU** - Otimizar ARM64. - Otimizar threads e
sincronização. - Reduzir overhead. - Melhorar localidade e cache de
dados.

**Fase 3 --- GPU** - Otimizar Vulkan. - Otimizar command buffers. -
Melhorar gerenciamento de pipelines. - Otimizar shaders.

**Fase 4 --- Memória** - Otimizar texturas. - Reduzir cópias. - Melhorar
alocações. - Controlar consumo de RAM e memória gráfica.

**Fase 5 --- Android e compatibilidade** - Melhorar compatibilidade
entre drivers. - Avaliar comportamento térmico. - Testar Adreno e
Mali. - Validar aparelhos de entrada.

**Fase 6 --- Refinamento** - Executar benchmarks. - Comparar
resultados. - Corrigir regressões. - Validar melhorias. - Atualizar a
versão estável.

## 19. Diretriz final

O objetivo não é produzir o renderizador com mais recursos, mas executar
o jogo com a menor sobrecarga possível, preservando fidelidade gráfica,
compatibilidade e estabilidade.

Toda otimização deve ser orientada por medições reais.

-   Não otimizar por suposição.
-   Não sacrificar compatibilidade por resultados artificiais.
-   Não aumentar a complexidade sem benefício comprovado.
-   Não promover alterações que não passaram pelos testes exigidos.
-   Priorizar o melhor desempenho sustentável em Android ARM64 de baixo
    custo, com Vulkan 1.1 como requisito mínimo.

**Ordem de prioridade:**

1.  Estabilidade.
2.  Correção gráfica e funcional.
3.  Compatibilidade.
4.  Desempenho sustentável.
5.  Recursos extras.
