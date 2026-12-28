<p align="center">
  <img src="android/app/src/main/res/mipmap-xxxhdpi/ic_launcher_round.png" alt="MM3D Recomp Icon" width="140" />
</p>

<h1 align="center">MM3D Recomp</h1>

<p align="center">
  <strong>The Legend of Zelda: Majora's Mask 3D</strong> recompilado estaticamente para execução nativa em
  <strong>Android (arm64-v8a)</strong>, <strong>Linux (x86-64 / Vulkan)</strong>, <strong>macOS (Apple Silicon / Metal)</strong> e <strong>iOS/iPadOS</strong>.
</p>

<p align="center">
  <img src="android/app/src/main/res/drawable/mm3d_banner.png" alt="The Legend of Zelda: Majora's Mask 3D Banner" width="520" />
</p>

---

O **MM3D Recomp** é um projeto baseado no **3dsrecomp** focado em transformar **The Legend of Zelda: Majora's Mask 3D** em um aplicativo nativo. O código ARM11 do jogo é traduzido antecipadamente (AOT) para C e compilado diretamente para a plataforma alvo, enquanto o kernel Horizon, os serviços do sistema, a GPU PICA200 e o áudio DSP são substituídos por implementações nativas no host.

**Não é um emulador:** o jogo roda como código nativo, renderizado via **Vulkan** ou **Metal** em até **4×** a resolução original.

> **Aviso legal:** Nenhum arquivo da Nintendo é incluído neste repositório (sem código do jogo, sem assets, sem chaves e sem C gerado). Você precisa do seu próprio dump legal do jogo; a recompilação é feita localmente a partir dos seus arquivos.

## Sobre o jogo alvo

| Propriedade | Valor |
|---|---|
| Jogo | The Legend of Zelda: Majora's Mask 3D |
| Região / Formato | EUR (eShop / `.3ds` / `.cci` / `.cxi` / `.cia`) |
| Title ID | `0004000000125600` |
| Product Code | `CTR-P-AJRP` |
| Identificador `-DGAME=` | `mm3d` |
| Pacote Android | `org.recomp3ds.mm3d` |

## Principais recursos

- **Execução nativa AOT:** código ARMv6K + Thumb + VFPv2 recompilado para C e compilado com Clang/LLVM.
- **Renderização moderna (Vulkan / Metal):**
  - Resolução interna de até **4×**, MSAA, filtro anisotrópico e upscaling opcional de texturas.
  - **Render Graph** dedicado no backend Vulkan para gerenciamento de passes e sincronização.
  - Pré-compilação offline de shaders (`--emit-shaders`) e cache de pipelines/SPIR-V (`.vkpc` e `.spv`) para reduzir engasgos em tempo de execução.
- **Câmera livre (C-stick):** controle de câmera no analógico direito, mantendo o Z-targeting para centralizar atrás do Link (pode ser invertida ou desativada no menu).
- **Opções por abas e desbloqueio de FPS:** menu in-game redesenhado com abas e suporte a `unlock_fps`.
- **Port Android (`arm64-v8a`):**
  - Interface launcher, tela de configurações (`settings.html`), controles por toque e suporte a gamepads.
  - Suporte ao carregamento de driver **Mesa Turnip** em espaço de usuário (**sem root**) via `libadrenotools` + `volk` para GPUs Adreno 6xx/650 (ex.: Moto G100 / Snapdragon 870).
- **Telas flexíveis:** múltiplos layouts de tela (empilhada, lado a lado, apenas tela superior, janelas separadas no desktop).
- **Saves em nuvem (opcional):** compatível com buckets S3 (Backblaze B2, Cloudflare R2, AWS S3, MinIO) e importação de backups do Checkpoint via `tools/checkpoint_cloud.py`.

---

## Como compilar no Desktop (Linux / macOS)

### Dependências

**macOS:**
```sh
brew install llvm cmake ninja sdl3
```

**Linux (exemplo Arch, requer GPU Vulkan 1.3):**
```sh
sudo pacman -S clang cmake ninja sdl3 vulkan-icd-loader vulkan-headers shaderc freetype2 harfbuzz fontconfig curl ffmpeg
```

### Passo único

```sh
python3 tools/port.py MM3D.3ds mm3d --app
```

O script extrai o dump, recompila o código, compila o binário e (com `--app`) gera o aplicativo empacotado.

### Passo a passo manual

1. **Extrair** seu dump descriptografado (`.3ds` / `.cci` / `.cxi`):
   ```sh
   python3 tools/extract.py MM3D.3ds data/mm3d
   ```
   > Para dumps criptografados ou `.cia`, forneça as chaves do seu console: `--boot9 boot9.bin` (e `--keys aes_keys.txt` para CIA / `--seeddb seeddb.bin` quando usar seed crypto). Use `--no-unpack` para economizar espaço em disco.

2. **Recompilar** o código ARM11 para C:
   ```sh
   tools/regen.sh data/mm3d mm3d
   ```

3. **Compilar** o executável nativo:
   ```sh
   cmake -S . -B build -G Ninja -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ -DGAME=mm3d
   ninja -C build
   ```

4. **Jogar:**
   ```sh
   ./build/mm3d data/mm3d
   ```
   Para empacotar: `tools/bundle_linux.sh mm3d data/mm3d`, `tools/bundle_macos.sh mm3d data/mm3d` ou `tools/bundle_ios.sh mm3d data/mm3d`.

Os saves ficam em `save/0004000000125600/` (`~/.local/share/3dsrecomp/` no Linux ou `~/Library/Application Support/3dsrecomp/` em app bundles no macOS).

---

## Port Android (`arm64-v8a`)

O esqueleto Android está em [`android/`](android/) e compila o app **MM3D Recomp** (`org.recomp3ds.mm3d`) usando **JDK 17**, **Android SDK** (`compileSdk 35`, `minSdk 30`) e **Android NDK r27** (`27.2.12479018`).

1. **Preparar dependências e verificar o toolchain:**
   ```sh
   bash android/setup_deps.sh
   ```
   Isso clona `SDL3`, `freetype`, `harfbuzz`, `volk` e `libadrenotools` em `external/`.

2. **Enviar os dados extraídos do jogo para o dispositivo via `adb`:**
   ```sh
   bash android/push_mm3d_data.sh
   ```
   Os arquivos (`exheader.bin`, `code.bin`, `info.json`, `romfs.bin`, `exefs/` e `pipelines.bin`) são enviados para:
   ```text
   /sdcard/Android/data/org.recomp3ds.mm3d/files/game/
   ```

3. **Driver Mesa Turnip (opcional, Adreno 650 / Moto G100, sem root):**
   Consulte [`android/TURNIP.md`](android/TURNIP.md) para baixar o `vulkan.adreno.so` e enviá-lo para:
   ```text
   /sdcard/Android/data/org.recomp3ds.mm3d/files/drivers/
   ```
   Se o driver customizado não estiver presente ou falhar ao carregar, o app faz fallback automático para a `libvulkan.so` do sistema.

Mais detalhes técnicos do port estão em [`android/README.md`](android/README.md).

---

## Controles

| 3DS | Teclado | Gamepad |
|---|---|---|
| Circle Pad | Setas | Analógico esquerdo |
| D-Pad | `I` `J` `K` `L` | D-Pad |
| A / B / X / Y | `X` / `Z` / `S` / `A` | South / East / West / North (rótulos A/B/X/Y de controles Xbox) |
| L / R | `Q` / `W` | Shoulders (LB / RB) |
| ZL / ZR | `1` / `2` | Triggers (LT / RT) |
| C-stick (câmera) | — | Analógico direito |
| Start / Select | `Enter` / `Backspace` | Start / Back |
| Touch screen | Mouse | — |

Atalhos no desktop:
- **`Esc`**: abre o menu in-game (saves, gráficos, velocidade, áudio, nuvem).
- **`F2`**: alterna o layout das telas.
- **`Tab`**: inverte a posição das telas.
- **`F3`**: altera a resolução interna.
- **`F11`**: alterna tela cheia.

---

## Estrutura do projeto

- [`tools/extract.py`](tools/extract.py): leitura e extração de NCSD/NCCH/CIA/3DSX, descriptografia e extração da RomFS.
- [`tools/recomp/`](tools/recomp/): recompilador estático em Python (ARMv6K, Thumb, VFPv2 → funções C).
- [`games/0004000000125600/`](games/0004000000125600/): metadados específicos de Majora's Mask 3D (`functions.txt`, `pipelines.bin`).
- [`runtime/`](runtime/):
  - `core.cpp`, `kernel.cpp`: espaço de endereçamento de 4 GiB, threads, sincronização e SVCs.
  - `services/`: HLE dos serviços do 3DS (`fs`, `gsp`, `hid`, `apt`, `dsp`, `ldr:ro`, etc.).
  - `gpu/`: implementação da PICA200 em Vulkan (com Render Graph e pré-compilação de shaders) e Metal.
  - `audio/`: HLE do firmware de áudio DSP.
- [`android/`](android/): projeto Gradle/CMake, launcher Java, configurações HTML e carregador Turnip.

---

## Licença

O recompilador, runtime e ferramentas são licenciados sob a [**European Union Public Licence v1.2 (EUPL-1.2)**](LICENSE).
Essa licença cobre apenas o código deste repositório; o jogo **The Legend of Zelda: Majora's Mask 3D** e quaisquer arquivos extraídos ou gerados a partir dele pertencem aos seus respectivos detentores de direitos.
